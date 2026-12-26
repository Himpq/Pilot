# Read-only. Query only present, matching Sony USB devices; a registered INF or
# a disconnected registry instance is not evidence of a live binding.
function Get-PilotBindingState($Devices) {
    if ($null -eq $Devices) { return 'unknown' }
    if ($Devices.Count -eq 0) { return 'absent' }
    $states = @(
        foreach ($d in $Devices) {
            if ($null -eq $d.ConfigManagerErrorCode) { 'unknown' }
            elseif ($d.ConfigManagerErrorCode -eq 28) { 'missing' }
            elseif ($d.ConfigManagerErrorCode -ne 0) { 'deviceError' }
            elseif (-not $d.Service) { 'missing' }
            elseif ($d.Service -in 'WinUSB','libusbK') { 'ok' }
            else { 'conflict' }
        }
    ) | Sort-Object -Unique
    if (@($states).Count -ne 1) { return 'mixed' }
    return [string]$states
}
function Get-PilotDriverSnapshot {
    $svc = $msc = $package = $null
    try {
        $filter = "Present = TRUE AND (PNPDeviceID LIKE 'USB\\VID[_]054C&PID[_]0336\\%' OR PNPDeviceID LIKE 'USB\\VID[_]054C&PID[_]0E76\\%')"
        $usb = @(Get-CimInstance Win32_PnPEntity -Filter $filter -Property PNPDeviceID,Service,ConfigManagerErrorCode -ErrorAction Stop)
        $svc = @($usb | Where-Object { $_.PNPDeviceID -like 'USB\VID_054C&PID_0336\*' })
        $msc = @($usb | Where-Object { $_.PNPDeviceID -like 'USB\VID_054C&PID_0E76\*' })
    } catch {}
    # Match the Manager helper's original INF filename, not a localized heading,
    # and not unrelated third-party or Windows inbox WinUSB packages.
    try {
        $listing = & "$env:SystemRoot\System32\pnputil.exe" /enum-drivers 2>$null
        if ($LASTEXITCODE -eq 0) {
            $package = [bool]($listing -match '(?i):\s*sony_service_winusb\.inf\s*$')
        }
    } catch {}
    $mscPresent = $null
    if ($null -ne $msc) { $mscPresent = [bool]($msc.Count -gt 0) }
    [pscustomobject]@{
        status = Get-PilotBindingState $svc
        service = (@($svc | ForEach-Object { $_.Service } | Where-Object { $_ } | Sort-Object -Unique) -join ', ')
        packageInstalled = $package
        mscPresent = $mscPresent
        mscService = (@($msc | ForEach-Object { $_.Service } | Where-Object { $_ } | Sort-Object -Unique) -join ', ')
    }
}
