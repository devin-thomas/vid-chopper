param(
    [Parameter(Mandatory = $true)][string]$Version,
    [Parameter(Mandatory = $true)][string]$ArchivePath,
    [string]$EvidencePath = "",
    # A folder holding the built end-to-end test executables. When given, the MCP and agent tests run against the
    # extracted package's own VidChopperMCP.exe and VidChopperCLI.exe instead of the build tree's copies.
    [string]$E2eTestDirectory = ""
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version Latest
# Extraction is done by the DownloadVerified module from the public ps-kit repository
# (https://github.com/uppercut-labs/ps-kit, packages/download-verified), pinned to 0.1.0.
Import-Module DownloadVerified -RequiredVersion 0.1.0 -ErrorAction Stop

$repoRoot = Split-Path -Parent $PSScriptRoot
# The package carries the three agent skills of the release that last changed them.
$skillVersion = "1.4.0"
$skillNames = @("vidchopper", "vidchopper-cli", "vidchopper-mcp")
$archive = [IO.Path]::GetFullPath($ArchivePath)
if (-not (Test-Path -LiteralPath $archive -PathType Leaf)) {
    throw "Release archive was not found: $archive"
}

$temporaryRoot = if ([string]::IsNullOrWhiteSpace($env:RUNNER_TEMP)) {
    Join-Path $repoRoot "artifacts\release-smoke"
} else {
    Join-Path $env:RUNNER_TEMP "vidchopper-release-smoke"
}
$workspace = Join-Path $temporaryRoot ([Guid]::NewGuid().ToString("N"))
$packageRoot = Join-Path $workspace "package"
$isolatedCliRoot = Join-Path $workspace "isolated-cli"
$mediaRoot = Join-Path $workspace "media"
New-Item -ItemType Directory -Force -Path $packageRoot, $isolatedCliRoot, $mediaRoot | Out-Null
# The archive is checked against the .sha256 file written beside it ("<hash> *<name>") when there is one.
# Without one, the archive's own hash is used, which still gives the safe extraction and the file checks below.
$checksumPath = "$archive.sha256"
$archiveSha256 = if (Test-Path -LiteralPath $checksumPath -PathType Leaf) {
    ((Get-Content -Raw -LiteralPath $checksumPath).Trim() -split '\s+')[0]
} else {
    (Get-FileHash -Algorithm SHA256 -LiteralPath $archive).Hash
}

$requiredFiles = @(
    "VidChopper.exe",
    "VidChopperCLI.exe",
    "VidChopperMCP.exe",
    "vidchopper-install.json",
    "yaml-cpp.dll",
    "Qt6Core.dll",
    "Qt6Gui.dll",
    "Qt6Widgets.dll",
    "vc_redist.x64.exe",
    "README.txt",
    "THIRD_PARTY_NOTICES.txt",
    "LICENSE",
    "skills\README.md",
    "skills\manifest.json",
    "skills\vidchopper\SKILL.md",
    "skills\vidchopper-cli\SKILL.md",
    "skills\vidchopper-mcp\SKILL.md"
)
# Release archives must not bundle ffmpeg or ffprobe.
[void](Expand-VerifiedArchive -Path $archive -Sha256 $archiveSha256 -Destination $packageRoot -Require $requiredFiles -Forbid @("ffmpeg.exe", "ffprobe.exe"))

Copy-Item -LiteralPath (Join-Path $packageRoot "VidChopperCLI.exe") -Destination $isolatedCliRoot
Copy-Item -LiteralPath (Join-Path $packageRoot "yaml-cpp.dll") -Destination $isolatedCliRoot
$cli = Join-Path $isolatedCliRoot "VidChopperCLI.exe"

$helpOutput = (& $cli --help) -join "`n"
if ($LASTEXITCODE -ne 0 -or $helpOutput -notmatch "Usage:") {
    throw "Isolated packaged CLI help check failed."
}
$versionOutput = ((& $cli --version) -join "`n").Trim()
if ($LASTEXITCODE -ne 0 -or $versionOutput -ne "VidChopperCLI $Version") {
    throw "Isolated packaged CLI version mismatch: $versionOutput"
}

& (Join-Path $repoRoot "tools\agent-skill-artifacts.ps1") -Mode Check
if ($LASTEXITCODE -ne 0) {
    throw "Repository agent skill validation failed."
}

# The three skills: every packaged file matches its manifest and the canonical source.
$skillArtifactRoot = Join-Path $repoRoot "packaging\releases\agent-skills\v$skillVersion"
$packagedSkillsRoot = Join-Path $packageRoot "skills"
$packagedPackageManifestPath = Join-Path $packagedSkillsRoot "manifest.json"
$canonicalPackageManifestPath = Join-Path $skillArtifactRoot "manifest.json"
if ((Get-FileHash -Algorithm SHA256 -LiteralPath $packagedPackageManifestPath).Hash -ne
    (Get-FileHash -Algorithm SHA256 -LiteralPath $canonicalPackageManifestPath).Hash) {
    throw "The packaged skills manifest does not match the canonical release manifest."
}
$skillPackage = Get-Content -Raw -LiteralPath $packagedPackageManifestPath | ConvertFrom-Json
$skillRecords = @()
$skillManifests = @{}
foreach ($skillName in $skillNames) {
    $manifestPath = Join-Path $skillArtifactRoot "$skillName\manifest.json"
    $skillManifest = Get-Content -Raw -LiteralPath $manifestPath | ConvertFrom-Json
    $skillManifests[$skillName] = $skillManifest
    if ($skillManifest.skillName -ne $skillName -or $skillManifest.skillContractVersion -ne 2 -or
        $skillManifest.productVersion -ne $skillVersion) {
        throw "The $skillName skill compatibility tuple does not match skill version $skillVersion."
    }
    # The two skills that work with ChapterFiles and manifests state the schema versions they were written for.
    if ($skillName -ne "vidchopper" -and
        ($skillManifest.chapterFileSchemaVersion -ne 1 -or $skillManifest.exportManifestSchemaVersion -ne 1)) {
        throw "The $skillName skill names other ChapterFile or manifest schema versions than 1."
    }
    $skillFolder = Join-Path $packagedSkillsRoot $skillName
    $expectedSkillFiles = @($skillManifest.files.path | Sort-Object)
    $packagedSkillFiles = @(Get-ChildItem -LiteralPath $skillFolder -Recurse -File | ForEach-Object {
            [IO.Path]::GetRelativePath($skillFolder, $_.FullName).Replace("\", "/")
        } | Sort-Object)
    if ((ConvertTo-Json $expectedSkillFiles -Compress) -ne (ConvertTo-Json $packagedSkillFiles -Compress)) {
        throw "The packaged $skillName inventory does not match its manifest."
    }
    foreach ($file in $skillManifest.files) {
        $relative = [string]$file.path
        if ($relative.StartsWith("/", [StringComparison]::Ordinal) -or $relative.Contains("\") -or
            $relative.Split("/").Contains("..")) {
            throw "The $skillName manifest contains an unsafe path: $relative"
        }
        $packagedPath = Join-Path $skillFolder $relative.Replace("/", [IO.Path]::DirectorySeparatorChar)
        $canonicalPath = Join-Path $repoRoot ".agents\skills\$skillName\$($relative.Replace('/', '\'))"
        $packagedHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $packagedPath).Hash.ToLowerInvariant()
        $canonicalHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $canonicalPath).Hash.ToLowerInvariant()
        if ($packagedHash -ne $file.sha256 -or $canonicalHash -ne $file.sha256) {
            throw "A packaged $skillName file digest drifted: $relative"
        }
    }
    if ((Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $skillFolder "SKILL.md")).Hash.ToLowerInvariant() -ne
        $skillManifest.skillSha256) {
        throw "The packaged $skillName entry digest drifted."
    }
    $skillRecords += [ordered]@{
        name = $skillName
        skillSha256 = $skillManifest.skillSha256
        skillArchiveSha256 = $skillManifest.skillArchiveSha256
        manifestSha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $manifestPath).Hash.ToLowerInvariant()
    }
}

