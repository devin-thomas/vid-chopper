param(
    [ValidateSet("Check", "Write", "Declarations")][string]$Mode = "Check",
    [string]$SourceCommit = ""
)

# Validates the three first-party agent skills and builds their deterministic release artifacts.
#
#   Check  Validate the canonical skills against the product source, then rebuild every artifact of the current
#          skill version in a temporary folder, from the skill files at the source commit the artifacts record,
#          and require byte equality with the tracked copy. The canonical skills may be ahead of that commit: a
#          released version keeps its bytes while later fixes land on main. The older skill versions are
#          immutable too: they are checked against their own manifests and digests and never regenerated.
#   Write  Regenerate the dvn.json files and the current version's artifacts. Needs -SourceCommit, an ancestor
#          of HEAD whose skill files equal the working tree. Run it when a skill set is released, never for a
#          version that has already been released.
#   Declarations
#          Regenerate only the dvn.json files, so that skillBlobSha and gitBlobSha follow the canonical skill
#          files after an edit. The generated artifacts of a released version stay as they are.
#
# The skill version stream is independent of the application release number: the artifacts of a version are
# written once, when that skill set is released, and then never change. The stable routes under /agents/<skill>/
# serve the latest released copy, so they stay equal to the versioned routes until the next release.

$ErrorActionPreference = "Stop"
Set-StrictMode -Version Latest

$repoRoot = Split-Path -Parent $PSScriptRoot
$skillVersion = "2.0.0"
$productVersion = "2.0.0"
$skillContractVersion = 3
$packageName = "vidchopper-skills"
$siteOrigin = "https://vidchopper.app"
$skillsRepoRoot = ".agents/skills"
$packageReadmeRepoPath = "packaging/agent-skills/README.md"
$artifactRepoRoot = "packaging/releases/agent-skills/v$skillVersion"
$artifactRoot = Join-Path $repoRoot ($artifactRepoRoot.Replace("/", [IO.Path]::DirectorySeparatorChar))
$utf8NoBom = [Text.UTF8Encoding]::new($false, $true)
# Where Get-SkillPath reads skill files from. It is the working tree, except while the released artifacts are
# rebuilt from the skill files at their recorded source commit.
$script:skillSourceRoot = $repoRoot
$indexSchema = "https://schemas.agentskills.io/discovery/0.2.0/schema.json"

# Agent-side flags added in 1.4.0. Skill artifacts of earlier versions must never list them.
$flagsAddedInSafeMode = @("--execution-id", "--json", "--non-destructive", "--output-directory")
$legacyVersions = @("0.3.0-beta", "1.0.0", "1.2.0")

$skills = [ordered]@{
    "vidchopper" = [ordered]@{
        Description = "Connect an agent to VidChopper and choose between its command line and MCP server."
        Files = @("SKILL.md", "agents/openai.yaml", "references/connect.md")
        Metadata = [ordered]@{
            "vidchopper.skill-contract-version" = "3"
            "vidchopper.product-version" = $productVersion
        }
        AssetPairs = [ordered]@{}
        RequiredText = @(
            "It needs no account and no internet connection.",
            "Every VidChopper export is create-only",
            "agent status",
            "agent register --client",
            "does not show who published it"
        )
    }
    "vidchopper-cli" = [ordered]@{
        Description = "Cut local videos into chapter clips with VidChopperCLI in create-only safe mode."
        Files = @(
            "SKILL.md", "agents/openai.yaml",
            "assets/chapter-config.example.json", "assets/chapter-config.example.yaml",
            "assets/chapter-config.schema.json", "assets/chapterbuilder-tns-2xko-36.json",
            "references/chapterfile.md", "references/cli.md", "references/live.md", "references/manifests.md"
        )
        Metadata = [ordered]@{
            "vidchopper.skill-contract-version" = "3"
            "vidchopper.cli-version" = $productVersion
            "vidchopper.chapterfile-schema-version" = "1"
            "vidchopper.export-manifest-schema-version" = "1"
        }
        AssetPairs = [ordered]@{
            "assets/chapter-config.schema.json" = "docs/schemas/chapter-config/v1/schema.json"
            "assets/chapter-config.example.json" = "examples/chapter-config/v1/chapter-config.json"
            "assets/chapter-config.example.yaml" = "examples/chapter-config/v1/chapter-config.yaml"
            "assets/chapterbuilder-tns-2xko-36.json" = "tests/fixtures/chapterbuilder/tns-2xko-36-chapters.json"
        }
        RequiredText = @(
            "Run every export with ``--non-destructive``.",
            "Work in the open window",
            "OUTPUT_COLLISION",
            "v1.2.0/SKILL.md"
        )
    }
    "vidchopper-mcp" = [ordered]@{
        Description = "Cut local videos into chapter clips through the VidChopper MCP server tools."
        Files = @(
            "SKILL.md", "agents/openai.yaml",
            "assets/chapter-config.example.json", "assets/chapter-config.schema.json",
            "assets/export-request.batch.json", "assets/export-request.inline.json",
            "references/export-requests.md", "references/runs-and-errors.md", "references/tools.md"
        )
        Metadata = [ordered]@{
            "vidchopper.skill-contract-version" = "3"
            "vidchopper.mcp-version" = $productVersion
            "vidchopper.tool-contract-version" = "2"
            "vidchopper.chapterfile-schema-version" = "1"
            "vidchopper.export-manifest-schema-version" = "1"
        }
        AssetPairs = [ordered]@{
            "assets/chapter-config.schema.json" = "docs/schemas/chapter-config/v1/schema.json"
            "assets/chapter-config.example.json" = "examples/chapter-config/v1/chapter-config.json"
        }
        RequiredText = @(
            "Work in the open window",
            "The server is create-only.",
            "wait_seconds",
            "get_export_result",
            "OUTPUT_COLLISION"
        )
    }
}
$skillNames = @($skills.Keys)
$jsonAssetTypes = @(".json")

