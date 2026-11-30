# Repository layout lint: root whitelist, symlinks, machine paths, CMake defines, PS1 UTF-8 BOM.
# Usage: tools\check-layout.ps1  (0 clean, 1 violations)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$repoRoot = Split-Path $PSScriptRoot
$violations = [System.Collections.Generic.List[string]]::new()

function Add-Violation([string]$Rule, [string]$Location, [string]$Message) {
    $script:violations.Add(("{0}  [{1}] {2}" -f $Location, $Rule, $Message))
}

function Invoke-Git([string[]]$Arguments) {
    $output = & git -C $repoRoot @Arguments
    if ($LASTEXITCODE -ne 0) { throw "git $($Arguments -join ' ') failed" }
    return @($output | Where-Object { $_ })
}

$allowedEntries = @(
    'AGENTS.md', 'README.md', 'README.zh-CN.md',
    'CONTRIBUTING.md', 'SECURITY.md', 'CODE_OF_CONDUCT.md', 'CHANGELOG.md', 'LICENSE',
    'CMakeLists.txt', 'dev.bat', 'start.bat', 'package.bat', 'tui_test.bat',
    '.env.example', '.gitignore', '.gitattributes', '.editorconfig', '.clang-format',
    '.githooks/', '.github/', 'src/', 'qml/', 'shaders/', 'assets/', 'translations/',
    'installer/', 'tests/', 'tools/', 'docs/', 'target/', '.dev/', '.env'
)
$allowed = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::OrdinalIgnoreCase)
foreach ($entry in $allowedEntries) { [void]$allowed.Add($entry) }

$visible = @(Invoke-Git @('ls-files')) + @(Invoke-Git @('ls-files', '--others', '--exclude-standard', '--directory'))
$roots = $visible | ForEach-Object {
    $first, $rest = $_.Split('/', 2)
    if ($rest -or $_.EndsWith('/')) { "$first/" } else { $first }
} | Sort-Object -Unique
foreach ($entry in $roots) {
    if (-not $allowed.Contains($entry)) {
        Add-Violation 'root' $entry 'not in the allowed root layout (tools/check-layout.ps1): move it under .dev/ or target/ (see docs/dev.md)'
    }
}

foreach ($entry in (Invoke-Git @('ls-files', '-s'))) {
    if ($entry -match '^120000 \S+ \S+\t(.+)$') { Add-Violation 'link' $Matches[1] 'tracked symbolic link' }
}

$ignoredDirs = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::OrdinalIgnoreCase)
foreach ($entry in (Invoke-Git @('ls-files', '--others', '--ignored', '--exclude-standard', '--directory'))) {
    if ($entry.EndsWith('/')) {
        [void]$ignoredDirs.Add([System.IO.Path]::GetFullPath((Join-Path $repoRoot $entry.TrimEnd('/'))))
    }
}
$gitDir = Join-Path $repoRoot '.git'
$pending = [System.Collections.Generic.Stack[System.IO.DirectoryInfo]]::new()
$pending.Push([System.IO.DirectoryInfo]::new($repoRoot))
while ($pending.Count -gt 0) {
    foreach ($child in $pending.Pop().EnumerateFileSystemInfos()) {
        $relative = $child.FullName.Substring($repoRoot.Length + 1).Replace('\', '/')
        if ($child.Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
            Add-Violation 'link' $relative 'junction or symbolic link: point SPANTUI_BUILD_ROOT / SPANTUI_ARTIFACT_ROOT in .env instead'
            continue
        }
        if (-not ($child -is [System.IO.DirectoryInfo])) { continue }
        if ($child.FullName -eq $gitDir -or $ignoredDirs.Contains($child.FullName)) { continue }
        $pending.Push($child)
    }
}

$needles = @($repoRoot, $env:USERPROFILE) | Where-Object { $_ } | ForEach-Object {
    $_.TrimEnd('\')
    $_.TrimEnd('\').Replace('\', '/')
    $_.TrimEnd('\').Replace('\', '\\')
} | Sort-Object -Unique
$grepArgs = @('grep', '--untracked', '-I', '-n', '-i', '-F')
foreach ($needle in $needles) { $grepArgs += @('-e', $needle) }
$hits = @(& git -C $repoRoot @grepArgs)
if ($LASTEXITCODE -gt 1) { throw 'git grep failed' }
$byFile = [ordered]@{}
foreach ($hit in $hits) {
    if ($hit -match '^([^:]+):(\d+):') {
        if ($byFile.Contains($Matches[1])) { $byFile[$Matches[1]].Count++ }
        else { $byFile[$Matches[1]] = @{ Line = $Matches[2]; Count = 1 } }
    }
}
foreach ($file in $byFile.Keys) {
    $first = $byFile[$file]
    Add-Violation 'machine' ("{0}:{1}" -f $file, $first.Line) ("absolute path of this checkout or user profile ({0} line(s)): use a repository-relative path, .env or an environment placeholder" -f $first.Count)
}

# sccache hashes defines without checkout paths, so compiled paths would cross checkouts.
$cmakeFiles = @(Invoke-Git @('ls-files', '--cached', '--others', '--exclude-standard', '--', 'CMakeLists.txt', '*/CMakeLists.txt', '*.cmake')) | Sort-Object -Unique
$pathExpression = '\$\{(CMAKE|PROJECT)_(CURRENT_)?(SOURCE|BINARY)_DIR\}|\$<TARGET_[A-Z_]*FILE[A-Z_]*:'
foreach ($file in $cmakeFiles) {
    $path = Join-Path $repoRoot $file
    if (-not (Test-Path -LiteralPath $path)) { continue }
    $text = [System.IO.File]::ReadAllText($path)
    foreach ($call in [regex]::Matches($text, '(?is)\b(?:target_|add_)compile_definitions\s*\(([^)]*)\)')) {
        if ($call.Groups[1].Value -match $pathExpression) {
            $line = $text.Substring(0, $call.Index).Split("`n").Count
            Add-Violation 'define' ("{0}:{1}" -f $file, $line) 'compile definition carries a checkout or build-tree path: objects are shared between checkouts (docs/dev.md); embed as a resource or locate beside the executable'
        }
    }
}

# Windows PowerShell 5.1 reads BOM-less scripts using the system code page.
$scripts = @(Invoke-Git @('ls-files', '--cached', '--others', '--exclude-standard', '--', '*.ps1')) | Sort-Object -Unique
foreach ($script in $scripts) {
    $path = Join-Path $repoRoot $script
    if (-not (Test-Path -LiteralPath $path)) { continue }
    $bytes = [System.IO.File]::ReadAllBytes($path)
    $hasBom = $bytes.Length -ge 3 -and $bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF
    if (-not $hasBom -and @($bytes | Where-Object { $_ -gt 0x7F }).Count -gt 0) {
        Add-Violation 'bom' $script 'non-ASCII text without a UTF-8 BOM: save it as UTF-8 with BOM'
    }
}

if ($violations.Count -gt 0) {
    $violations | ForEach-Object { Write-Output $_ }
    Write-Output ("check-layout: {0} violation(s)" -f $violations.Count)
    exit 1
}
Write-Output 'check-layout: OK'
exit 0