$packagedHelpFlags = @([regex]::Matches($helpOutput, '--[a-z0-9-]+') |
    ForEach-Object { $_.Value } | Sort-Object -Unique)
$manifestFlags = @($skillManifests["vidchopper-cli"].cliFlags | Sort-Object)
if ((ConvertTo-Json $packagedHelpFlags -Compress) -ne (ConvertTo-Json $manifestFlags -Compress)) {
    throw "Packaged CLI help flags drifted from the vidchopper-cli skill manifest."
}

# The MCP server: its own version and tool list agree with the skill and with the install manifest.
$mcp = Join-Path $packageRoot "VidChopperMCP.exe"
$mcpVersionOutput = ((& $mcp --version) -join "`n").Trim()
if ($LASTEXITCODE -ne 0 -or $mcpVersionOutput -ne "VidChopperMCP $Version") {
    throw "Packaged MCP server version mismatch: $mcpVersionOutput"
}
$described = ((& $mcp --describe) -join "`n") | ConvertFrom-Json
$describedTools = @($described.tools | ForEach-Object { $_.name } | Sort-Object)
$skillTools = @($skillManifests["vidchopper-mcp"].tools | Sort-Object)
if ($described.name -ne "vidchopper-mcp" -or $described.tool_contract_version -ne
        $skillManifests["vidchopper-mcp"].toolContractVersion -or
    (ConvertTo-Json $describedTools -Compress) -ne (ConvertTo-Json $skillTools -Compress)) {
    throw "The packaged MCP server does not match the vidchopper-mcp skill manifest."
}

