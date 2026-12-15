# Waits for the Waveshare in download mode (Menu > Update from a PC, or hold BOOT while plugging it in),
# then installs the last build.
# Saved footswitch layout and settings are kept.
# To only ever write to one board, put its MAC (as esptool prints it) in board-mac.txt beside this script.
param([int]$WaitMinutes = 60, [string]$Idf = 'C:\esp\v6.0.2')
$macFile = Join-Path $PSScriptRoot 'board-mac.txt'
$board = if (Test-Path $macFile) { (Get-Content $macFile -TotalCount 1).Trim() } else { '*' }

$end = (Get-Date).AddMinutes($WaitMinutes)
$port = $null
function Test-Board { [bool](Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue | Where-Object { $_.InstanceId -like "USB\VID_303A*\$board" }) }

# Every normal start shows the board for about 5 s as well. Only download mode stays.
function Test-Staying {
    $until = (Get-Date).AddSeconds(9)
    while ((Get-Date) -lt $until) {
        if (-not (Test-Board)) { return $false }
        Start-Sleep -Milliseconds 400
    }
    return $true
}

while (-not $port) {
    if ((Get-Date) -gt $end) { "Board not seen in $WaitMinutes minutes"; exit 1 }
    if ((Test-Board) -and (Test-Staying)) {
        $com = Get-PnpDevice -PresentOnly -Class Ports | Where-Object { $_.InstanceId -like 'USB\VID_303A*' } | Select-Object -First 1
        if ($com.FriendlyName -match '\((COM\d+)\)') { $port = $Matches[1] }
    }
    if (-not $port) { Start-Sleep 1 }
}
"Board on $port"
Remove-Item Env:MSYSTEM -ErrorAction SilentlyContinue    # ESP-IDF refuses to load when started from Git Bash
Set-Location "$PSScriptRoot\build"
& cmd /c "$Idf\export.bat >nul 2>&1 && python -m esptool --chip esp32s3 -p $port --after hard-reset write-flash @flash_args > ..\flash_log.txt 2>&1"
$code = $LASTEXITCODE
Get-Content ..\flash_log.txt | Where-Object { $_ -match 'MAC|^Wrote|verified|rror|reset' }
"exit $code"
exit $code
