# Anti-regression hygiene gate: comment bloat, dead doc refs, and CTest/CMake test bloat.
# Usage: tools\check-hygiene.ps1  (0 clean, 1 violations)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$repoRoot = (Split-Path $PSScriptRoot).TrimEnd('\', '/')
$violations = [System.Collections.Generic.List[string]]::new()

$maxCommentBlockLines = 5
$maxOverallCommentRatio = 0.025
$maxHeaderCommentRatio = 0.05
$maxCtestTargets = 16
$qtestMainAllowlist = @()

function Add-Violation([string]$Rule, [string]$Location, [string]$Message) {
    $script:violations.Add(("{0}  [{1}] {2}" -f $Location, $Rule, $Message))
}

function Get-RelativePath([string]$Path) {
    return $Path.Substring($repoRoot.Length + 1).Replace('\', '/')
}

function Get-TrailingLineComment([string]$Line) {
    if ($Line.IndexOf('R"') -ge 0) { return '' }
    $inDouble = $false
    $inSingle = $false
    $escaped = $false
    for ($k = 0; $k -lt $Line.Length - 1; ++$k) {
        $ch = $Line[$k]
        if ($escaped) { $escaped = $false; continue }
        if (($inDouble -or $inSingle) -and $ch -eq '\') { $escaped = $true; continue }
        if (-not $inSingle -and $ch -eq '"') { $inDouble = -not $inDouble; continue }
        if (-not $inDouble -and $ch -eq "'") { $inSingle = -not $inSingle; continue }
        if (-not $inDouble -and -not $inSingle -and $ch -eq '/' -and $Line[$k + 1] -eq '/') {
            return $Line.Substring($k)
        }
    }
    return ''
}

function Test-CommentText([string]$Rel, [int]$LineNo, [string]$Text) {
    if ($Text -match '(?:^|//|/\*)\s*(?:-{4,}|={4,})') {
        Add-Violation 'comment-banner' "${Rel}:${LineNo}" 'section banner divider (---- / ====) is forbidden'
    }
    if ($Text -cmatch '\b(TODO|FIXME|HACK|XXX)\b') {
        Add-Violation 'comment-marker' "${Rel}:${LineNo}" "forbidden $($Matches[1]) comment marker"
    }
}

# 1. First-party comment-bloat gate (src/ excl. vendor + qml/).
$firstPartyExts = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::OrdinalIgnoreCase)
foreach ($ext in @('.h', '.hpp', '.cpp', '.cc', '.c', '.mm', '.qml', '.js')) { [void]$firstPartyExts.Add($ext) }
$headerExts = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::OrdinalIgnoreCase)
foreach ($ext in @('.h', '.hpp')) { [void]$headerExts.Add($ext) }

$totalCommentLines = 0
$totalCodeLines = 0
$headerCommentLines = 0
$headerCodeLines = 0

foreach ($dirName in @('src', 'qml')) {
    $dirPath = Join-Path $repoRoot $dirName
    if (-not (Test-Path -LiteralPath $dirPath -PathType Container)) { continue }
    foreach ($file in @(Get-ChildItem -LiteralPath $dirPath -Recurse -File)) {
        if (-not $firstPartyExts.Contains($file.Extension)) { continue }
        $rel = Get-RelativePath $file.FullName
        if ($rel.StartsWith('src/terminal/vendor/', [System.StringComparison]::OrdinalIgnoreCase)) { continue }
        $isHeader = ($dirName -eq 'src') -and $headerExts.Contains($file.Extension)
        $lines = [System.IO.File]::ReadAllLines($file.FullName, [System.Text.Encoding]::UTF8)
        $inBlock = $false
        $runLen = 0
        $runStart = 0
        for ($i = 0; $i -lt $lines.Length; ++$i) {
            $lineNo = $i + 1
            $line = $lines[$i]
            $trimmed = $line.Trim()
            $isComment = $false
            $commentText = ''

            if ($inBlock) {
                $isComment = $true
                $commentText = $line
                if ($trimmed.IndexOf('*/') -ge 0) { $inBlock = $false }
            } elseif ($trimmed.Length -eq 0) {
                if ($runLen -gt $maxCommentBlockLines) {
                    Add-Violation 'comment-block' "${rel}:${runStart}" "$runLen-line contiguous comment block exceeds max $maxCommentBlockLines"
                }
                $runLen = 0
                continue
            } elseif ($trimmed.StartsWith('//')) {
                $isComment = $true
                $commentText = $trimmed
            } elseif ($trimmed.StartsWith('/*')) {
                $isComment = $true
                $commentText = $trimmed
                if ($trimmed.Length -lt 4 -or $trimmed.IndexOf('*/', 2) -lt 0) { $inBlock = $true }
            } else {
                if ($runLen -gt $maxCommentBlockLines) {
                    Add-Violation 'comment-block' "${rel}:${runStart}" "$runLen-line contiguous comment block exceeds max $maxCommentBlockLines"
                }
                $runLen = 0
                $totalCodeLines++
                if ($isHeader) { $headerCodeLines++ }
                if ($line.IndexOf('//') -ge 0 -and ($line -cmatch '\b(TODO|FIXME|HACK|XXX)\b' -or $line -match '(?:-{4,}|={4,})')) {
                    $trailing = Get-TrailingLineComment $line
                    if ($trailing) { Test-CommentText $rel $lineNo $trailing }
                }
                continue
            }

            if ($isComment) {
                $totalCommentLines++
                if ($isHeader) { $headerCommentLines++ }
                if ($runLen -eq 0) { $runStart = $lineNo }
                $runLen++
                Test-CommentText $rel $lineNo $commentText
            }
        }
        if ($runLen -gt $maxCommentBlockLines) {
            Add-Violation 'comment-block' "${rel}:${runStart}" "$runLen-line contiguous comment block exceeds max $maxCommentBlockLines"
        }
    }
}

