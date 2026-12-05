param(
    [Parameter(Mandatory = $true)][string]$Version,
    [string]$OutputDirectory = ""
)

$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "verification-common.ps1")

$repoRoot = Get-RepoRoot
# The three agent skills have their own immutable artifact version. The package carries the artifacts that
# match this release (v1.4.0 for VidChopper 1.4.0); a later application release that does not change the skills
# keeps bundling the same artifacts.
$skillVersion = "1.4.0"
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    $OutputDirectory = Join-Path $repoRoot "artifacts\release"
}

$guiExecutable = Join-Path $repoRoot "build\windows-gui-release\Release\VidChopper.exe"
$cliExecutable = Join-Path $repoRoot "build\core-release\Release\VidChopperCLI.exe"
$mcpExecutable = Join-Path $repoRoot "build\core-release\Release\VidChopperMCP.exe"
$cliDependency = Join-Path $repoRoot "build\core-release\Release\yaml-cpp.dll"
foreach ($required in @($guiExecutable, $cliExecutable, $mcpExecutable, $cliDependency)) {
    if (-not (Test-Path -LiteralPath $required)) {
        throw "Required release executable was not found: $required"
    }
}

[void](Set-RepoQtEnvironment)
if ([string]::IsNullOrWhiteSpace($env:VCINSTALLDIR)) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path -LiteralPath $vswhere) {
        $visualStudioRoot = (& $vswhere -latest -products "*" -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath).Trim()
        if (-not [string]::IsNullOrWhiteSpace($visualStudioRoot)) {
            $env:VCINSTALLDIR = Join-Path $visualStudioRoot "VC"
        }
    }
}
if ([string]::IsNullOrWhiteSpace($env:VCINSTALLDIR)) {
    throw "Visual Studio C++ tools were not found. Install the MSVC 2022 C++ workload or run from an x64 Native Tools prompt."
}

$windeployqt = Get-RepoCommand -Name "windeployqt" -Remediation "Add the Qt 6.9 bin directory to PATH."
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
$stageDirectory = Join-Path $OutputDirectory "VidChopper"
$zipPath = Join-Path $OutputDirectory "VidChopper-$Version-windows-x64.zip"
New-Item -ItemType Directory -Force -Path $OutputDirectory | Out-Null
if (Test-Path -LiteralPath $stageDirectory) {
    if ([IO.Path]::GetFullPath((Split-Path -Parent $stageDirectory)) -ne $OutputDirectory) {
        throw "Refusing to clear a package stage outside the requested output directory: $stageDirectory"
    }
    Remove-Item -LiteralPath $stageDirectory -Recurse -Force
}
if (Test-Path -LiteralPath $zipPath) {
    Remove-Item -LiteralPath $zipPath -Force
}
New-Item -ItemType Directory -Force -Path $stageDirectory | Out-Null

Copy-Item -LiteralPath $guiExecutable -Destination $stageDirectory -Force
Copy-Item -LiteralPath $cliExecutable -Destination $stageDirectory -Force
Copy-Item -LiteralPath $mcpExecutable -Destination $stageDirectory -Force
Copy-Item -LiteralPath $cliDependency -Destination $stageDirectory -Force
Copy-Item -LiteralPath (Join-Path $repoRoot "packaging\windows\README.txt") -Destination (Join-Path $stageDirectory "README.txt") -Force
Copy-Item -LiteralPath (Join-Path $repoRoot "packaging\windows\THIRD_PARTY_NOTICES.txt") -Destination $stageDirectory -Force
Copy-Item -LiteralPath (Join-Path $repoRoot "LICENSE") -Destination $stageDirectory -Force

Invoke-RepoCommand -FilePath $windeployqt -ArgumentList @(
    "--release", "--compiler-runtime", "--no-translations", "--dir", $stageDirectory,
    (Join-Path $stageDirectory "VidChopper.exe")
)

foreach ($runtimeFile in @("Qt6Core.dll", "Qt6Gui.dll", "Qt6Widgets.dll", "vc_redist.x64.exe")) {
    if (-not (Test-Path -LiteralPath (Join-Path $stageDirectory $runtimeFile))) {
        throw "windeployqt did not deploy required runtime file $runtimeFile."
    }
}

