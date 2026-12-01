# Documentation consistency & anti-bloat budget gate.
# Checks: relative links/anchors (AGENTS, README*, CONTRIBUTING, docs/), source line refs,
# docs/legal vendor SHA-256 hashes, and hard non-legal doc file/line/subdir budgets.
# Usage: tools\check-docs.ps1  (0 clean, 1 violations)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$repoRoot = (Split-Path $PSScriptRoot).TrimEnd('\', '/')
$docsDir = Join-Path $repoRoot 'docs'
$violations = [System.Collections.Generic.List[string]]::new()

$maxNonLegalFiles = 6
$maxNonLegalFileLines = 90
$maxNonLegalTotalLines = 320

function Add-Violation([string]$Rule, [string]$Location, [string]$Message) {
    $script:violations.Add(("{0}  [{1}] {2}" -f $Location, $Rule, $Message))
}

function Get-RelativePath([string]$Path) {
    return $Path.Substring($repoRoot.Length + 1).Replace('\', '/')
}

function Remove-CodeFences([string]$Text) {
    return [regex]::Replace($Text, '(?ms)^\s*```.*?^\s*```[^\n]*$', '')
}

function Get-HeadingSlugs([string]$Path) {
    $slugs = [System.Collections.Generic.HashSet[string]]::new()
    $text = Remove-CodeFences ([System.IO.File]::ReadAllText($Path, [System.Text.Encoding]::UTF8))
    foreach ($m in [regex]::Matches($text, '(?m)^#{1,6}\s+(.+?)\s*#*\s*$')) {
        $heading = $m.Groups[1].Value.Trim().ToLowerInvariant()
        $slug = [regex]::Replace($heading, '[^\p{L}\p{N}_\- ]', '').Replace(' ', '-')
        [void]$slugs.Add($slug)
    }
    return , $slugs
}

# 1. Hard doc-budget gate: only docs/legal (and docs/legal/licenses) subdirs allowed.
$allowedSubdirs = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::OrdinalIgnoreCase)
[void]$allowedSubdirs.Add('docs/legal')
[void]$allowedSubdirs.Add('docs/legal/licenses')
foreach ($dir in @(Get-ChildItem -LiteralPath $docsDir -Recurse -Directory)) {
    $rel = Get-RelativePath $dir.FullName
    if (-not $allowedSubdirs.Contains($rel)) {
        Add-Violation 'budget-dir' $rel 'forbidden docs/ subdirectory (only docs/legal and docs/legal/licenses are allowed)'
    }
}

$docMarkdown = @(Get-ChildItem -LiteralPath $docsDir -Recurse -File -Filter *.md | ForEach-Object { $_.FullName })
$nonLegalDocs = @($docMarkdown | Where-Object {
    -not (Get-RelativePath $_).StartsWith('docs/legal/', [System.StringComparison]::OrdinalIgnoreCase)
})
if ($nonLegalDocs.Count -gt $maxNonLegalFiles) {
    Add-Violation 'budget-files' 'docs/' "non-legal doc count $($nonLegalDocs.Count) exceeds limit $maxNonLegalFiles"
}
$totalNonLegalLines = 0
foreach ($doc in $nonLegalDocs) {
    $lineCount = @([System.IO.File]::ReadAllLines($doc, [System.Text.Encoding]::UTF8)).Count
    $totalNonLegalLines += $lineCount
    if ($lineCount -gt $maxNonLegalFileLines) {
        Add-Violation 'budget-lines' (Get-RelativePath $doc) "$lineCount lines exceeds per-file limit $maxNonLegalFileLines"
    }
}
if ($totalNonLegalLines -gt $maxNonLegalTotalLines) {
    Add-Violation 'budget-total' 'docs/' "total non-legal doc lines $totalNonLegalLines exceeds limit $maxNonLegalTotalLines"
}

