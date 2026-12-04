# `dev package`: Release build, portable tree, signed shell identity MSIX, Inno Setup installer.
[CmdletBinding()]
param(
    [switch]$Clean,
    [switch]$PortableOnly,
    [switch]$ForceConfigure,
    [int]$Jobs = 0
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

. (Join-Path $PSScriptRoot '..\toolchain.ps1')

$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$build = Join-Path (Resolve-SpanTuiBuildDirectory -Root $root) 'release'
$version = Get-SpanTuiVersion (Join-Path $root 'CMakeLists.txt')
$output = Resolve-SpanTuiReleaseDirectory -Root $root -Version $version
$staging = "$output.staging"
$portable = Join-Path $staging 'SpanTui-portable'
$installerScript = Join-Path $root 'installer\SpanTui.iss'
$shellSource = Join-Path $root 'installer\shell-extension'
$preImage = Join-Path $build 'SpanTui-pre.exe'
$watch = [System.Diagnostics.Stopwatch]::StartNew()

$toolchain = Resolve-SpanTuiToolchain -RequireWindeployQt
Use-SpanTuiToolchainPath $toolchain

function Find-PackagingTool([string]$Name, [string[]]$Candidates) {
    $found = Get-FirstExistingPath $Candidates
    $command = Get-Command $Name -ErrorAction SilentlyContinue
    if (-not $found -and $command) { $found = $command.Source }
    if (-not $found) { Fail "$Name was not found; see docs/dev.md, or use dev package --quick (portable only)." }
    return $found
}

# Tools of the full package are resolved before the long build.
if (-not $PortableOnly) {
    $iscc = Find-PackagingTool 'ISCC.exe' @($env:SPANTUI_ISCC,
        (Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 6\ISCC.exe'), (Join-Path $env:ProgramFiles 'Inno Setup 6\ISCC.exe'))
    $sdkBins = @(Get-ChildItem -LiteralPath (Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\bin') -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '^\d+(\.\d+){3}$' } | Sort-Object { [version]$_.Name } -Descending |
        ForEach-Object { Join-Path $_.FullName 'x64' })
    $makeAppx = Find-PackagingTool 'makeappx.exe' @($sdkBins | ForEach-Object { Join-Path $_ 'makeappx.exe' })
    $signTool = Find-PackagingTool 'signtool.exe' @($sdkBins | ForEach-Object { Join-Path $_ 'signtool.exe' })
    # tools\create-shell-signing-certificate.ps1 creates it with this friendly name.
    $thumbprint = "$env:SPANTUI_MSIX_CERT_THUMBPRINT".Replace(' ', '').ToUpperInvariant()
    $certificates = @(Get-ChildItem Cert:\CurrentUser\My -CodeSigningCert | Where-Object {
        $_.Subject -eq 'CN=Span' -and $_.HasPrivateKey -and $_.NotAfter -gt [DateTime]::Now.AddDays(30) -and
        $(if ($thumbprint) { $_.Thumbprint -eq $thumbprint } else { $_.FriendlyName -eq 'SpanTui Shell Identity Signing' })
    })
    if ($certificates.Count -ne 1) {
        Fail 'Exactly one usable CN=Span code-signing certificate is required for the shell identity package. Run tools\create-shell-signing-certificate.ps1 once, or set SPANTUI_MSIX_CERT_THUMBPRINT.'
    }
    $certificate = $certificates[0]
}

if ($Clean -and (Test-Path -LiteralPath $build)) {
    Write-Host "Removing release build directory: $build"
    Remove-Item -LiteralPath $build -Recurse -Force
}
Stop-SpanTuiTestInstances -ExecutablePath $preImage
Initialize-SpanTuiBuildTree -Toolchain $toolchain -SourceDir $root -BuildDir $build -BuildType 'Release' `
    -ExtraArgs @('-DSPANTUI_OUTPUT_NAME=SpanTui-pre', '-DSPANTUI_INSTALLED_IMAGE=ON') -Force:$ForceConfigure
Invoke-SpanTuiTimedStep 'Release build' {
    Invoke-SpanTuiBuild -Toolchain $toolchain -BuildDir $build -Target 'spantui_brand_icon_refresh' -Jobs $Jobs
    Invoke-SpanTuiBuild -Toolchain $toolchain -BuildDir $build `
        -Target @('SpanTui', 'SpanTui-shell-extension') -Jobs $Jobs
}
Invoke-SpanTuiTimedStep 'Release image smoke' {
    # Isolated: the smoke must never open the live workspace database.
    $smokeArgs = Format-SpanTuiAppArgs (@('--headless', '--isolated-workspace') + (Get-SpanTuiDevDataArgs -Root $root))
    $result = Test-SpanTuiStaysAlive -ExecutablePath $preImage -Arguments $smokeArgs -Hidden
    if (-not $result.Alive) { Fail "Release image exited early with code $($result.ExitCode): $preImage" }
}

if (Test-Path -LiteralPath $staging) { Remove-Item -LiteralPath $staging -Recurse -Force }
try {
    Invoke-SpanTuiTimedStep 'Portable tree' {
        $licenses = Join-Path $portable 'licenses'
        New-Item -ItemType Directory -Path (Join-Path $licenses 'Qt'), (Join-Path $portable 'shell') -Force | Out-Null
        Copy-Item -LiteralPath $preImage -Destination (Join-Path $portable 'SpanTui.exe')
        Copy-Item -LiteralPath (Join-Path $build 'SpanTui-shell-extension.dll') -Destination $portable
        # MinGW Release links keep a COFF symbol table (about 40 MB on SpanTui.exe) that nothing reads at run time.
        & (Join-Path $toolchain.MingwBin 'strip.exe') --strip-all (Join-Path $portable 'SpanTui.exe') (Join-Path $portable 'SpanTui-shell-extension.dll')
        if ($LASTEXITCODE -ne 0) { Fail 'strip failed for the SpanTui binaries.' }
        # Bundled ConPTY: conpty.dll starts the OpenConsole.exe beside it (docs/legal/conpty.md).
        Copy-Item -Path (Join-Path $root 'src\terminal\vendor\conpty\x64\*') -Destination $portable
        Copy-Item -Path (Join-Path $shellSource '*.ps1') -Destination (Join-Path $portable 'shell')
        # Portable mode marker (ProductPaths); the installer excludes it.
        @('SpanTui keeps all of its data in the data folder next to SpanTui.exe',
          'while this file exists. Delete this file to use %LOCALAPPDATA%\SpanTui instead.') |
            Set-Content -LiteralPath (Join-Path $portable 'portable.txt') -Encoding ascii

        # Notices and license texts (docs/legal/third-party-notices.md).
        Copy-Item -LiteralPath (Join-Path $root 'docs\legal\third-party-notices.md') -Destination (Join-Path $portable 'THIRD_PARTY_NOTICES.md')
        Copy-Item -Path (Join-Path $root 'docs\legal\licenses\*'), (Join-Path $root 'assets\fonts\SpanFonts-LICENSE-*.txt') -Destination $licenses
        Copy-Item -LiteralPath (Join-Path $root 'LICENSE') -Destination (Join-Path $licenses 'SpanTui-LICENSE.txt')
        Copy-Item -LiteralPath (Join-Path $root 'src\terminal\vendor\libghostty-vt\LICENSE') -Destination (Join-Path $licenses 'libghostty-vt-LICENSE.txt')
        Copy-Item -LiteralPath (Join-Path $root 'src\terminal\vendor\conpty\LICENSE') -Destination (Join-Path $licenses 'ConPTY-LICENSE.txt')
        # SBOMs of the shipped Qt modules list Qt's bundled third-party code.
        foreach ($module in @('qtbase', 'qtdeclarative', 'qtsvg', 'qtimageformats')) {
            $sbom = @(Get-ChildItem -LiteralPath (Join-Path $toolchain.QtRoot 'sbom') -Filter "$module-*.spdx" -File |
                Where-Object { $_.Name -notlike '*.source.spdx' })
            if ($sbom.Count -ne 1) { Fail "Expected one Qt SBOM for $module; found $($sbom.Count)." }
            Copy-Item -LiteralPath $sbom[0].FullName -Destination (Join-Path $licenses 'Qt')
        }

        # Skip GPL-only Virtual Keyboard plugin (avoid --no-virtualkeyboard, which fails when absent).
        # Qt's own .qm files are never loaded (Translator installs only SpanTui_*.qm); Windows 10 ships
        # d3dcompiler_47.dll in System32; generic and styles plugins serve only explicit requests and Qt Widgets.
        $filters = @('--release', '--no-opengl-sw', '--no-translations', '--no-system-d3d-compiler',
            '--skip-plugin-types', 'qmltooling,platforminputcontexts,generic,styles',
            '--exclude-plugins', 'qsqlibase,qsqlmimer,qsqloci,qsqlodbc,qsqlpsql')
        & $toolchain.WindeployQt @filters --compiler-runtime --qmldir (Join-Path $root 'qml') (Join-Path $portable 'SpanTui.exe')
        if ($LASTEXITCODE -ne 0) { Fail 'windeployqt failed for SpanTui.' }
        $gplOnly = @(Get-ChildItem -LiteralPath $portable -Recurse -File -Filter '*VirtualKeyboard*')
        if ($gplOnly.Count -gt 0) { Fail ('GPL-only Qt Virtual Keyboard files reached the package: ' + ($gplOnly.FullName -join ', ')) }

        # main.cpp pins the Basic style, yet windeployqt copies every style QtQuick.Controls can select.
        $qml = Join-Path $portable 'qml'
        foreach ($style in @('designer', 'FluentWinUI3', 'Fusion', 'Imagine', 'Material', 'Universal', 'Windows', 'iOS', 'macOS')) {
            $path = Join-Path $qml "QtQuick\Controls\$style"
            if (Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path -Recurse -Force }
        }
        $nativeStyle = Join-Path $qml 'QtQuick\NativeStyle'
        if (Test-Path -LiteralPath $nativeStyle) { Remove-Item -LiteralPath $nativeStyle -Recurse -Force }
        $keptControls = @('Qt6QuickControls2.dll', 'Qt6QuickControls2Basic.dll', 'Qt6QuickControls2BasicStyleImpl.dll', 'Qt6QuickControls2Impl.dll')
        @(Get-ChildItem -LiteralPath $portable -File -Filter 'Qt6QuickControls2*.dll' | Where-Object { $keptControls -notcontains $_.Name }) +
            @(Get-ChildItem -LiteralPath $portable -File -Filter 'Qt6QuickNativeStyle.dll') | Remove-Item -Force
        # Type info and Design Studio metadata serve tooling only.
        @(Get-ChildItem -LiteralPath $qml -Recurse -File -Filter '*.qmltypes') | Remove-Item -Force
        @(Get-ChildItem -LiteralPath $qml -Recurse -Directory -Filter 'designer') | Remove-Item -Recurse -Force

        # Every Qt or compiler-runtime import left must resolve inside the package.
        $objdump = Join-Path $toolchain.MingwBin 'objdump.exe'
        $shipped = @{}
        foreach ($file in @(Get-ChildItem -LiteralPath $portable -File)) { $shipped[$file.Name.ToLowerInvariant()] = $true }
        $binaries = @(Get-ChildItem -LiteralPath $portable -Recurse -File | Where-Object { $_.Extension -in @('.dll', '.exe') })
        $unresolved = @(foreach ($binary in $binaries) {
            foreach ($match in @(& $objdump -p $binary.FullName | Select-String -Pattern 'DLL Name:\s*(\S+)')) {
                $name = $match.Matches[0].Groups[1].Value.ToLowerInvariant()
                if ($name -match '^(qt6|lib)' -and -not $shipped.ContainsKey($name)) { "$($binary.Name) -> $name" }
            }
        })
        if ($unresolved.Count -gt 0) { Fail ('Package imports do not resolve: ' + ($unresolved -join ', ')) }

        $stamp = Get-Content -LiteralPath (Join-Path $build 'spantui-build.json') -Raw | ConvertFrom-Json
        [ordered]@{
            version = $stamp.version
            builtAtUtc = $stamp.builtAtUtc
            exe = 'SpanTui.exe'
        } | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $portable 'spantui-build.json') -Encoding utf8
    }
    Invoke-SpanTuiTimedStep 'Portable image smoke' {
        # The pruned tree, not the build tree, has to load every module; --data-dir outranks portable.txt.
        $smokeArgs = Format-SpanTuiAppArgs (@('--headless', '--isolated-workspace') + (Get-SpanTuiDevDataArgs -Root $root))
        $result = Test-SpanTuiStaysAlive -ExecutablePath (Join-Path $portable 'SpanTui.exe') -Arguments $smokeArgs -Hidden
        if (-not $result.Alive) { Fail "Portable image exited early with code $($result.ExitCode)." }
    }

    $artifacts = @('SpanTui-portable/SpanTui.exe', 'SpanTui-portable/SpanTui-shell-extension.dll')
    if (-not $PortableOnly) {
        Invoke-SpanTuiTimedStep 'Shell identity package' {
            $layout = Join-Path $staging 'shell-identity'
            New-Item -ItemType Directory -Path (Join-Path $layout 'Assets') -Force | Out-Null
            (Get-Content -LiteralPath (Join-Path $shellSource 'AppxManifest.xml.in') -Raw).Replace('@VERSION@', "$version.0") |
                Set-Content -LiteralPath (Join-Path $layout 'AppxManifest.xml') -Encoding utf8
            foreach ($asset in @('StoreLogo.png', 'Square44x44Logo.png', 'Square150x150Logo.png')) {
                Copy-Item -LiteralPath (Join-Path $root "assets\brand\$asset") -Destination (Join-Path $layout 'Assets')
            }
            $msix = Join-Path $portable 'shell\SpanTui-shell-identity.msix'
            & $makeAppx pack /o /nv /d $layout /p $msix
            if ($LASTEXITCODE -ne 0) { Fail 'MakeAppx failed for the shell identity package.' }
            & $signTool sign /sha1 $certificate.Thumbprint /fd SHA256 $msix
            if ($LASTEXITCODE -ne 0) { Fail 'SignTool failed for the shell identity package.' }
            Export-Certificate -Cert $certificate -FilePath (Join-Path $portable 'shell\SpanTui-shell-identity.cer') -Force | Out-Null
            Remove-Item -LiteralPath $layout -Recurse -Force
        }
        Invoke-SpanTuiTimedStep 'Inno Setup installer' {
            $selfSigned = [int]($certificate.Subject -eq $certificate.Issuer)
            & $iscc '/Qp' "/DMyAppVersion=$version" "/DMyAppSourceDir=$portable" "/DMyOutputDir=$staging" `
                "/DMyShellCertificateSelfSigned=$selfSigned" $installerScript
            if ($LASTEXITCODE -ne 0) { Fail 'Inno Setup compilation failed.' }
        }
        $artifacts += @('SpanTui-portable/shell/SpanTui-shell-identity.msix',
            'SpanTui-portable/shell/SpanTui-shell-identity.cer', "SpanTui-$version-Setup.exe")
    }

    Invoke-SpanTuiTimedStep 'Portable archive' {
        # Use Windows bsdtar (GNU tar on PATH does not write zip via -a).
        $tar = Join-Path $env:SystemRoot 'System32\tar.exe'
        & $tar -a -c -f (Join-Path $staging "SpanTui-$version-portable.zip") -C $staging 'SpanTui-portable'
        if ($LASTEXITCODE -ne 0) { Fail "tar failed to create the portable archive with exit code $LASTEXITCODE." }
    }
    $artifacts += "SpanTui-$version-portable.zip"

    # A local update source compares builtAtUtc with the installed build stamp.
    $builtAtUtc = (Get-Content -LiteralPath (Join-Path $portable 'spantui-build.json') -Raw | ConvertFrom-Json).builtAtUtc
    [ordered]@{
        name = 'SpanTui'
        version = $version
        builtAtUtc = $builtAtUtc
        generatedAtUtc = [DateTime]::UtcNow.ToString('o')
        artifacts = @($artifacts | ForEach-Object {
            $path = Join-Path $staging $_
            [ordered]@{ file = $_; size = (Get-Item -LiteralPath $path).Length; sha256 = Get-Sha256 $path }
        })
    } | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $staging 'release-manifest.json') -Encoding utf8

    if (Test-Path -LiteralPath $output) { Remove-Item -LiteralPath $output -Recurse -Force }
    Move-Item -LiteralPath $staging -Destination $output
} finally {
    if (Test-Path -LiteralPath $staging) { Remove-Item -LiteralPath $staging -Recurse -Force -ErrorAction SilentlyContinue }
}

Write-Host ("Package complete in {0:n1}s: {1}" -f $watch.Elapsed.TotalSeconds, $output) -ForegroundColor Green
foreach ($artifact in $artifacts) {
    $item = Get-Item -LiteralPath (Join-Path $output $artifact)
    Write-Host ("  {0} ({1:N0} bytes)" -f $item.FullName, $item.Length)
}