# The install manifest: every hash is that of the shipped file, and discovery verifies the folder against it.
$installManifest = Get-Content -Raw -LiteralPath (Join-Path $packageRoot "vidchopper-install.json") | ConvertFrom-Json
if ($installManifest.version -ne $Version -or $installManifest.product -ne "VidChopper" -or
    $installManifest.platform.os -ne "windows" -or $installManifest.platform.architecture -ne "x86_64") {
    throw "vidchopper-install.json does not describe VidChopper $Version for Windows x86_64."
}
foreach ($pair in @(@("gui", "VidChopper.exe"), @("cli", "VidChopperCLI.exe"), @("mcp", "VidChopperMCP.exe"))) {
    $component = $installManifest.components.($pair[0])
    $actual = (Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $packageRoot $pair[1])).Hash.ToLowerInvariant()
    if ($component.path -ne $pair[1] -or $component.sha256 -ne $actual) {
        throw "vidchopper-install.json does not match $($pair[1])."
    }
}
if ((ConvertTo-Json @($installManifest.skills | Sort-Object) -Compress) -ne
    (ConvertTo-Json @($skillNames | ForEach-Object { "skills/$_" } | Sort-Object) -Compress)) {
    throw "vidchopper-install.json does not list the three skills."
}
$status = ((& $cli agent status --search $packageRoot) -join "`n") | ConvertFrom-Json
$selected = $status.data.installation.selected
if (-not $status.ok -or -not $status.data.installation.found -or $selected.integrity -ne "verified" -or
    -not $selected.usable -or $selected.version -ne $Version -or
    [IO.Path]::GetFullPath($selected.root).TrimEnd("\") -ne [IO.Path]::GetFullPath($packageRoot).TrimEnd("\")) {
    throw "Discovery did not verify the extracted package against vidchopper-install.json."
}

foreach ($toolName in @("ffmpeg", "ffprobe")) {
    if ($null -eq (Get-Command $toolName -ErrorAction SilentlyContinue)) {
        throw "$toolName must be on PATH for the release archive smoke test."
    }
}

$sourceVideo = Join-Path $mediaRoot "tns-2xko-36-synthetic.mp4"
& ffmpeg -hide_banner -loglevel error -y -f lavfi -i "color=c=black:s=160x90:r=1" -t 11392 `
    -c:v libx264 -preset ultrafast -crf 51 -pix_fmt yuv420p -an $sourceVideo
if ($LASTEXITCODE -ne 0) {
    throw "Failed to create the deterministic release smoke source."
}

$smallJson = Join-Path $packagedSkillsRoot "vidchopper-cli\assets\chapter-config.example.json"
$smallJsonOutput = (& $cli $sourceVideo $smallJson --dry-run 2>&1) -join "`n"
if ($LASTEXITCODE -ne 0 -or $smallJsonOutput -notmatch "Planned chapters: 3") {
    throw "Packaged CLI did not plan the bundled JSON skill example."
}
$smallYaml = Join-Path $packagedSkillsRoot "vidchopper-cli\assets\chapter-config.example.yaml"
$smallYamlOutput = (& $cli chop $sourceVideo $smallYaml --dry-run 2>&1) -join "`n"
if ($LASTEXITCODE -ne 0 -or $smallYamlOutput -notmatch "Planned chapters: 3") {
    throw "Packaged CLI did not plan the bundled YAML skill example."
}

$fixture = Join-Path $packagedSkillsRoot "vidchopper-cli\assets\chapterbuilder-tns-2xko-36.json"
$dryRunOutput = (& $cli $sourceVideo $fixture --dry-run 2>&1) -join "`n"
if ($LASTEXITCODE -ne 0 -or $dryRunOutput -notmatch "Planned chapters: 16") {
    throw "Packaged CLI did not plan all 16 ChapterBuilder chapters."
}
$chopOutput = (& $cli chop $sourceVideo $fixture --dry-run 2>&1) -join "`n"
if ($LASTEXITCODE -ne 0 -or $chopOutput -notmatch "Planned chapters: 16") {
    throw "Packaged CLI chop mode did not plan all 16 ChapterBuilder chapters."
}

$outputDirectory = Join-Path $mediaRoot "tns-2xko-36-synthetic_chapters"
if ((Test-Path -LiteralPath (Join-Path $isolatedCliRoot "VidChopperCLI.ini")) -or
    (Test-Path -LiteralPath $outputDirectory)) {
    throw "A packaged CLI dry-run created settings or output artifacts."
}

$exportOutput = (& $cli $sourceVideo $fixture --preset ultrafast --crf 51 2>&1) -join "`n"
if ($LASTEXITCODE -ne 0 -or $exportOutput -notmatch "Summary: exported=16") {
    throw "Packaged CLI did not export all 16 ChapterBuilder chapters."
}

$manifestPath = Join-Path $outputDirectory "vidchopper-manifest.json"
if (-not (Test-Path -LiteralPath $manifestPath -PathType Leaf)) {
    throw "Packaged CLI did not write its JSON manifest."
}
$manifest = Get-Content -Raw -LiteralPath $manifestPath | ConvertFrom-Json
if ($manifest.jobStatus -ne "success" -or $manifest.segments.Count -ne 16) {
    throw "Packaged CLI manifest did not record 16 successful segments."
}
$failedSegments = @($manifest.segments | Where-Object { $_.processState -ne "success" })
if ($failedSegments.Count -ne 0) {
    throw "Packaged CLI manifest contains failed segments."
}
$clips = @(Get-ChildItem -LiteralPath $outputDirectory -Filter "*.mp4" -File)
if ($clips.Count -ne 16) {
    throw "Expected 16 exported clips, found $($clips.Count)."
}
foreach ($segment in $manifest.segments) {
    $probeOutput = (& ffprobe -v error -show_entries format=duration `
        -of default=noprint_wrappers=1:nokey=1 $segment.outputPath 2>&1) -join "`n"
    if ($LASTEXITCODE -ne 0) {
        throw "ffprobe could not verify packaged output: $($segment.outputPath)"
    }
    $actualSeconds = [double]::Parse($probeOutput.Trim(), [Globalization.CultureInfo]::InvariantCulture)
    $plannedSeconds = [double]$segment.durationMs / 1000.0
    if ([Math]::Abs($actualSeconds - $plannedSeconds) -gt 1.0) {
        throw "Packaged output duration exceeded one-second tolerance: $($segment.outputPath)"
    }
}

# Safe mode on the packaged CLI: a real export that creates files, then the same request again, which must collide
# (exit code 1) and leave every file as it was.
$safeOutput = Join-Path $mediaRoot "safe-clips"
$safeArguments = @($sourceVideo, $smallJson, "--non-destructive", "--json", "--output-directory", $safeOutput,
    "--execution-id", "archive-smoke", "--preset", "ultrafast", "--crf", "51")
$safeText = (& $cli @safeArguments 2>&1) -join "`n"
$safeResult = $safeText | ConvertFrom-Json
if ($LASTEXITCODE -ne 0 -or -not $safeResult.ok) {
    throw "The packaged CLI safe-mode export failed: $safeText"
}
$safeClips = @(Get-ChildItem -LiteralPath $safeOutput -Filter "*.mp4" -File)
if ($safeClips.Count -ne 3) {
    throw "Expected 3 safe-mode clips, found $($safeClips.Count)."
}
$safeBefore = (Get-ChildItem -LiteralPath $safeOutput -File | Sort-Object Name |
        ForEach-Object { "$($_.Name) $((Get-FileHash -Algorithm SHA256 -LiteralPath $_.FullName).Hash)" }) -join "`n"
$null = & $cli @safeArguments 2>&1
$safeRerunExit = $LASTEXITCODE
$safeAfter = (Get-ChildItem -LiteralPath $safeOutput -File | Sort-Object Name |
        ForEach-Object { "$($_.Name) $((Get-FileHash -Algorithm SHA256 -LiteralPath $_.FullName).Hash)" }) -join "`n"
if ($safeRerunExit -ne 1 -or $safeBefore -ne $safeAfter) {
    throw "A repeated safe-mode run must exit 1 and change nothing (exit code $safeRerunExit)."
}

# Register and unregister in a throwaway Claude Desktop configuration, with the real packaged server: the handshake
# is real, and the throwaway profile keeps the user's own configuration out of it.
# The package's own program, so discovery finds the server beside it; the isolated copy above holds no server.
$packageCli = Join-Path $packageRoot "VidChopperCLI.exe"
$throwawayHome = Join-Path $workspace "agent-home"
$desktopFolder = Join-Path $throwawayHome "AppData\Roaming\Claude"
New-Item -ItemType Directory -Force -Path $desktopFolder, (Join-Path $throwawayHome "AppData\Local") | Out-Null
$desktopConfig = Join-Path $desktopFolder "claude_desktop_config.json"
Set-Content -LiteralPath $desktopConfig -Value "{`n  `"globalShortcut`": `"Ctrl+Space`"`n}`n" -Encoding utf8
$savedEnvironment = @{}
foreach ($name in @("USERPROFILE", "APPDATA", "LOCALAPPDATA")) { $savedEnvironment[$name] = [Environment]::GetEnvironmentVariable($name) }
$env:USERPROFILE = $throwawayHome
$env:APPDATA = Join-Path $throwawayHome "AppData\Roaming"
$env:LOCALAPPDATA = Join-Path $throwawayHome "AppData\Local"
try {
    $dryRun = ((& $packageCli agent register --client claude-desktop --dry-run) -join "`n") | ConvertFrom-Json
    if ($dryRun.data.outcome -ne "would_register") { throw "agent register --dry-run did not preview the entry." }
    $registered = ((& $packageCli agent register --client claude-desktop) -join "`n") | ConvertFrom-Json
    if ($registered.data.outcome -ne "registered" -or -not $registered.data.verification.ok -or
        $registered.data.verification.server -ne "vidchopper-mcp") {
        throw "agent register did not register the verified packaged server."
    }
    $written = Get-Content -Raw -LiteralPath $desktopConfig | ConvertFrom-Json
    if ($null -eq $written.mcpServers.vidchopper.command -or $written.globalShortcut -ne "Ctrl+Space") {
        throw "The throwaway Claude Desktop configuration is not as registration should leave it."
    }
    $removed = ((& $packageCli agent unregister --client claude-desktop) -join "`n") | ConvertFrom-Json
    $afterRemoval = Get-Content -Raw -LiteralPath $desktopConfig | ConvertFrom-Json
    if ($removed.data.outcome -ne "removed" -or (@($afterRemoval.mcpServers.PSObject.Properties | ForEach-Object { $_.Name }) -contains "vidchopper") -or
        $afterRemoval.globalShortcut -ne "Ctrl+Space") {
        throw "agent unregister did not remove only the vidchopper entry."
    }
}
finally {
    foreach ($name in $savedEnvironment.Keys) { [Environment]::SetEnvironmentVariable($name, $savedEnvironment[$name]) }
}

# The end-to-end tests against these exact packaged programs: the MCP protocol, the asynchronous runs with their
# process containment, and the agent commands.
$e2eTests = @()
if (-not [string]::IsNullOrWhiteSpace($E2eTestDirectory)) {
    $env:VIDCHOPPER_PACKAGED_MCP = $mcp
    $env:VIDCHOPPER_PACKAGED_CLI = Join-Path $packageRoot "VidChopperCLI.exe"
    try {
        foreach ($testName in @("vidchopper_test_mcp_e2e", "vidchopper_test_mcp_runs_e2e", "vidchopper_test_agent_e2e")) {
            $testExecutable = Join-Path $E2eTestDirectory "$testName.exe"
            if (-not (Test-Path -LiteralPath $testExecutable -PathType Leaf)) {
                throw "End-to-end test executable was not found: $testExecutable"
            }
            & $testExecutable
            if ($LASTEXITCODE -ne 0) {
                throw "$testName failed against the packaged programs (exit code $LASTEXITCODE)."
            }
            $e2eTests += $testName
        }
    }
    finally {
        Remove-Item Env:\VIDCHOPPER_PACKAGED_MCP, Env:\VIDCHOPPER_PACKAGED_CLI -ErrorAction SilentlyContinue
    }
}

$readyPath = Join-Path $workspace "gui-ready.txt"
$gui = Join-Path $packageRoot "VidChopper.exe"
$guiProcess = Start-Process -FilePath $gui -ArgumentList @(
    "--demo-scene=workspace",
    "--demo-source=$sourceVideo",
    "--window-size=800x600",
    "--demo-ready-file=$readyPath"
) -PassThru -WindowStyle Hidden
try {
    $deadline = [DateTime]::UtcNow.AddSeconds(30)
    while ([DateTime]::UtcNow -lt $deadline) {
        if (Test-Path -LiteralPath $readyPath) {
            if ((Get-Content -Raw -LiteralPath $readyPath).Trim() -ne "ready") {
                throw "Packaged GUI wrote an invalid ready marker."
            }
            break
        }
        if ($guiProcess.HasExited) {
            throw "Packaged GUI exited before writing its ready marker."
        }
        Start-Sleep -Milliseconds 200
    }
    if (-not (Test-Path -LiteralPath $readyPath)) {
        throw "Packaged GUI did not write its ready marker within 30 seconds."
    }
}
finally {
    if (-not $guiProcess.HasExited) {
        Stop-Process -Id $guiProcess.Id
    }
}

if ([string]::IsNullOrWhiteSpace($EvidencePath)) {
    $EvidencePath = Join-Path $repoRoot "artifacts\release\release-candidate-evidence.json"
}
$EvidencePath = [IO.Path]::GetFullPath($EvidencePath)
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $EvidencePath) | Out-Null
$archiveInfo = Get-Item -LiteralPath $archive
$evidence = [ordered]@{
    schemaVersion = 1
    version = $Version
    archiveName = $archiveInfo.Name
    archiveBytes = $archiveInfo.Length
    archiveSha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $archive).Hash
    cliVersion = $versionOutput
    mcpVersion = $mcpVersionOutput
    mcpToolContractVersion = $described.tool_contract_version
    mcpTools = $describedTools.Count
    agentSkillsBundled = $skillRecords
    agentSkillsPackageManifestSha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $packagedPackageManifestPath).Hash.ToLowerInvariant()
    agentSkillsSourceCommit = $skillPackage.sourceCommit
    installManifestSha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $packageRoot "vidchopper-install.json")).Hash.ToLowerInvariant()
    installManifestVerifiedByDiscovery = $true
    safeModeExportClips = $safeClips.Count
    safeModeRepeatCollided = $true
    agentRegisterUnregister = $true
    e2eTestsAgainstPackage = $e2eTests
    bundledExamplesPlanned = 2
    chapterBuilderPlanned = 16
    chapterBuilderExported = 16
    chapterDurationsVerified = 16
    guiReady = $true
    packagedCliQtFree = $true
    ffmpegBundled = $false
    runnerOS = [Environment]::OSVersion.VersionString
    verifiedAtUtc = [DateTime]::UtcNow.ToString("o")
}
$evidence | ConvertTo-Json | Set-Content -LiteralPath $EvidencePath -Encoding utf8
Write-Output "Release archive smoke test passed: $EvidencePath"
