# `dev check` / `dev ci`: local mirror of .github/workflows/ci.yml.
[CmdletBinding()]
param(
    [switch]$StaticOnly,
    [switch]$Core,
    [string]$Base = '',
    [int]$Jobs = 0
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$tools = Split-Path -Parent $PSScriptRoot
$root = Split-Path -Parent $tools

# Changes here can affect any target -> fall back to full test suite.
$fullSuitePatterns = @(
    'src/core/*', 'src/platform/*', 'CMakeLists.txt', '*/CMakeLists.txt',
    'tools/*', '.github/*', 'tests/support/*'
)

# Inline path -> consolidated CTest target routing.
$testRoutes = @(
    @{ Patterns = @('src/documents/*', 'tests/documents/*', 'tests/markdown/*'); Tests = @('^documents_unit_tests$') }
    @{ Patterns = @('src/workspace/*', 'tests/workspace/*'); Tests = @('^workspace_unit_tests$') }
    @{ Patterns = @('src/application/*', 'src/main.cpp', 'qml/*', 'translations/*', 'assets/*'); Tests = @('^application_tests$', '^workspace_startup_smoke$') }
    @{ Patterns = @('src/update/*', 'src/monitoring/*', 'tests/application/*', 'tests/update/*'); Tests = @('^application_tests$') }
    @{ Patterns = @('src/git/*', 'tests/git/*'); Tests = @('^git_unit_test$', '^git_smoke_test$') }
    @{ Patterns = @('src/remote/*', 'tests/remote/*'); Tests = @('^remote_unit_test$', '^remote_security_win_test$') }
    @{ Patterns = @('src/terminal/*', 'tests/terminal/*', 'shaders/*'); Tests = @('^terminal_unit_test$', '^terminal_session_test$', '^win_conpty_process_test$', '^mac_pty_process_test$') }
    @{ Patterns = @('tests/core/*'); Tests = @('^core_unit_tests$') }
    @{ Patterns = @('tests/platform/*'); Tests = @('^process_containment_test$', '^credential_protection_test$') }
)

function Get-AffectedTestRegex([string[]]$Files) {
    $patterns = [System.Collections.Generic.SortedSet[string]]::new()
    foreach ($file in $Files) {
        if ([string]::IsNullOrWhiteSpace($file)) { continue }
        $norm = $file.Replace('\', '/')
        if (@($fullSuitePatterns | Where-Object { $norm -like $_ }).Count -gt 0) { return $null }
        $matched = $false
        foreach ($route in $testRoutes) {
            if (@($route.Patterns | Where-Object { $norm -like $_ }).Count -gt 0) {
                $matched = $true
                foreach ($test in $route.Tests) { [void]$patterns.Add($test) }
            }
        }
        if (-not $matched -and ($norm -like 'src/*' -or $norm -like 'tests/*')) { return $null }
    }
    return ($patterns -join '|')
}

foreach ($check in @('check-docs.ps1', 'check-layout.ps1', 'check-hygiene.ps1', 'check-style.ps1', 'check-translations.ps1', 'check-icons.ps1')) {
    Write-Host ">> $check"
    & powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File (Join-Path $tools $check)
    if ($LASTEXITCODE -ne 0) {
        Write-Host "CI_FAIL: $check"
        exit 1
    }
}
if ($StaticOnly) {
    Write-Host 'CHECK_OK'
    exit 0
}

$testArgs = @{ Jobs = $Jobs }
$testLabel = 'full suite'
if ($Core) {
    if (-not $Base) {
        $Base = [string](& git -C $root merge-base origin/dev HEAD)
        if ($LASTEXITCODE -ne 0 -or -not $Base) {
            Write-Host 'CI_FAIL: no merge base with origin/dev; pass --base <revision>'
            exit 1
        }
    }
    $files = @(& git -C $root diff --name-only $Base)
    if ($LASTEXITCODE -ne 0) {
        Write-Host "CI_FAIL: cannot diff against $Base"
        exit 1
    }
    $files += @(& git -C $root ls-files --others --exclude-standard)
    $affected = Get-AffectedTestRegex $files
    Write-Host ("Changed since {0}: {1} file(s)" -f $Base, $files.Count)
    if ($null -eq $affected) {
        $testLabel = 'full suite: the changes reach foundation libraries, build scripts, tools or test support'
    } else {
        $testArgs.Label = 'core'
        if ($affected) { $testArgs.Regex = $affected }
        $testLabel = if ($affected) { "core + affected: $affected" } else { 'core' }
    }
}

Write-Host '>> build'
& (Join-Path $PSScriptRoot 'start-worker.ps1') -SkipLaunch -Jobs $Jobs
if ($LASTEXITCODE -ne 0) {
    Write-Host 'CI_FAIL: build'
    exit 1
}
Write-Host ">> test ($testLabel)"
& (Join-Path $PSScriptRoot 'test-worker.ps1') @testArgs
if ($LASTEXITCODE -ne 0) {
    Write-Host 'CI_FAIL: test'
    exit 1
}
Write-Host 'CI_OK'
exit 0