$overallRatio = if ($totalCodeLines -gt 0) { $totalCommentLines / [double]$totalCodeLines } else { 0.0 }
$headerRatio = if ($headerCodeLines -gt 0) { $headerCommentLines / [double]$headerCodeLines } else { 0.0 }
if ($overallRatio -gt $maxOverallCommentRatio) {
    Add-Violation 'comment-ratio' 'src/+qml/' ("first-party comment ratio {0:P2} ({1}/{2}) exceeds {3:P1}" -f $overallRatio, $totalCommentLines, $totalCodeLines, $maxOverallCommentRatio)
}
if ($headerRatio -gt $maxHeaderCommentRatio) {
    Add-Violation 'header-comment-ratio' 'src/**/*.h' ("header comment ratio {0:P2} ({1}/{2}) exceeds {3:P1}" -f $headerRatio, $headerCommentLines, $headerCodeLines, $maxHeaderCommentRatio)
}

# 2. Dead docs/*.md references across code, tests, tools, hooks, GitHub workflows, and CMakeLists.txt.
$refExts = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::OrdinalIgnoreCase)
foreach ($ext in @('.h', '.hpp', '.cpp', '.cc', '.c', '.mm', '.qml', '.js', '.ps1', '.py', '.cmake', '.txt', '.yml', '.yaml', '.md', '.json', '.iss')) { [void]$refExts.Add($ext) }

$refFiles = [System.Collections.Generic.List[string]]::new()
foreach ($dirName in @('src', 'qml', 'tests', 'tools', '.githooks', '.github')) {
    $dirPath = Join-Path $repoRoot $dirName
    if (-not (Test-Path -LiteralPath $dirPath -PathType Container)) { continue }
    $allowNoExt = $dirName -in @('.githooks', '.github')
    foreach ($file in @(Get-ChildItem -LiteralPath $dirPath -Recurse -File -Force)) {
        if (-not $refExts.Contains($file.Extension) -and -not ($allowNoExt -and $file.Extension -eq '')) { continue }
        $rel = Get-RelativePath $file.FullName
        if ($rel.StartsWith('src/terminal/vendor/', [System.StringComparison]::OrdinalIgnoreCase)) { continue }
        if ($file.FullName -eq $PSCommandPath) { continue }
        $refFiles.Add($file.FullName)
    }
}
$rootCmake = Join-Path $repoRoot 'CMakeLists.txt'
if (Test-Path -LiteralPath $rootCmake -PathType Leaf) { $refFiles.Add($rootCmake) }

foreach ($filePath in $refFiles) {
    $text = [System.IO.File]::ReadAllText($filePath, [System.Text.Encoding]::UTF8)
    if ($text.IndexOf('docs/') -lt 0) { continue }
    $rel = Get-RelativePath $filePath
    foreach ($m in [regex]::Matches($text, '\bdocs/[\w./-]+\.md')) {
        if (-not (Test-Path -LiteralPath (Join-Path $repoRoot $m.Value) -PathType Leaf)) {
            $lineNo = $text.Substring(0, $m.Index).Split("`n").Count
            Add-Violation 'dead-doc-ref' "${rel}:${lineNo}" "missing doc: $($m.Value)"
        }
    }
}

# 3. Test-hygiene anti-cannon gate (CMakeLists.txt + tests/).
$cmakeText = [System.IO.File]::ReadAllText($rootCmake, [System.Text.Encoding]::UTF8)
$cmakeClean = [regex]::Replace($cmakeText, '(?m)#[^\r\n]*', '')

