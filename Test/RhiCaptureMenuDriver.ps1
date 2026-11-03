# Drives an existing isolated Editor only. ImGui button positions must come from a reviewed screenshot.
param(
    [Parameter(Mandatory)][string]$ProjectRoot,
    [Parameter(Mandatory)][string]$OutputDirectory,
    [ValidateSet('OpenCommon', 'Screenshot', 'Click', 'Wheel')][string]$Action = 'OpenCommon',
    [Nullable[int]]$ClientX,
    [Nullable[int]]$ClientY,
    [string]$ReferenceScreenshot,
    [long]$WindowHandle = 0,
    [int]$WheelDelta = -720
)
$ErrorActionPreference = 'Stop'
$output_path = [IO.Path]::GetFullPath($OutputDirectory)
if (-not $output_path.StartsWith('F:\AiluEngine\TestArtifacts\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Use the F: test artifact root.' }
if (Test-Path -LiteralPath $output_path) { throw 'Use a fresh menu driver output directory.' }
if ($Action -in @('Click', 'Wheel') -and ($null -eq $ClientX -or $null -eq $ClientY -or
    [string]::IsNullOrEmpty($ReferenceScreenshot) -or -not (Test-Path -LiteralPath $ReferenceScreenshot))) {
    throw 'Click requires explicit ClientX/ClientY and a previously inspected ReferenceScreenshot; this driver does not guess ImGui coordinates.'
}
$session = Get-Content -LiteralPath (Join-Path $ProjectRoot '.ailu\editor_session.json') -Raw | ConvertFrom-Json
$target_process = Get-Process -Id $session.pid -ErrorAction Stop
. (Join-Path $PSScriptRoot 'RhiEditorCaptureDriver.ps1')
New-Item -ItemType Directory -Path $output_path | Out-Null
$script:request_index = 0
$script:actions = @()
$script:rpc = @()
$window = if ($WindowHandle -ne 0) { [IntPtr]$WindowHandle } else { [RhiGpuCaptureDriver]::FindWindow([uint32]$session.pid) }
if ($window -eq [IntPtr]::Zero -or -not [RhiGpuCaptureDriver]::OwnsWindow($window, [uint32]$session.pid)) {
    throw 'Target window must belong to the selected Editor session.'
}
$prior_cursor = New-Object RhiGpuCaptureDriver+Point
$null = [RhiGpuCaptureDriver]::GetCursorPos([ref]$prior_cursor)
$prior_dpi = [RhiGpuCaptureDriver]::SetThreadDpiAwarenessContext([IntPtr](-4))
function Invoke-Editor([string]$Method) {
    $script:request_index++
    $request = @{request_id=$script:request_index; method=$Method; arguments=@{};
        context=@{caller='rhi-capture-native-menu-validation'; allow_write=$false; allow_destructive=$false; interactive=$false}}
    $json = [RhiGpuCaptureDriver]::Invoke($session.pipe_name, ($request | ConvertTo-Json -Depth 5 -Compress))
    $response = $json | ConvertFrom-Json
    $script:rpc += @{Request=$request; Response=$response}
    $script:rpc | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath (Join-Path $output_path 'rpc.json') -Encoding utf8
    if (-not $response.success) { throw ('Read-only automation failed: ' + $json) }
    return $response.data
}
function Save-Screenshot([string]$Label) {
    $rectangle = New-Object RhiGpuCaptureDriver+Rect
    if (-not [RhiGpuCaptureDriver]::GetWindowRect($window, [ref]$rectangle)) { throw 'Window rectangle query failed.' }
    if (-not [RhiGpuCaptureDriver]::OwnsWindow([RhiGpuCaptureDriver]::GetForegroundWindow(), [uint32]$session.pid)) {
        throw 'Editor lost foreground before screenshot; image would not prove the intended window.'
    }
    $bitmap = New-Object Drawing.Bitmap(($rectangle._right - $rectangle._left), ($rectangle._bottom - $rectangle._top))
    $graphics = [Drawing.Graphics]::FromImage($bitmap)
    try {
        $graphics.CopyFromScreen($rectangle._left, $rectangle._top, 0, 0, $bitmap.Size)
        if (-not [RhiGpuCaptureDriver]::OwnsWindow([RhiGpuCaptureDriver]::GetForegroundWindow(), [uint32]$session.pid)) {
            throw 'Editor lost foreground while screenshot was taken.'
        }
        $bitmap.Save((Join-Path $output_path ($Label + '.png')), [Drawing.Imaging.ImageFormat]::Png)
    } finally { $graphics.Dispose(); $bitmap.Dispose() }
}
function Find-Label($Chrome, [string]$Label) {
    $matches = @()
    foreach ($widget in $Chrome.widgets) {
        foreach ($element in $widget.elements) {
            if ($element.text -ceq $Label -and $element.enabled -and $element.rect[2] -gt 0 -and $element.rect[3] -gt 0) {
                $matches += @{Widget=$widget; Element=$element}
            }
        }
    }
    if ($matches.Count -ne 1) { throw "Expected exactly one visible native text '$Label', found $($matches.Count)." }
    return $matches[0]
}
function Move-ToLabel($Match, [string]$Label, [bool]$Click) {
    $host_window = [IntPtr]([long]$Match.Widget.native_handle)
    if (-not [RhiGpuCaptureDriver]::OwnsWindow($host_window, [uint32]$session.pid)) { throw 'Native chrome host belongs to another process.' }
    $rect = $Match.Element.rect
    $point = New-Object RhiGpuCaptureDriver+Point
    # The baseline's Window-row center overlaps a Dock resize strip. Use another actual point inside the same visible label.
    $point._x = [int][Math]::Round($rect[0] + $rect[2] * 0.75)
    $point._y = [int][Math]::Round($rect[1] + $rect[3] / 2)
    if (-not [RhiGpuCaptureDriver]::ClientToScreen($host_window, [ref]$point)) { throw 'Native chrome ClientToScreen failed.' }
    if (-not [RhiGpuCaptureDriver]::Activate($host_window) -and
        -not [RhiGpuCaptureDriver]::OwnsWindow([RhiGpuCaptureDriver]::GetForegroundWindow(), [uint32]$session.pid)) {
        throw 'Could not activate native chrome host.'
    }
    if (-not [RhiGpuCaptureDriver]::CanTargetPoint($host_window, [uint32]$session.pid, $point._x, $point._y)) {
        throw 'Native chrome target is outside its client bounds or belongs to another process at the input point.'
    }
    $sent = if ($Click) { [RhiGpuCaptureDriver]::ClickAt($host_window, [uint32]$session.pid, $point._x, $point._y) } else {
        [RhiGpuCaptureDriver]::MoveAt($host_window, [uint32]$session.pid, $point._x, $point._y)
    }
    if ($Click -and $sent -ne 2) { throw 'Native click did not deliver down and up.' }
    if (-not $Click -and $sent -ne 1) { throw 'Native mouse move was not delivered.' }
    $actual_cursor = New-Object RhiGpuCaptureDriver+Point
    if (-not [RhiGpuCaptureDriver]::GetCursorPos([ref]$actual_cursor)) { throw 'Cannot observe the native cursor position.' }
    $script:actions += @{Label=$Label; Source='editor.chrome actual arranged text rectangle'; NativeHandle=$host_window.ToInt64();
        Rect=$rect; ScreenX=$point._x; ScreenY=$point._y; ActualCursor=$actual_cursor; SentMove=1; Click=$Click;
        SentInputCount=$sent; Utc=[DateTime]::UtcNow.ToString('o')}
}
$error_message = $null
try {
    if (-not [RhiGpuCaptureDriver]::Activate($window) -and
        -not [RhiGpuCaptureDriver]::OwnsWindow([RhiGpuCaptureDriver]::GetForegroundWindow(), [uint32]$session.pid)) {
        throw 'Could not activate selected Editor.'
    }
    $methods = Invoke-Editor 'automation.list_methods'
    $methods | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath (Join-Path $output_path 'available-methods.json') -Encoding utf8
    $chrome = Invoke-Editor 'editor.chrome'
    $chrome | ConvertTo-Json -Depth 16 | Set-Content -LiteralPath (Join-Path $output_path 'chrome-before.json') -Encoding utf8
    Save-Screenshot 'before'
    if ($Action -eq 'OpenCommon') {
        Move-ToLabel (Find-Label $chrome 'Menu') 'Menu' $true
        Start-Sleep -Milliseconds 250
        $chrome = Invoke-Editor 'editor.chrome'
        $chrome | ConvertTo-Json -Depth 16 | Set-Content -LiteralPath (Join-Path $output_path 'chrome-menu.json') -Encoding utf8
        Save-Screenshot 'menu'
        Move-ToLabel (Find-Label $chrome 'Window') 'Window' $true
        Start-Sleep -Milliseconds 300
        $chrome = Invoke-Editor 'editor.chrome'
        $chrome | ConvertTo-Json -Depth 16 | Set-Content -LiteralPath (Join-Path $output_path 'chrome-window-submenu.json') -Encoding utf8
        Save-Screenshot 'window-submenu'
        Move-ToLabel (Find-Label $chrome 'Common Debug') 'Common Debug' $true
        Start-Sleep -Milliseconds 400
    } elseif ($Action -in @('Click', 'Wheel')) {
        $point = New-Object RhiGpuCaptureDriver+Point
        $point._x = $ClientX; $point._y = $ClientY
        if (-not [RhiGpuCaptureDriver]::ClientToScreen($window, [ref]$point)) { throw 'ClientToScreen failed.' }
        $sent = if ($Action -eq 'Click') { [RhiGpuCaptureDriver]::ClickAt($window, [uint32]$session.pid, $point._x, $point._y) }
                else { [RhiGpuCaptureDriver]::WheelAt($window, [uint32]$session.pid, $point._x, $point._y, $WheelDelta) }
        if ($sent -ne $(if ($Action -eq 'Click') { 2 } else { 1 })) { throw 'Explicit native input was not delivered.' }
        $script:actions += @{Source='Explicit coordinates from reviewed screenshot'; ReferenceScreenshot=$ReferenceScreenshot;
            ClientX=$ClientX; ClientY=$ClientY; ScreenX=$point._x; ScreenY=$point._y; SentInputCount=$sent; NativeHandle=$window.ToInt64()}
        Start-Sleep -Milliseconds 400
    }
    $chrome = Invoke-Editor 'editor.chrome'
    $chrome | ConvertTo-Json -Depth 16 | Set-Content -LiteralPath (Join-Path $output_path 'chrome-after.json') -Encoding utf8
    Save-Screenshot 'after'
} catch {
    $error_message = $_.Exception.Message
    try { Save-Screenshot 'failure' } catch { }
} finally {
    $null = [RhiGpuCaptureDriver]::SetCursorPos($prior_cursor._x, $prior_cursor._y)
    if ($prior_dpi -ne [IntPtr]::Zero) { $null = [RhiGpuCaptureDriver]::SetThreadDpiAwarenessContext($prior_dpi) }
    @{Action=$Action; PID=$session.pid; Window=$window.ToInt64(); NativeInputActions=$script:actions; Error=$error_message;
        InputSequenceDelivered=($null -eq $error_message); ImGuiGeometryAvailable=$false; CaptureVerified=$false;
        CommonVisibility='Review actual screenshot; editor.chrome describes native widgets only.'} |
        ConvertTo-Json -Depth 12 | Set-Content -LiteralPath (Join-Path $output_path 'run-summary.json') -Encoding utf8
}
if ($null -ne $error_message) { throw $error_message }
Write-Output ('NATIVE_INPUT_DELIVERED=TRUE SCREENSHOT=' + (Join-Path $output_path 'after.png'))
