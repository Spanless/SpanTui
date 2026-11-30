# QML design-token lint (exemptions: // style-ok: <reason>).
# Usage: tools\check-style.ps1  (0 clean, 1 violations)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path $PSScriptRoot
$qmlDir = Join-Path $repoRoot "qml"

$exemptFiles = @("BoundaryGallery.qml", "Theme.qml")

$rules = @(
    @{
        Name    = "retired-token"
        Pattern = 'Theme\.(gapTight|gapSmall|gapItem|gapWide|gapSection|padItem|padPane|paneInset|treeRowInset|controlCompactH|controlH|inputH|rowSm|rowMd|rowLg|sessionRowH|spaceMicro|spaceXs|spaceXl|sizeXs|iconHero|dialogXs|treePad|treeGap|treeChevron|treeIcon)\b'
        Message = "retired token - use Theme space*/size*/icon*/dialog* ladders"
        Always  = $true
    },
    @{
        Name    = "compact-bool"
        Pattern = '\bcompact:\s*(true|false)\b'
        Message = "ChromeButton density is size: `"sm`"|`"md`" - no compact: bool"
    },
    @{
        Name    = "bare-spacing"
        Pattern = '(?<![\w.])(?:anchors\.|Layout\.)?spacing:\s*([1-9]\d*)\b'
        Message = "bare numeric spacing - use Theme.spaceSm..spaceLg"
    },
    @{
        Name    = "bare-radius"
        Pattern = '(?<![\w.])(?:anchors\.|Layout\.)?radius:\s*([2-9]\d*)\b'
        Message = "bare numeric radius - use Theme.radiusXs..radiusXl"
    },
    @{
        Name    = "bare-shadow"
        Pattern = '\bshadow(?:BlurPx|OffsetYPx|Strength)\s*:(?>\s*)(?!0\s*$)[^/]*\d'
        Message = "hand-mixed shadow - use CrispSurface.elevation or a Theme elevation/focus token"
        Except  = @("CrispSurface.qml")
    },
    @{
        Name    = "bare-icon-size"
        Pattern = '(?<![\w.])size:\s*(\d+)'
        Message = "bare numeric size - Icon uses Theme.iconSm..iconLg, UiText uses `"sm`"|`"md`"|`"lg`""
    },
    @{
        Name    = "bare-font-size"
        Pattern = 'font\.pixelSize:\s*(\d+)'
        Message = "bare numeric font size - use Theme.uiSm/uiMd/uiLg or Appearance font functions"
    },
    @{
        Name    = "bare-geometry"
        Pattern = '(?<![\w.])(?:anchors\.|Layout\.)?(?:implicitWidth|implicitHeight|preferredWidth|preferredHeight|minimumWidth|minimumHeight|maximumWidth|maximumHeight|width|height|leftMargin|rightMargin|topMargin|bottomMargin|margins|padding|leftPadding|rightPadding|topPadding|bottomPadding)\s*:\s*([2-9]\d*)'
        Message = "bare numeric geometry - use a Theme ladder token, or mark // style-ok: <reason>"
    },
    @{
        Name    = "bare-opacity"
        Pattern = '\bopacity\s*:[^\n]*\b0?\.\d+'
        Message = "bare opacity literal - use Theme.fadeSm/fadeMd/fadeLg or opacityDisabled"
    },
    @{
        Name    = "bare-duration"
        Pattern = '\bduration\s*:\s*\d+'
        Message = "bare animation duration - use Theme.durFast/durMid/durSlow or a named ms property"
    },
    @{
        Name    = "bare-z"
        Pattern = '(?<![\w.])z\s*:\s*-?\d+'
        Message = "bare numeric z - use the Theme.z* tiers or a named layer property"
    },
    @{
        Name    = "tooltip-timing"
        Pattern = '\b(delay|timeout)\s*:\s*\d+'
        Message = "bare tooltip timing - use Theme.tipDelay/tipDelayQuick/tipTimeout"
    },
    @{
        Name    = "raw-text"
        Pattern = '\bText\s*\{'
        Message = "bare Text{} - use UiText, MonoText, TerminalText, or RenderText"
        Except  = @("RenderText.qml")
    },
    @{
        Name          = "raw-control"
        Pattern       = '^\s*(ToolTip|Popup)\s*\{'
        CaseSensitive = $true
        Scope         = '^qml/(components/business/|[^/]+\.qml$)'
        Message       = "raw ToolTip/Popup - use Tip / AppPopup / AnchorPopup / AppDialog from common/"
    },
    @{
        Name          = "raw-text-input"
        Pattern       = '^\s*(TextField|TextInput|TextArea)\s*\{'
        CaseSensitive = $true
        Scope         = '^qml/(components/business/|[^/]+\.qml$)'
        Message       = "raw TextField/TextInput/TextArea - use UiField (or another common/ input)"
    },
    @{
        Name          = "shared-preferences"
        Pattern       = '\b(TerminalSettings|WorkspaceSettings)\b'
        CaseSensitive = $true
        Scope         = '^qml/components/(common|base)/'
        Message       = "common/base components must read preferences only through the Appearance singleton"
    },
    @{
        # Revision argument is the binding's sole dependency on typography changes.
        Name    = "font-revision"
        Pattern = 'Appearance\.(uiFont|uiAuxFont|formHintFont|editorFont)\((?![^)]*fontRevision)'
        Message = "sized Appearance font call without Appearance.fontRevision - binding would never refresh"
    },
    @{
        Name    = "raw-color"
        Pattern = '"#[0-9a-fA-F]{3,8}"'
        Message = "hex literal outside the palette - use a Theme role or mark // style-ok: <reason>"
        Except  = @("ColorPickerPopup.qml", "ColorSchemeEditor.qml")
    }
)

$violations = 0
Get-ChildItem $qmlDir -Recurse -Filter *.qml | ForEach-Object {
    $file = $_
    $rel = $file.FullName.Substring($repoRoot.Length + 1)
    $relPosix = $rel -replace '\\', '/'
    $fileExempt = $exemptFiles -contains $file.Name
    $lineNo = 0
    foreach ($line in (Get-Content $file.FullName)) {
        $lineNo++
        $hasMarker = $line -match '//\s*style-ok'
        foreach ($rule in $rules) {
            if ($fileExempt -and -not $rule.Always) { continue }
            if ($rule.ContainsKey("Except") -and $rule.Except -contains $file.Name) { continue }
            if ($hasMarker) { continue }
            if ($rule.ContainsKey("Scope") -and $relPosix -notmatch $rule.Scope) { continue }
            $hit = if ($rule.ContainsKey("CaseSensitive") -and $rule.CaseSensitive) {
                $line -cmatch $rule.Pattern
            } else {
                $line -match $rule.Pattern
            }
            if ($hit) {
                $violations++
                Write-Output ("{0}:{1}  [{2}] {3}`n    {4}" -f $rel, $lineNo, $rule.Name, $rule.Message, $line.Trim())
            }
        }
    }
}

if ($violations -gt 0) {
    Write-Output "`nStyle check FAILED: $violations violation(s)."
    exit 1
}
Write-Output "Style check passed."
exit 0