$fontCalls = @([regex]::Matches($cmakeClean, '(?m)^\s*spantui_add_font_resources\s*\(([^)]+)\)'))
if ($fontCalls.Count -gt 1) {
    Add-Violation 'font-qrc' 'CMakeLists.txt' "spantui_add_font_resources() called $($fontCalls.Count) times (max 1: SpanTui only)"
}
foreach ($m in $fontCalls) {
    $target = $m.Groups[1].Value.Trim()
    if ($target -cne 'SpanTui') {
        Add-Violation 'font-qrc' 'CMakeLists.txt' "spantui_add_font_resources($target) forbidden outside SpanTui"
    }
}

foreach ($m in [regex]::Matches($cmakeClean, '(?im)^\s*(?:qt_add_executable|add_executable|spantui_add_\w+)\s*\(\s*([A-Za-z0-9_-]*_benchmark)\b')) {
    Add-Violation 'benchmark-target' 'CMakeLists.txt' "forbidden benchmark target: $($m.Groups[1].Value)"
}

$appLinkTargets = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::Ordinal)
foreach ($m in [regex]::Matches($cmakeClean, '(?s)\bspantui_add_library_test\s*\(\s*([A-Za-z_][A-Za-z0-9_-]*)\b([^)]*)\)')) {
    if ($m.Groups[2].Value -cmatch '\bSpanApplication\b') { [void]$appLinkTargets.Add($m.Groups[1].Value) }
}
foreach ($m in [regex]::Matches($cmakeClean, '(?s)\btarget_link_libraries\s*\(\s*([A-Za-z_][A-Za-z0-9_-]*)\b([^)]*)\)')) {
    if ($m.Groups[1].Value -cne 'SpanTui' -and $m.Groups[2].Value -cmatch '\bSpanApplication\b') {
        [void]$appLinkTargets.Add($m.Groups[1].Value)
    }
}
if ($appLinkTargets.Count -gt 1) {
    Add-Violation 'span-application-link' 'CMakeLists.txt' ("SpanApplication linked by {0} test targets (max 1): {1}" -f $appLinkTargets.Count, (($appLinkTargets | Sort-Object) -join ', '))
}

$ctestTargets = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::Ordinal)
foreach ($m in [regex]::Matches($cmakeClean, '(?m)^\s*spantui_add_(?:library|terminal)_test\s*\(\s*([A-Za-z_][A-Za-z0-9_-]*)\b')) {
    [void]$ctestTargets.Add($m.Groups[1].Value)
}
foreach ($m in [regex]::Matches($cmakeClean, '(?m)^\s*add_test\s*\(\s*NAME\s+([A-Za-z_][A-Za-z0-9_-]*)\b')) {
    if ($m.Groups[1].Value -cne 'workspace_startup_smoke') { [void]$ctestTargets.Add($m.Groups[1].Value) }
}
if ($ctestTargets.Count -gt $maxCtestTargets) {
    Add-Violation 'test-target-budget' 'CMakeLists.txt' ("{0} QtTest CTest targets defined (max {1})" -f $ctestTargets.Count, $maxCtestTargets)
}

$testSourceExts = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::OrdinalIgnoreCase)
foreach ($ext in @('.h', '.hpp', '.cpp', '.cc', '.c', '.mm')) { [void]$testSourceExts.Add($ext) }
$testsDir = Join-Path $repoRoot 'tests'
if (Test-Path -LiteralPath $testsDir -PathType Container) {
    foreach ($file in @(Get-ChildItem -LiteralPath $testsDir -Recurse -File)) {
        if (-not $testSourceExts.Contains($file.Extension)) { continue }
        $rel = Get-RelativePath $file.FullName
        $lines = [System.IO.File]::ReadAllLines($file.FullName, [System.Text.Encoding]::UTF8)
        for ($i = 0; $i -lt $lines.Length; ++$i) {
            $trimmed = $lines[$i].Trim()
            if ($trimmed.StartsWith('//')) { continue }
            $lineNo = $i + 1
            if ($lines[$i] -match '\bQTest::qSleep\s*\(') {
                Add-Violation 'test-qsleep' "${rel}:${lineNo}" 'QTest::qSleep() is forbidden in tests'
            }
            if ($lines[$i] -match '\bQTEST_MAIN\s*\(' -and ($qtestMainAllowlist -notcontains $rel)) {
                Add-Violation 'test-qtest-main' "${rel}:${lineNo}" 'QTEST_MAIN() is forbidden (use QTEST_GUILESS_MAIN, QTEST_APPLESS_MAIN, or runSuites)'
            }
        }
    }
}

if ($violations.Count -gt 0) {
    $violations | ForEach-Object { Write-Output $_ }
    Write-Output "`nHygiene check FAILED: $($violations.Count) violation(s)."
    exit 1
}
Write-Output ("Hygiene check passed (comments: {0:P2} overall, {1:P2} headers; CTest targets: {2}/{3})." -f $overallRatio, $headerRatio, $ctestTargets.Count, $maxCtestTargets)
exit 0