function Invoke-Git {
    param([Parameter(Mandatory = $true)][string[]]$GitArguments)

    $output = @(& git -C $repoRoot @GitArguments 2>&1)
    if ($LASTEXITCODE -ne 0) {
        throw "git $($GitArguments -join ' ') failed:`n$($output -join "`n")"
    }
    return $output
}

function Get-LowerSha256 {
    param([Parameter(Mandatory = $true)][string]$Path)

    return (Get-FileHash -Algorithm SHA256 -LiteralPath $Path).Hash.ToLowerInvariant()
}

function Get-StreamSha256 {
    param([Parameter(Mandatory = $true)][IO.Stream]$Stream)

    $algorithm = [Security.Cryptography.SHA256]::Create()
    try {
        return [Convert]::ToHexString($algorithm.ComputeHash($Stream)).ToLowerInvariant()
    }
    finally {
        $algorithm.Dispose()
    }
}

function Sort-Ordinal {
    # Ordinal ordering keeps generated files identical on every runner and culture.
    param([Parameter(Mandatory = $true)][AllowEmptyCollection()][object[]]$Items, [string]$Key = "")

    $list = [Collections.Generic.List[object]]::new()
    foreach ($item in $Items) { $list.Add($item) }
    $list.Sort([Comparison[object]]{
            param($left, $right)
            if ($Key -eq "") { return [string]::CompareOrdinal([string]$left, [string]$right) }
            return [string]::CompareOrdinal([string]$left.$Key, [string]$right.$Key)
        })
    return @($list)
}

function Get-RepoPath {
    param([Parameter(Mandatory = $true)][string]$Relative)

    return Join-Path $repoRoot $Relative.Replace("/", [IO.Path]::DirectorySeparatorChar)
}

function Get-SkillPath {
    param([Parameter(Mandatory = $true)][string]$Skill, [string]$Relative = "")

    $path = Join-Path $script:skillSourceRoot "$skillsRepoRoot/$Skill".Replace("/", [IO.Path]::DirectorySeparatorChar)
    if ($Relative -ne "") {
        $path = Join-Path $path $Relative.Replace("/", [IO.Path]::DirectorySeparatorChar)
    }
    return $path
}

function Get-GitBlob {
    param([Parameter(Mandatory = $true)][string]$Spec)

    return (@(Invoke-Git -GitArguments @("rev-parse", $Spec)))[-1].Trim()
}

function Get-WorkingBlob {
    param([Parameter(Mandatory = $true)][string]$RepoPath)

    return (@(Invoke-Git -GitArguments @("hash-object", "--path=$RepoPath", "--", $RepoPath)))[-1].Trim()
}

function Get-GitBlobBytes {
    # Exact bytes of a file at a commit, with no line-ending or filter conversion.
    param([Parameter(Mandatory = $true)][string]$Spec)

    $info = [Diagnostics.ProcessStartInfo]::new("git")
    foreach ($argument in @("-C", $repoRoot, "cat-file", "blob", $Spec)) { $info.ArgumentList.Add($argument) }
    $info.RedirectStandardOutput = $true
    $info.UseShellExecute = $false
    $process = [Diagnostics.Process]::Start($info)
    try {
        $memory = [IO.MemoryStream]::new()
        $process.StandardOutput.BaseStream.CopyTo($memory)
        $process.WaitForExit()
        if ($process.ExitCode -ne 0) {
            throw "git cat-file blob $Spec failed."
        }
        return $memory.ToArray()
    }
    finally {
        $process.Dispose()
    }
}

function Assert-StringArraysEqual {
    param(
        [Parameter(Mandatory = $true)][AllowEmptyCollection()][string[]]$Actual,
        [Parameter(Mandatory = $true)][AllowEmptyCollection()][string[]]$Expected,
        [Parameter(Mandatory = $true)][string]$Label
    )

    $actualJson = ConvertTo-Json @($Actual | Sort-Object -Unique) -Compress
    $expectedJson = ConvertTo-Json @($Expected | Sort-Object -Unique) -Compress
    if ($actualJson -ne $expectedJson) {
        throw "$Label drifted. Expected $expectedJson, got $actualJson."
    }
}

function Assert-PortableText {
    param([Parameter(Mandatory = $true)][string]$Path)

    $bytes = [IO.File]::ReadAllBytes($Path)
    if ($bytes.Length -ge 3 -and $bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF) {
        throw "Agent skill text must not use a UTF-8 byte-order mark: $Path"
    }
    try {
        $text = $utf8NoBom.GetString($bytes)
    }
    catch {
        throw "Agent skill text must be valid UTF-8: $Path"
    }
    if ($text.Contains("`r")) {
        throw "Agent skill text must use LF line endings: $Path"
    }
    if (-not $text.EndsWith("`n", [StringComparison]::Ordinal)) {
        throw "Agent skill text must end with a newline: $Path"
    }
    return $text
}

function Write-Utf8Lf {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)][string]$Text
    )

    $normalized = $Text.Replace("`r`n", "`n").Replace("`r", "`n")
    if (-not $normalized.EndsWith("`n", [StringComparison]::Ordinal)) {
        $normalized += "`n"
    }
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Path) | Out-Null
    [IO.File]::WriteAllText($Path, $normalized, $utf8NoBom)
}

function Get-SourceText {
    param([Parameter(Mandatory = $true)][string]$RepoPath)

    return [IO.File]::ReadAllText((Get-RepoPath $RepoPath))
}

# ---------------------------------------------------------------------------------------------------------
# Product facts the skill references document. They are read from the source, so a flag, tool or error code
# cannot change without the skill noticing.

function Get-ProductContract {
    $cliSource = Get-SourceText "src/cli/cli_arguments.cpp"
    $accepted = @([regex]::Matches($cliSource,
            'constexpr auto flag_\w+ = std::string_view \{"(?<flag>--[a-z0-9-]+)"\};') |
        ForEach-Object { $_.Groups['flag'].Value } | Sort-Object -Unique)
    $rejectedBlock = [regex]::Match($cliSource, 'unsafe_flags = std::array<std::string_view, \d+> \{(?<body>.*?)\};',
        [Text.RegularExpressions.RegexOptions]::Singleline)
    if (-not $rejectedBlock.Success) {
        throw "src/cli/cli_arguments.cpp no longer declares unsafe_flags."
    }
    $rejected = @([regex]::Matches($rejectedBlock.Groups['body'].Value, '"(?<flag>-{1,2}[a-z-]+)"') |
        ForEach-Object { $_.Groups['flag'].Value } | Sort-Object -Unique)

    $tools = @()
    foreach ($file in @(Get-ChildItem -LiteralPath (Get-RepoPath "src/mcp") -Filter "*tool*.cpp")) {
        $text = [IO.File]::ReadAllText($file.FullName)
        $tools += @([regex]::Matches($text, '\.name = "(?<name>[a-z_]+)",\s*\.description') |
            ForEach-Object { $_.Groups['name'].Value })
    }
    $registry = @("src/mcp/tool_registry.hpp", "src/live/live_protocol.hpp", "src/live/live_client.hpp", "src/live/window_actions.hpp" |
        ForEach-Object { Get-SourceText $_ }) -join "`n"
    $errorCodes = @([regex]::Matches($registry,
            'inline constexpr auto \w+ = std::string_view \{"(?<code>[A-Z][A-Z_]+)"\};') |
        ForEach-Object { $_.Groups['code'].Value } | Sort-Object -Unique)

    return [pscustomobject]@{
        AcceptedFlags = $accepted
        RejectedFlags = $rejected
        Tools = @($tools | Sort-Object -Unique)
        ErrorCodes = $errorCodes
    }
}

# ---------------------------------------------------------------------------------------------------------
# Canonical skill checks.

function Get-Frontmatter {
    param([Parameter(Mandatory = $true)][string]$SkillText, [Parameter(Mandatory = $true)][string]$Label)

    if ($SkillText -notmatch '(?s)\A---\n(?<frontmatter>.*?)\n---\n') {
        throw "$Label frontmatter is missing or malformed."
    }
    return $Matches.frontmatter
}

