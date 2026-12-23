# Run from Windows with: powershell -NoProfile -File gui/tests/windowsDriverStatus.ps1
. "$PSScriptRoot/../src-tauri/src/windows_driver_status.ps1"
function Dev ($service, $problem) {
    [pscustomobject]@{ Service = $service; ConfigManagerErrorCode = $problem }
}
function Check ($name,$expected,$actual) {
    if ($actual -cne $expected) { throw "$name expected '$expected', got '$actual'" }
}
Check absent 'absent' (Get-PilotBindingState @())
Check unavailable 'unknown' (Get-PilotBindingState $null)
Check winusb 'ok' (Get-PilotBindingState @(Dev 'WinUSB' 0))
Check libusbk 'ok' (Get-PilotBindingState @(Dev 'libusbK' 0))
Check unsigned 'deviceError' (Get-PilotBindingState @(Dev 'WinUSB' 52))
Check staleStatus 'unknown' (Get-PilotBindingState @(Dev 'WinUSB' $null))
Check noService 'missing' (Get-PilotBindingState @(Dev '' 0))
Check noDriver 'missing' (Get-PilotBindingState @(Dev '' 28))
Check wrongDriver 'conflict' (Get-PilotBindingState @(Dev 'libusb0' 0))
Check mixed 'mixed' (Get-PilotBindingState @((Dev 'WinUSB' 0),(Dev 'libusb0' 0)))
'10 binding fixtures passed'