$packagedCli = Join-Path $stageDirectory "VidChopperCLI.exe"
$helpOutput = (& $packagedCli --help) -join "`n"
if ($LASTEXITCODE -ne 0 -or $helpOutput -notmatch "Usage:") {
    throw "Packaged VidChopperCLI.exe help smoke test failed."
}
$versionOutput = (& $packagedCli --version) -join "`n"
if ($LASTEXITCODE -ne 0 -or $versionOutput.Trim() -ne "VidChopperCLI $Version") {
    throw "Packaged CLI version mismatch. Expected 'VidChopperCLI $Version', got '$($versionOutput.Trim())'."
}

$packagedMcp = Join-Path $stageDirectory "VidChopperMCP.exe"
$mcpVersionOutput = (& $packagedMcp --version) -join "`n"
if ($LASTEXITCODE -ne 0 -or $mcpVersionOutput.Trim() -ne "VidChopperMCP $Version") {
    throw "Packaged MCP server version mismatch. Expected 'VidChopperMCP $Version', got '$($mcpVersionOutput.Trim())'."
}

& (Join-Path $repoRoot "tools\agent-skill-artifacts.ps1") -Mode Check
if ($LASTEXITCODE -ne 0) {
    throw "Agent skill contract validation failed."
}
$skillArtifactRoot = Join-Path $repoRoot "packaging\releases\agent-skills\v$skillVersion"
$skillPackageArchive = Join-Path $skillArtifactRoot "vidchopper-skills.zip"
$skillPackageManifest = Join-Path $skillArtifactRoot "manifest.json"
if (-not (Test-Path -LiteralPath $skillPackageArchive -PathType Leaf) -or
    -not (Test-Path -LiteralPath $skillPackageManifest -PathType Leaf)) {
    throw "Agent skill artifacts for version $skillVersion are missing."
}
$skillPackage = Get-Content -Raw -LiteralPath $skillPackageManifest | ConvertFrom-Json
if ((Get-FileHash -Algorithm SHA256 -LiteralPath $skillPackageArchive).Hash.ToLowerInvariant() -ne
    $skillPackage.packageArchiveSha256) {
    throw "vidchopper-skills.zip does not match its manifest."
}
$packagedSkillRoot = Join-Path $stageDirectory "skills"
Expand-Archive -LiteralPath $skillPackageArchive -DestinationPath $packagedSkillRoot
Copy-Item -LiteralPath $skillPackageManifest -Destination (Join-Path $packagedSkillRoot "manifest.json") -Force
foreach ($skillName in @("vidchopper", "vidchopper-cli", "vidchopper-mcp")) {
    if (-not (Test-Path -LiteralPath (Join-Path $packagedSkillRoot "$skillName\SKILL.md") -PathType Leaf)) {
        throw "The skills archive has no $skillName\SKILL.md."
    }
}

# The install manifest is written last, after every executable is final, so its SHA-256 values are those of the
# shipped bytes. The MCP server describes itself for the manifest.
$manifestText = (& $packagedCli agent manifest --root $stageDirectory `
        --gui VidChopper.exe --cli VidChopperCLI.exe --mcp VidChopperMCP.exe `
        --skill skills/vidchopper --skill skills/vidchopper-cli --skill skills/vidchopper-mcp) -join "`n"
if ($LASTEXITCODE -ne 0) {
    throw "VidChopperCLI agent manifest failed: $manifestText"
}
[IO.File]::WriteAllText((Join-Path $stageDirectory "vidchopper-install.json"), $manifestText + "`n",
    [Text.UTF8Encoding]::new($false))
$statusText = (& $packagedCli agent status --search $stageDirectory) -join "`n"
if ($LASTEXITCODE -ne 0 -or $statusText -notmatch '"integrity"\s*:\s*"verified"') {
    throw "The packaged install does not verify against its vidchopper-install.json: $statusText"
}

Compress-Archive -Path (Join-Path $stageDirectory "*") -DestinationPath $zipPath -Force
Write-Output $zipPath