# 2. Relative Markdown links, anchors, and stale source line refs.
$rootMarkdown = @('AGENTS.md', 'README.md', 'README.zh-CN.md', 'CONTRIBUTING.md') |
    ForEach-Object { Join-Path $repoRoot $_ } |
    Where-Object { Test-Path -LiteralPath $_ -PathType Leaf }
$markdown = @($rootMarkdown) + @($docMarkdown)

$slugCache = @{}
$sourceExtensions = 'cpp|cc|c|h|hpp|mm|qml|js|ps1|py|cmake|bat|iss|txt|json'
foreach ($file in $markdown) {
    $rel = Get-RelativePath $file
    $text = Remove-CodeFences ([System.IO.File]::ReadAllText($file, [System.Text.Encoding]::UTF8))
    foreach ($m in [regex]::Matches($text, '\]\(([^)\s]+)\)')) {
        $target = $m.Groups[1].Value
        if ($target -match '^(https?:|mailto:)') { continue }
        $parts = $target.Split('#', 2)
        $pathPart = $parts[0]
        $anchor = if ($parts.Length -gt 1) { $parts[1] } else { '' }
        $resolved = if ($pathPart) {
            [System.IO.Path]::GetFullPath((Join-Path (Split-Path $file) ([uri]::UnescapeDataString($pathPart))))
        } else { $file }
        if (-not (Test-Path -LiteralPath $resolved)) {
            Add-Violation 'link' $rel "missing target: $target"
            continue
        }
        if ($anchor -and $resolved.EndsWith('.md')) {
            if (-not $slugCache.ContainsKey($resolved)) { $slugCache[$resolved] = Get-HeadingSlugs $resolved }
            if (-not $slugCache[$resolved].Contains([uri]::UnescapeDataString($anchor).ToLowerInvariant())) {
                Add-Violation 'anchor' $rel "no heading for #$anchor in $pathPart"
            }
        }
    }
    foreach ($m in [regex]::Matches($text, "[\w./-]+\.(?:$sourceExtensions):\d+(?:-\d+)?\b")) {
        Add-Violation 'lines' $rel "source line number: $($m.Value) (cite the file and symbol instead)"
    }
}

# 3. Vendored binary SHA-256 verification.
$vendorBinaries = @(
    @{ Doc = 'docs/legal/libghostty-vt.md'; File = 'src/terminal/vendor/libghostty-vt/lib/libghostty-vt.a' }
    @{ Doc = 'docs/legal/conpty.md'; File = 'src/terminal/vendor/conpty/x64/conpty.dll' }
    @{ Doc = 'docs/legal/conpty.md'; File = 'src/terminal/vendor/conpty/x64/OpenConsole.exe' }
)
foreach ($binary in $vendorBinaries) {
    $binaryPath = Join-Path $repoRoot $binary.File
    if (-not (Test-Path -LiteralPath $binaryPath)) {
        Add-Violation 'vendor' $binary.Doc "missing binary: $($binary.File)"
        continue
    }
    $docPath = Join-Path $repoRoot $binary.Doc
    if (-not (Test-Path -LiteralPath $docPath)) {
        Add-Violation 'vendor' $binary.Doc 'missing legal provenance doc'
        continue
    }
    $recorded = [System.IO.File]::ReadAllText($docPath, [System.Text.Encoding]::UTF8)
    $hash = (Get-FileHash -LiteralPath $binaryPath -Algorithm SHA256).Hash
    if ($recorded.IndexOf($hash, [System.StringComparison]::OrdinalIgnoreCase) -lt 0) {
        Add-Violation 'vendor' $binary.Doc "does not record the SHA-256 of $($binary.File) ($hash)"
    }
}

if ($violations.Count -gt 0) {
    $violations | ForEach-Object { Write-Output $_ }
    Write-Output "`nDocs check FAILED: $($violations.Count) violation(s)."
    exit 1
}
Write-Output ("Docs check passed ({0} non-legal doc(s), {1} lines)." -f $nonLegalDocs.Count, $totalNonLegalLines)
exit 0