function Get-RelativeLinks {
    param([Parameter(Mandatory = $true)][string]$Text)

    $links = @()
    foreach ($match in [regex]::Matches($Text, '\]\((?<path>[^)\s]+)\)')) {
        $target = $match.Groups['path'].Value
        if ($target -match '^(?:[a-z][a-z0-9+.-]*:|#|/)') {
            continue
        }
        $links += ($target -replace '[#?].*$', '')
    }
    foreach ($match in [regex]::Matches($Text, '`(?<path>\.\./[a-z0-9._/-]+)`')) {
        $links += $match.Groups['path'].Value
    }
    return @($links | Where-Object { $_ -ne "" } | Sort-Object -Unique)
}

function Assert-SkillFiles {
    param([Parameter(Mandatory = $true)][string]$Skill)

    $definition = $skills[$Skill]
    $skillRepoRoot = "$skillsRepoRoot/$Skill"
    $tracked = @(Invoke-Git -GitArguments @("ls-files", "--cached", "--others", "--exclude-standard", "--", $skillRepoRoot)) |
        ForEach-Object { $_.Trim().Substring($skillRepoRoot.Length + 1).Replace("\", "/") }
    Assert-StringArraysEqual -Actual $tracked -Expected (@($definition.Files) + @("dvn.json")) `
        -Label "Tracked $Skill inventory"

    foreach ($relative in $definition.Files) {
        $path = Get-SkillPath $Skill $relative
        if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
            throw "Agent skill file is missing: $Skill/$relative"
        }
        $item = Get-Item -LiteralPath $path -Force
        if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
            throw "Agent skill files must not be links or reparse points: $Skill/$relative"
        }
        $text = Assert-PortableText -Path $path
        if ($relative.EndsWith(".json", [StringComparison]::Ordinal)) {
            try { [void]($text | ConvertFrom-Json) }
            catch { throw "Agent skill JSON does not parse: $Skill/$relative" }
        }
    }
}

function Assert-SkillEntry {
    param([Parameter(Mandatory = $true)][string]$Skill)

    $definition = $skills[$Skill]
    $skillText = Assert-PortableText -Path (Get-SkillPath $Skill "SKILL.md")
    if (($skillText -split "`n").Count -gt 500) {
        throw "$Skill/SKILL.md must stay at or below 500 lines."
    }
    $frontmatter = Get-Frontmatter -SkillText $skillText -Label "$Skill/SKILL.md"
    if ($frontmatter -notmatch "(?m)^name: $([regex]::Escape($Skill))$") {
        throw "$Skill/SKILL.md name must equal its folder name."
    }
    if ($frontmatter -notmatch '(?m)^description: (?<description>.+)$') {
        throw "$Skill/SKILL.md needs a description."
    }
    if ($Matches.description.Length -gt 1024) {
        throw "$Skill/SKILL.md description must stay at or below 1024 characters."
    }
    if ($frontmatter -notmatch '(?m)^license: MIT$') {
        throw "$Skill/SKILL.md must declare the MIT license."
    }
    foreach ($key in $definition.Metadata.Keys) {
        $expected = "$($key): `"$($definition.Metadata[$key])`""
        if (-not $frontmatter.Contains($expected, [StringComparison]::Ordinal)) {
            throw "$Skill/SKILL.md frontmatter contract drifted: $expected"
        }
    }
    foreach ($requiredText in $definition.RequiredText) {
        if (-not $skillText.Contains($requiredText, [StringComparison]::Ordinal)) {
            throw "$Skill/SKILL.md contract drifted: $requiredText"
        }
    }
    foreach ($file in $definition.Files) {
        if ($file.EndsWith(".md", [StringComparison]::Ordinal)) {
            $text = [IO.File]::ReadAllText((Get-SkillPath $Skill $file))
            if ($text -match '(?i)\bTODO\b|\[TODO') {
                throw "$Skill/$file still contains placeholder text."
            }
        }
    }

    $openAiYaml = Assert-PortableText -Path (Get-SkillPath $Skill "agents/openai.yaml")
    if ($openAiYaml -notmatch '(?m)^  display_name: ".+"$' -or
        -not $openAiYaml.Contains("Use `$$Skill", [StringComparison]::Ordinal)) {
        throw "$Skill/agents/openai.yaml no longer matches the skill interface."
    }
}

function Assert-SkillLinks {
    # Returns the cross-skill edges as "<from file>-><to file>" strings.
    $edges = @()
    foreach ($skill in $skillNames) {
        foreach ($file in @($skills[$skill].Files | Where-Object { $_.EndsWith(".md", [StringComparison]::Ordinal) })) {
            $fromDirectory = Split-Path -Parent (Get-SkillPath $skill $file)
            $text = [IO.File]::ReadAllText((Get-SkillPath $skill $file))
            foreach ($link in @(Get-RelativeLinks -Text $text)) {
                $resolved = [IO.Path]::GetFullPath((Join-Path $fromDirectory $link.Replace("/", [IO.Path]::DirectorySeparatorChar)))
                if (-not (Test-Path -LiteralPath $resolved -PathType Leaf)) {
                    throw "$skill/$file links to a missing file: $link"
                }
                $skillsRoot = [IO.Path]::GetFullPath((Get-RepoPath $skillsRepoRoot)).TrimEnd([IO.Path]::DirectorySeparatorChar) +
                    [IO.Path]::DirectorySeparatorChar
                if (-not $resolved.StartsWith($skillsRoot, [StringComparison]::OrdinalIgnoreCase)) {
                    throw "$skill/$file links outside the skills folder: $link"
                }
                $target = $resolved.Substring($skillsRoot.Length).Replace([IO.Path]::DirectorySeparatorChar, "/")
                if ($target.Split("/")[0] -ne $skill) {
                    $edges += "$skill/$file->$target"
                }
            }
        }
    }
    return $edges
}

function Assert-RoutingGraph {
    param([Parameter(Mandatory = $true)][AllowEmptyCollection()][string[]]$Edges)

    # Cross-skill links form a graph of files. Routing must not loop, and the only skill file another skill may
    # depend on, apart from the router's two SKILL.md files, is the leaf references/connect.md.
    $allowed = @(
        "vidchopper/SKILL.md->vidchopper-cli/SKILL.md",
        "vidchopper/SKILL.md->vidchopper-mcp/SKILL.md",
        "vidchopper-mcp/SKILL.md->vidchopper/references/connect.md"
    )
    Assert-StringArraysEqual -Actual $Edges -Expected $allowed -Label "Cross-skill links"
    $graph = @{}
    foreach ($edge in $Edges) {
        $from, $to = $edge -split "->", 2
        if (-not $graph.ContainsKey($from)) { $graph[$from] = @() }
        $graph[$from] += $to
    }
    $state = @{}
    function Visit {
        param([string]$Node)
        if ($state[$Node] -eq 1) { throw "Skill routing is circular at $Node." }
        if ($state[$Node] -eq 2) { return }
        $state[$Node] = 1
        foreach ($next in @($graph[$Node])) {
            if ($null -ne $next) { Visit -Node $next }
        }
        $state[$Node] = 2
    }
    foreach ($node in @($graph.Keys)) { Visit -Node $node }
    if ($graph.ContainsKey("vidchopper/references/connect.md")) {
        throw "references/connect.md must stay a leaf."
    }
}

function Assert-SkillAssets {
    foreach ($skill in $skillNames) {
        foreach ($pair in $skills[$skill].AssetPairs.GetEnumerator()) {
            $skillAssetPath = "$skillsRepoRoot/$skill/$($pair.Key)"
            $skillBlob = Get-WorkingBlob $skillAssetPath
            $canonicalBlob = Get-WorkingBlob $pair.Value
            if ($skillBlob -ne $canonicalBlob) {
                throw "Bundled skill asset drifted from $($pair.Value): $skill/$($pair.Key)"
            }
        }
    }
    $schema = Get-Content -Raw -LiteralPath (Get-SkillPath "vidchopper-cli" "assets/chapter-config.schema.json") |
        ConvertFrom-Json
    if ($schema.properties.version.const -ne 1) {
        throw "Bundled ChapterFile schema version must be 1."
    }
}

function Assert-ProductReferences {
    param([Parameter(Mandatory = $true)]$Contract)

    $cliReference = Assert-PortableText -Path (Get-SkillPath "vidchopper-cli" "references/cli.md")
    $documentedFlags = @([regex]::Matches($cliReference, '(?m)^\| `(?<flag>--[a-z0-9-]+)` \|') |
        ForEach-Object { $_.Groups['flag'].Value })
    Assert-StringArraysEqual -Actual $documentedFlags -Expected $Contract.AcceptedFlags -Label "Documented CLI flags"
    foreach ($flag in $Contract.RejectedFlags) {
        if (-not $cliReference.Contains("``$flag``", [StringComparison]::Ordinal)) {
            throw "references/cli.md does not name the rejected safe-mode option $flag."
        }
    }
    $cliSkill = Get-Content -Raw -LiteralPath (Get-SkillPath "vidchopper-cli" "SKILL.md")
    foreach ($form in @('--non-destructive --json', '& "C:\Tools\VidChopper\VidChopperCLI.exe" "C:\Videos\talk.mp4"')) {
        if (-not $cliSkill.Contains($form, [StringComparison]::Ordinal)) {
            throw "vidchopper-cli/SKILL.md is missing a command example: $form"
        }
    }

    $toolsReference = Assert-PortableText -Path (Get-SkillPath "vidchopper-mcp" "references/tools.md")
    $documentedTools = @([regex]::Matches($toolsReference, '(?m)^\| `(?<tool>[a-z_]+)` \|') |
        ForEach-Object { $_.Groups['tool'].Value })
    Assert-StringArraysEqual -Actual $documentedTools -Expected $Contract.Tools -Label "Documented MCP tools"
    if ($Contract.Tools.Count -ne 20) {
        throw "The MCP server must expose 20 tools; found $($Contract.Tools.Count)."
    }
    $mcpSkill = Get-Content -Raw -LiteralPath (Get-SkillPath "vidchopper-mcp" "SKILL.md")
    foreach ($tool in @("get_capabilities", "start_export", "get_export_status", "get_export_result")) {
        if (-not $mcpSkill.Contains($tool, [StringComparison]::Ordinal)) {
            throw "vidchopper-mcp/SKILL.md does not use $tool."
        }
    }

    $errorsReference = Assert-PortableText -Path (Get-SkillPath "vidchopper-mcp" "references/runs-and-errors.md")
    $documentedCodes = @([regex]::Matches($errorsReference, '(?m)^\| (?<cell>`[A-Z_]+`(?:, `[A-Z_]+`)*) \|') |
        ForEach-Object { [regex]::Matches($_.Groups['cell'].Value, '[A-Z][A-Z_]+') | ForEach-Object { $_.Value } })
    foreach ($code in $Contract.ErrorCodes) {
        if ($code -notin $documentedCodes) {
            throw "references/runs-and-errors.md does not document the MCP error code $code."
        }
    }
    foreach ($code in $documentedCodes) {
        $found = @(& git -C $repoRoot grep -l -F "`"$code`"" -- src/mcp src/request src/services src/live)
        if ($found.Count -eq 0) {
            throw "references/runs-and-errors.md documents $code, which no source file defines."
        }
    }
}

function Assert-DvnDeclarations {
    param([switch]$Write)

    foreach ($skill in $skillNames) {
        $resources = @($skills[$skill].Files |
            Where-Object { $_.StartsWith("assets/", [StringComparison]::Ordinal) -or $_.StartsWith("references/", [StringComparison]::Ordinal) } |
            Sort-Object)
        $index = 0
        $entries = @($resources | ForEach-Object {
                $entry = [ordered]@{
                    key = "reference-$index"
                    path = $_
                    gitBlobSha = Get-WorkingBlob "$skillsRepoRoot/$skill/$_"
                    required = "optional"
                }
                $index += 1
                $entry
            })
        $declaration = [ordered]@{
            schemaVersion = 1
            skillName = $skill
            skillBlobSha = Get-WorkingBlob "$skillsRepoRoot/$skill/SKILL.md"
            auditComplete = $true
            resources = $entries
            stages = @()
            dependencies = @()
        }
        $text = ($declaration | ConvertTo-Json -Depth 10)
        $path = Get-SkillPath $skill "dvn.json"
        if ($Write) {
            Write-Utf8Lf -Path $path -Text $text
        }
        elseif ((Assert-PortableText -Path $path) -ne ($text.Replace("`r`n", "`n") + "`n")) {
            throw "$skill/dvn.json is out of date; run Write mode."
        }
    }
}

function Assert-CanonicalSkills {
    $directorySkills = @(Invoke-Git -GitArguments @("ls-files", "--cached", "--others", "--exclude-standard", "--", ".agents/skills/*/SKILL.md")) |
        ForEach-Object { $_.Trim().Replace("\", "/") }
    Assert-StringArraysEqual -Actual $directorySkills -Expected @($skillNames | ForEach-Object { "$skillsRepoRoot/$_/SKILL.md" }) `
        -Label "Project-scanning harness discovery"
    $allTracked = @(Invoke-Git -GitArguments @("ls-files", "--cached", "--others", "--exclude-standard", "--", $skillsRepoRoot)) | ForEach-Object { $_.Trim() }
    $expectedTracked = @()
    foreach ($skill in $skillNames) {
        $expectedTracked += @($skills[$skill].Files + "dvn.json") | ForEach-Object { "$skillsRepoRoot/$skill/$_" }
    }
    Assert-StringArraysEqual -Actual $allTracked -Expected $expectedTracked -Label "Tracked agent skills"

    foreach ($skill in $skillNames) {
        Assert-SkillFiles -Skill $skill
        Assert-SkillEntry -Skill $skill
    }
    Assert-RoutingGraph -Edges @(Assert-SkillLinks)
    Assert-SkillAssets
    $contract = Get-ProductContract
    Assert-ProductReferences -Contract $contract
    return $contract
}

function Resolve-SourceCommit {
    # With -CanonicalMayBeAhead the skill files at the commit may differ from HEAD: a released skill set keeps its
    # recorded source commit while later fixes land on main. Write mode never allows that.
    param([Parameter(Mandatory = $true)][string]$Commit, [switch]$CanonicalMayBeAhead)

    if ($Commit -notmatch '^[a-f0-9]{40}$') {
        throw "SourceCommit must be a full lowercase Git commit SHA."
    }
    $resolved = (@(Invoke-Git -GitArguments @("rev-parse", "$Commit^{commit}")))[-1].Trim()
    if ($resolved -ne $Commit) {
        throw "SourceCommit did not resolve exactly: $Commit"
    }
    & git -C $repoRoot merge-base --is-ancestor $Commit HEAD
    if ($LASTEXITCODE -ne 0) {
        throw "SourceCommit must remain an ancestor of HEAD: $Commit"
    }

    $paths = @($packageReadmeRepoPath)
    foreach ($skill in $skillNames) {
        $paths += @($skills[$skill].Files | ForEach-Object { "$skillsRepoRoot/$skill/$_" })
    }
    foreach ($repoPath in $paths) {
        $sourceBlob = Get-GitBlob "${Commit}:$repoPath"
        if ($CanonicalMayBeAhead) {
            continue
        }
        $headBlob = Get-GitBlob "HEAD:$repoPath"
        if ($sourceBlob -ne $headBlob) {
            throw "SourceCommit does not identify the canonical $repoPath bytes."
        }
        if ((Get-WorkingBlob $repoPath) -ne $headBlob) {
            throw "Canonical skill has uncommitted byte drift: $repoPath"
        }
    }
    return $Commit
}

# ---------------------------------------------------------------------------------------------------------
# Deterministic archives.

function Set-DeterministicZipPlatform {
    param([Parameter(Mandatory = $true)][string]$Path)

    $bytes = [IO.File]::ReadAllBytes($Path)
    $minimumEocdLength = 22
    $maximumCommentLength = 65535
    $minimumOffset = [Math]::Max(0, $bytes.Length - $minimumEocdLength - $maximumCommentLength)
    $eocdOffset = -1
    for ($index = $bytes.Length - $minimumEocdLength; $index -ge $minimumOffset; --$index) {
        if ($bytes[$index] -eq 0x50 -and $bytes[$index + 1] -eq 0x4B -and
            $bytes[$index + 2] -eq 0x05 -and $bytes[$index + 3] -eq 0x06) {
            $eocdOffset = $index
            break
        }
    }
    if ($eocdOffset -lt 0) {
        throw "Generated agent skill ZIP has no end-of-central-directory record."
    }

    $entryCount = [BitConverter]::ToUInt16($bytes, $eocdOffset + 10)
    $centralOffset = [int][BitConverter]::ToUInt32($bytes, $eocdOffset + 16)
    for ($entryIndex = 0; $entryIndex -lt $entryCount; ++$entryIndex) {
        if ($centralOffset + 46 -gt $eocdOffset -or
            $bytes[$centralOffset] -ne 0x50 -or $bytes[$centralOffset + 1] -ne 0x4B -or
            $bytes[$centralOffset + 2] -ne 0x01 -or $bytes[$centralOffset + 3] -ne 0x02) {
            throw "Generated agent skill ZIP has a malformed central directory."
        }
        $bytes[$centralOffset + 5] = 3 # Pin the ZIP creator platform to Unix on every runner.
        $nameLength = [BitConverter]::ToUInt16($bytes, $centralOffset + 28)
        $extraLength = [BitConverter]::ToUInt16($bytes, $centralOffset + 30)
        $commentLength = [BitConverter]::ToUInt16($bytes, $centralOffset + 32)
        $centralOffset += 46 + $nameLength + $extraLength + $commentLength
    }
    if ($centralOffset -ne $eocdOffset) {
        throw "Generated agent skill ZIP central-directory size drifted."
    }
    [IO.File]::WriteAllBytes($Path, $bytes)
}

function New-DeterministicArchive {
    # Entries is a list of @{ Name = <entry name>; Path = <file on disk> }; names are stored sorted ordinally.
    param(
        [Parameter(Mandatory = $true)][string]$Destination,
        [Parameter(Mandatory = $true)][object[]]$Entries
    )

    $fullDestination = [IO.Path]::GetFullPath($Destination)
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $fullDestination) | Out-Null
    if (Test-Path -LiteralPath $fullDestination) {
        Remove-Item -LiteralPath $fullDestination -Force
    }

    Add-Type -AssemblyName System.IO.Compression
    $stream = [IO.File]::Open($fullDestination, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write)
    try {
        $archive = [IO.Compression.ZipArchive]::new(
            $stream,
            [IO.Compression.ZipArchiveMode]::Create,
            $false,
            [Text.Encoding]::UTF8
        )
        try {
            foreach ($item in @(Sort-Ordinal -Items $Entries -Key "Name")) {
                $entry = $archive.CreateEntry($item.Name, [IO.Compression.CompressionLevel]::NoCompression)
                $entry.LastWriteTime = [DateTimeOffset]::new(1980, 1, 1, 0, 0, 0, [TimeSpan]::Zero)
                $entry.ExternalAttributes = -2119958528 # regular file, mode 0644
                $input = [IO.File]::OpenRead($item.Path)
                try {
                    $output = $entry.Open()
                    try {
                        $input.CopyTo($output)
                    }
                    finally {
                        $output.Dispose()
                    }
                }
                finally {
                    $input.Dispose()
                }
            }
        }
        finally {
            $archive.Dispose()
        }
    }
    finally {
        $stream.Dispose()
    }
    Set-DeterministicZipPlatform -Path $fullDestination
}

function Get-SkillFileEntries {
    param([Parameter(Mandatory = $true)][string]$Skill, [string]$Prefix = "")

    return @($skills[$Skill].Files | ForEach-Object {
            @{ Name = "$Prefix$_"; Path = (Get-SkillPath $Skill $_) }
        })
}

function Get-SkillFileHashes {
    param([Parameter(Mandatory = $true)][string]$Skill, [string]$Prefix = "")

    return @(Sort-Ordinal -Items @($skills[$Skill].Files) | ForEach-Object {
            [ordered]@{ path = "$Prefix$_"; sha256 = Get-LowerSha256 -Path (Get-SkillPath $Skill $_) }
        })
}

function Get-SkillUrl {
    param([string]$Skill, [string]$Version = "", [string]$Leaf)

    if ($Version -eq "") { return "$siteOrigin/agents/$Skill/$Leaf" }
    return "$siteOrigin/agents/$Skill/v$Version/$Leaf"
}

function Write-GeneratedArtifacts {
    param(
        [Parameter(Mandatory = $true)][string]$OutputRoot,
        [Parameter(Mandatory = $true)][string]$Commit,
        [Parameter(Mandatory = $true)]$Contract
    )

    New-Item -ItemType Directory -Force -Path $OutputRoot | Out-Null
    $packageSkills = @()
    $packageFiles = @()
    $readmePath = Join-Path $script:skillSourceRoot $packageReadmeRepoPath.Replace("/", [IO.Path]::DirectorySeparatorChar)
    $packageEntries = @(@{ Name = "README.md"; Path = $readmePath })
    $indexSkills = @()

    foreach ($skill in $skillNames) {
        $skillOutput = Join-Path $OutputRoot $skill
        $archive = Join-Path $skillOutput "$skill.zip"
        New-DeterministicArchive -Destination $archive -Entries (Get-SkillFileEntries -Skill $skill)
        Copy-Item -LiteralPath (Get-SkillPath $skill "SKILL.md") -Destination (Join-Path $skillOutput "SKILL.md") -Force

        $manifest = [ordered]@{
            skillName = $skill
            skillContractVersion = $skillContractVersion
            skillVersion = $skillVersion
            productVersion = $productVersion
        }
        if ($skill -eq "vidchopper-cli") {
            $manifest["cliVersion"] = $productVersion
        }
        if ($skill -eq "vidchopper-mcp") {
            $manifest["mcpVersion"] = $productVersion
            $manifest["toolContractVersion"] = [int][regex]::Match((Get-SourceText "src/mcp/app.cpp"),
                '"tool_contract_version"\] = (\d+);').Groups[1].Value
        }
        if ($skill -ne "vidchopper") {
            $manifest["chapterFileSchemaVersion"] = 1
            $manifest["exportManifestSchemaVersion"] = 1
        }
        $manifest["skillSha256"] = Get-LowerSha256 -Path (Get-SkillPath $skill "SKILL.md")
        $manifest["skillArchiveSha256"] = Get-LowerSha256 -Path $archive
        if ($skills[$skill].AssetPairs.Contains("assets/chapter-config.schema.json")) {
            $manifest["chapterFileSchemaSha256"] = Get-LowerSha256 -Path (Get-SkillPath $skill "assets/chapter-config.schema.json")
        }
        $manifest["sourceCommit"] = $Commit
        $manifest["repositoryPath"] = "$skillsRepoRoot/$skill/SKILL.md"
        $manifest["stableUrl"] = Get-SkillUrl -Skill $skill -Leaf "SKILL.md"
        $manifest["versionedUrl"] = Get-SkillUrl -Skill $skill -Version $skillVersion -Leaf "SKILL.md"
        $manifest["archiveUrl"] = Get-SkillUrl -Skill $skill -Version $skillVersion -Leaf "$skill.zip"
        if ($skill -eq "vidchopper-cli") {
            $manifest["cliFlags"] = @(Sort-Ordinal -Items $Contract.AcceptedFlags)
        }
        if ($skill -eq "vidchopper-mcp") {
            $manifest["tools"] = @(Sort-Ordinal -Items $Contract.Tools)
        }
        $manifest["files"] = Get-SkillFileHashes -Skill $skill
        Write-Utf8Lf -Path (Join-Path $skillOutput "manifest.json") -Text ($manifest | ConvertTo-Json -Depth 10)

        $packageEntries += Get-SkillFileEntries -Skill $skill -Prefix "$skill/"
        $packageFiles += Get-SkillFileHashes -Skill $skill -Prefix "$skill/"
        $packageSkills += [ordered]@{
            name = $skill
            skillSha256 = $manifest["skillSha256"]
            skillArchiveSha256 = $manifest["skillArchiveSha256"]
            manifestSha256 = Get-LowerSha256 -Path (Join-Path $skillOutput "manifest.json")
            manifestUrl = Get-SkillUrl -Skill $skill -Version $skillVersion -Leaf "manifest.json"
            archiveUrl = $manifest["archiveUrl"]
        }
        $indexSkills += [ordered]@{
            name = $skill
            type = "archive"
            description = $skills[$skill].Description
            url = "/agents/$skill/v$skillVersion/$skill.zip"
            digest = "sha256:$($manifest['skillArchiveSha256'])"
        }
    }

    $packageArchive = Join-Path $OutputRoot "$packageName.zip"
    New-DeterministicArchive -Destination $packageArchive -Entries $packageEntries
    $packageFiles += [ordered]@{ path = "README.md"; sha256 = Get-LowerSha256 -Path $readmePath }
    $packageManifest = [ordered]@{
        packageName = $packageName
        skillContractVersion = $skillContractVersion
        skillVersion = $skillVersion
        productVersion = $productVersion
        sourceCommit = $Commit
        packageArchiveSha256 = Get-LowerSha256 -Path $packageArchive
        stableManifestUrl = "$siteOrigin/agents/$packageName/manifest.json"
        versionedManifestUrl = "$siteOrigin/agents/$packageName/v$skillVersion/manifest.json"
        archiveUrl = "$siteOrigin/agents/$packageName/v$skillVersion/$packageName.zip"
        skills = $packageSkills
        files = @(Sort-Ordinal -Items $packageFiles -Key "path")
    }
    Write-Utf8Lf -Path (Join-Path $OutputRoot "manifest.json") -Text ($packageManifest | ConvertTo-Json -Depth 10)

    $index = [ordered]@{
        '$schema' = $indexSchema
        skills = $indexSkills
    }
    Write-Utf8Lf -Path (Join-Path $OutputRoot "index.json") -Text ($index | ConvertTo-Json -Depth 10)
}

function Get-ExpectedArtifactFiles {
    $files = @("index.json", "manifest.json", "$packageName.zip")
    foreach ($skill in $skillNames) {
        $files += @("$skill/SKILL.md", "$skill/manifest.json", "$skill/$skill.zip")
    }
    return $files
}

function Assert-ArchiveMatchesFiles {
    # Every ZIP entry must be listed in the files list with its digest, and the reverse.
    param(
        [Parameter(Mandatory = $true)][string]$ArchivePath,
        [Parameter(Mandatory = $true)][object[]]$Files,
        [Parameter(Mandatory = $true)][string]$Label
    )

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [IO.Compression.ZipFile]::OpenRead($ArchivePath)
    try {
        $expected = @{}
        foreach ($file in $Files) {
            $expected[[string]$file.path] = [string]$file.sha256
        }
        Assert-StringArraysEqual -Actual @($zip.Entries | ForEach-Object { $_.FullName }) `
            -Expected @($expected.Keys) -Label "$Label ZIP inventory"
        foreach ($entry in $zip.Entries) {
            $entryStream = $entry.Open()
            try {
                $entryHash = Get-StreamSha256 -Stream $entryStream
            }
            finally {
                $entryStream.Dispose()
            }
            if ($expected[$entry.FullName] -ne $entryHash) {
                throw "$Label ZIP entry digest drifted: $($entry.FullName)"
            }
        }
    }
    finally {
        $zip.Dispose()
    }
}

function Read-JsonFile {
    param([Parameter(Mandatory = $true)][string]$Path)

    return Get-Content -Raw -LiteralPath $Path | ConvertFrom-Json
}

function Export-SourceSnapshot {
    # Writes the package README and every skill file as they are at the commit, byte for byte.
    param([Parameter(Mandatory = $true)][string]$Commit, [Parameter(Mandatory = $true)][string]$Destination)

    $paths = @($packageReadmeRepoPath)
    foreach ($skill in $skillNames) {
        $paths += @($skills[$skill].Files | ForEach-Object { "$skillsRepoRoot/$skill/$_" })
    }
    foreach ($repoPath in $paths) {
        $target = Join-Path $Destination $repoPath.Replace("/", [IO.Path]::DirectorySeparatorChar)
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
        [IO.File]::WriteAllBytes($target, (Get-GitBlobBytes "${Commit}:$repoPath"))
    }
}

function Assert-GeneratedArtifacts {
    param([Parameter(Mandatory = $true)][string]$Commit, [Parameter(Mandatory = $true)]$Contract)

    $expectedFiles = Get-ExpectedArtifactFiles
    foreach ($relative in $expectedFiles) {
        if (-not (Test-Path -LiteralPath (Join-Path $artifactRoot $relative) -PathType Leaf)) {
            throw "Generated agent skill artifact is missing: $artifactRepoRoot/$relative"
        }
    }
    $trackedArtifacts = @(@(Invoke-Git -GitArguments @("ls-files", "--cached", "--others", "--exclude-standard", "--", $artifactRepoRoot)) |
            ForEach-Object { $_.Trim().Substring($artifactRepoRoot.Length + 1) })
    Assert-StringArraysEqual -Actual $trackedArtifacts -Expected $expectedFiles `
        -Label "Tracked generated agent skill artifacts"

    $checkRoot = Join-Path $repoRoot "artifacts\agent-skill-check"
    $temporaryRoot = Join-Path $checkRoot ([Guid]::NewGuid().ToString("N"))
    $fullCheckRoot = [IO.Path]::GetFullPath($checkRoot).TrimEnd([IO.Path]::DirectorySeparatorChar)
    $fullTemporaryRoot = [IO.Path]::GetFullPath($temporaryRoot)
    if (-not $fullTemporaryRoot.StartsWith("$fullCheckRoot$([IO.Path]::DirectorySeparatorChar)",
            [StringComparison]::OrdinalIgnoreCase)) {
        throw "Agent skill comparison directory escaped its bounded root."
    }
    $snapshotRoot = Join-Path $temporaryRoot "source"
    $generatedRoot = Join-Path $temporaryRoot "generated"
    try {
        Export-SourceSnapshot -Commit $Commit -Destination $snapshotRoot
        $script:skillSourceRoot = $snapshotRoot
        try {
            Write-GeneratedArtifacts -OutputRoot $generatedRoot -Commit $Commit -Contract $Contract
        }
        finally {
            $script:skillSourceRoot = $repoRoot
        }
        foreach ($relative in $expectedFiles) {
            $expected = Get-LowerSha256 -Path (Join-Path $generatedRoot $relative)
            $actual = Get-LowerSha256 -Path (Join-Path $artifactRoot $relative)
            if ($actual -ne $expected) {
                throw "Generated agent skill artifact drifted: $relative"
            }
        }
    }
    finally {
        if (Test-Path -LiteralPath $temporaryRoot) {
            Remove-Item -LiteralPath $temporaryRoot -Recurse -Force
        }
    }

    foreach ($skill in $skillNames) {
        $manifest = Read-JsonFile -Path (Join-Path $artifactRoot "$skill/manifest.json")
        if ($manifest.skillName -ne $skill -or $manifest.skillContractVersion -ne $skillContractVersion -or
            $manifest.skillVersion -ne $skillVersion -or $manifest.productVersion -ne $productVersion -or
            $manifest.sourceCommit -ne $Commit) {
            throw "$skill manifest version tuple drifted."
        }
        $sourceSkillBlob = Get-GitBlobBytes "${Commit}:$skillsRepoRoot/$skill/SKILL.md"
        $sourceSkillSha = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($sourceSkillBlob)).ToLowerInvariant()
        if ($manifest.skillSha256 -ne $sourceSkillSha -or
            $manifest.skillArchiveSha256 -ne (Get-LowerSha256 -Path (Join-Path $artifactRoot "$skill/$skill.zip"))) {
            throw "$skill manifest digest drifted."
        }
        Assert-ArchiveMatchesFiles -ArchivePath (Join-Path $artifactRoot "$skill/$skill.zip") `
            -Files @($manifest.files) -Label $skill
    }
    $cliManifest = Read-JsonFile -Path (Join-Path $artifactRoot "vidchopper-cli/manifest.json")
    Assert-StringArraysEqual -Actual @($cliManifest.cliFlags) -Expected $Contract.AcceptedFlags `
        -Label "vidchopper-cli manifest CLI flags"
    $mcpManifest = Read-JsonFile -Path (Join-Path $artifactRoot "vidchopper-mcp/manifest.json")
    Assert-StringArraysEqual -Actual @($mcpManifest.tools) -Expected $Contract.Tools -Label "vidchopper-mcp manifest tools"

    $package = Read-JsonFile -Path (Join-Path $artifactRoot "manifest.json")
    if ($package.packageName -ne $packageName -or $package.skillContractVersion -ne $skillContractVersion -or
        $package.skillVersion -ne $skillVersion -or $package.productVersion -ne $productVersion -or
        $package.sourceCommit -ne $Commit -or
        $package.packageArchiveSha256 -ne (Get-LowerSha256 -Path (Join-Path $artifactRoot "$packageName.zip"))) {
        throw "Agent skill package manifest drifted."
    }
    Assert-StringArraysEqual -Actual @($package.skills | ForEach-Object { $_.name }) -Expected $skillNames `
        -Label "Agent skill package inventory"
    foreach ($entry in $package.skills) {
        if ($entry.manifestSha256 -ne (Get-LowerSha256 -Path (Join-Path $artifactRoot "$($entry.name)/manifest.json"))) {
            throw "Package manifest digest drifted for $($entry.name)."
        }
    }
    Assert-ArchiveMatchesFiles -ArchivePath (Join-Path $artifactRoot "$packageName.zip") `
        -Files @($package.files) -Label $packageName

    $index = Read-JsonFile -Path (Join-Path $artifactRoot "index.json")
    if ($index.'$schema' -ne $indexSchema) {
        throw "Agent skill discovery index schema drifted."
    }
    Assert-StringArraysEqual -Actual @($index.skills | ForEach-Object { $_.name }) -Expected $skillNames `
        -Label "Agent skill discovery index"
    foreach ($entry in $index.skills) {
        $manifest = Read-JsonFile -Path (Join-Path $artifactRoot "$($entry.name)/manifest.json")
        if ($entry.type -ne "archive" -or $entry.url -ne "/agents/$($entry.name)/v$skillVersion/$($entry.name).zip" -or
            $entry.digest -ne "sha256:$($manifest.skillArchiveSha256)") {
            throw "Agent skill discovery index drifted for $($entry.name)."
        }
    }
}

# ---------------------------------------------------------------------------------------------------------
# Site routes and immutable earlier versions.

function Get-ExpectedRoutes {
    $routes = [ordered]@{}
    foreach ($skill in $skillNames) {
        $routes["/agents/$skill/SKILL.md"] = @("$artifactRepoRoot/$skill/SKILL.md", "stable")
        $routes["/agents/$skill/manifest.json"] = @("$artifactRepoRoot/$skill/manifest.json", "stable")
        $routes["/agents/$skill/v$skillVersion/SKILL.md"] = @("$artifactRepoRoot/$skill/SKILL.md", "immutable")
        $routes["/agents/$skill/v$skillVersion/manifest.json"] = @("$artifactRepoRoot/$skill/manifest.json", "immutable")
        $routes["/agents/$skill/v$skillVersion/$skill.zip"] = @("$artifactRepoRoot/$skill/$skill.zip", "immutable")
    }
    $routes["/agents/$packageName/manifest.json"] = @("$artifactRepoRoot/manifest.json", "stable")
    $routes["/agents/$packageName/v$skillVersion/manifest.json"] = @("$artifactRepoRoot/manifest.json", "immutable")
    $routes["/agents/$packageName/v$skillVersion/$packageName.zip"] = @("$artifactRepoRoot/$packageName.zip", "immutable")
    $routes["/.well-known/agent-skills/index.json"] = @("$artifactRepoRoot/index.json", "stable")
    return $routes
}

function Assert-SiteRoutes {
    $routes = Read-JsonFile -Path (Get-RepoPath "docs/routes.json")
    foreach ($route in (Get-ExpectedRoutes).GetEnumerator()) {
        $asset = @($routes.assets | Where-Object { $_.route -eq $route.Key })
        if ($asset.Count -ne 1 -or $asset[0].source -ne $route.Value[0] -or $asset[0].cache -ne $route.Value[1]) {
            throw "Hosted route drifted: $($route.Key)"
        }
    }
    foreach ($asset in @($routes.assets | Where-Object { $_.route.StartsWith("/agents/") -or $_.route.StartsWith("/.well-known/") })) {
        $source = Get-RepoPath $asset.source
        if (-not (Test-Path -LiteralPath $source -PathType Leaf)) {
            throw "Hosted route source is missing: $($asset.route)"
        }
        if ($asset.cache -eq "immutable" -and $asset.sha256 -ne (Get-LowerSha256 -Path $source)) {
            throw "Immutable route digest drifted: $($asset.route)"
        }
    }
    if (@($routes.deferredAssets | Where-Object { $_.owner -eq "VID-52" }).Count -ne 0) {
        throw "VID-52 routes must no longer be deferred."
    }
}

function Assert-LegacyArtifacts {
    # Earlier skill versions are immutable. They are never regenerated; they must stay internally consistent,
    # stay on their immutable routes, and the 1.2.0 skill must never learn the safe-mode flags.
    $routes = Read-JsonFile -Path (Get-RepoPath "docs/routes.json")
    foreach ($version in $legacyVersions) {
        $root = Get-RepoPath "packaging/releases/agent-skills/v$version"
        $manifest = Read-JsonFile -Path (Join-Path $root "manifest.json")
        if ($manifest.cliVersion -ne $version) {
            throw "Legacy agent skill v$version manifest names version $($manifest.cliVersion)."
        }
        if ($manifest.skillSha256 -ne (Get-LowerSha256 -Path (Join-Path $root "SKILL.md")) -or
            $manifest.skillArchiveSha256 -ne (Get-LowerSha256 -Path (Join-Path $root "vidchopper-cli.zip"))) {
            throw "Legacy agent skill v$version digest drifted."
        }
        Assert-ArchiveMatchesFiles -ArchivePath (Join-Path $root "vidchopper-cli.zip") -Files @($manifest.files) `
            -Label "Legacy v$version"
        foreach ($flag in $flagsAddedInSafeMode) {
            if ($flag -in @($manifest.cliFlags)) {
                throw "Legacy agent skill v$version must not list $flag."
            }
        }
        foreach ($leaf in @("SKILL.md", "manifest.json", "vidchopper-cli.zip")) {
            $route = @($routes.assets | Where-Object { $_.route -eq "/agents/vidchopper-cli/v$version/$leaf" })
            if ($route.Count -ne 1 -or $route[0].cache -ne "immutable" -or
                $route[0].sha256 -ne (Get-LowerSha256 -Path (Join-Path $root $leaf))) {
                throw "Legacy agent skill route drifted: /agents/vidchopper-cli/v$version/$leaf"
            }
        }
    }
    $legacy = Read-JsonFile -Path (Get-RepoPath "packaging/releases/agent-skills/v1.2.0/manifest.json")
    if ($legacy.skillContractVersion -ne 1) {
        throw "The 1.2.0 skill contract version must stay 1."
    }
}

# ---------------------------------------------------------------------------------------------------------

if ($Mode -eq "Write" -or $Mode -eq "Declarations") {
    # The declarations hash the working tree, so they come first; the checks below then see them.
    Assert-DvnDeclarations -Write
}
$contract = Assert-CanonicalSkills
if ($Mode -eq "Check") {
    Assert-DvnDeclarations
}

if ($Mode -eq "Declarations") {
    Write-Output "Regenerated the dvn.json declarations from the canonical skill files."
    exit 0
}

if ($Mode -eq "Write") {
    if ([string]::IsNullOrWhiteSpace($SourceCommit)) {
        throw "-SourceCommit is required in Write mode."
    }
    $resolvedCommit = Resolve-SourceCommit -Commit $SourceCommit
    if (Test-Path -LiteralPath $artifactRoot) {
        Remove-Item -LiteralPath $artifactRoot -Recurse -Force
    }
    Write-GeneratedArtifacts -OutputRoot $artifactRoot -Commit $resolvedCommit -Contract $contract
    Write-Output "Generated deterministic agent skill artifacts for $resolvedCommit."
    exit 0
}

$packageManifestPath = Join-Path $artifactRoot "manifest.json"
if (-not (Test-Path -LiteralPath $packageManifestPath -PathType Leaf)) {
    throw "Agent skill package manifest is missing; run Write mode first."
}
$storedPackage = Read-JsonFile -Path $packageManifestPath
$resolvedCommit = Resolve-SourceCommit -Commit ([string]$storedPackage.sourceCommit) -CanonicalMayBeAhead
Assert-GeneratedArtifacts -Commit $resolvedCommit -Contract $contract
Assert-SiteRoutes
Assert-LegacyArtifacts
Write-Output "Agent skill contract and deterministic artifacts are valid."
