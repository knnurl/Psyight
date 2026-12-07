# Soak test for the STM32 node: run it before flashing a release, with the show running.
#
# Logs the node's console (the ST-LINK's virtual COM port) and a ping a second for -Minutes, then
# judges the run from the console's "health:" lines (main.c, every 5 s):
#   - a failure counter (lwip_failed, tx_errors, send_failed, alloc_failed, igmp_failed,
#     console_dropped) that moved after the first minute fails it;
#   - a peak (heap_peak, pbufs_peak, rx_peak) or libc_heap that rose in the second half fails it:
#     under a steady load a peak settles, and one that keeps rising is a leak. stack_untouched
#     falling in the second half fails it too;
#   - a restart (the start-up banner), a "previous reset" fault line, or more than 1 % of pings
#     lost fails it.
# Exit code 0 when it passes, 1 when it fails. The logs stay in -OutDir for a closer look.
#
# Example: powershell -ExecutionPolicy Bypass -File firmware\node-f767\tools\soak.ps1 -Ip 192.168.0.83
param(
    [string]$Port = 'COM29',
    [Parameter(Mandatory = $true)][string]$Ip,
    [int]$Minutes = 30,
    [string]$OutDir = (Join-Path $env:TEMP ('psyight_soak_' + (Get-Date -Format 'yyyyMMdd_HHmmss')))
)

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$console = Join-Path $OutDir 'console.log'
$pings = Join-Path $OutDir 'ping.log'
Write-Host "Soak: $Minutes min, node $Ip, console $Port, logs in $OutDir"

$serial = New-Object System.IO.Ports.SerialPort $Port, 115200, 'None', 8, 'One'
$serial.ReadTimeout = 200
$serial.NewLine = "`n"
$serial.Open()
$ping = New-Object System.Net.NetworkInformation.Ping
$start = Get-Date
$end = $start.AddMinutes($Minutes)
$nextPing = $start
$sent = 0
$lost = 0
$health = New-Object System.Collections.Generic.List[object]
$restarts = 0
$faults = 0
try {
    while ((Get-Date) -lt $end) {
        try {
            $line = $serial.ReadLine().TrimEnd("`r")
            $now = Get-Date
            Add-Content -Path $console -Value ('{0:HH:mm:ss.fff} {1}' -f $now, $line)
            if ($line -match '^health: (.*)$') {
                $values = @{}
                foreach ($pair in $Matches[1] -split ' ') {
                    $kv = $pair -split '='
                    if ($kv.Count -eq 2) { $values[$kv[0]] = [long]$kv[1] }
                }
                $health.Add([pscustomobject]@{ At = ($now - $start).TotalSeconds; Values = $values })
            } elseif ($line -match '^Psyight node') {
                $restarts++
            } elseif ($line -match '^previous reset: fault') {
                $faults++
            }
        } catch [System.TimeoutException] {}
        if ((Get-Date) -ge $nextPing) {
            $nextPing = (Get-Date).AddSeconds(1)
            $sent++
            $reply = try { $ping.Send($Ip, 500) } catch { $null }
            $ok = $null -ne $reply -and $reply.Status -eq 'Success'
            if (-not $ok) { $lost++ }
            Add-Content -Path $pings -Value ('{0:HH:mm:ss} {1}' -f (Get-Date), $(if ($ok) { "ok $($reply.RoundtripTime)" } else { 'LOST' }))
        }
    }
} finally {
    $serial.Close()
}

$problems = New-Object System.Collections.Generic.List[string]
if ($health.Count -lt 4) {
    $problems.Add("only $($health.Count) health lines: is the console on $Port, and the firmware current?")
} else {
    $warm = @($health | Where-Object { $_.At -ge 60 })
    if ($warm.Count -lt 2) { $warm = @($health) }
    $first = $warm[0].Values
    $last = $warm[-1].Values
    $half = @($warm | Where-Object { $_.At -ge ($warm[0].At + $warm[-1].At) / 2 })[0].Values
    foreach ($k in 'lwip_failed', 'tx_errors', 'send_failed', 'alloc_failed', 'igmp_failed', 'console_dropped') {
        if ($last[$k] -gt $first[$k]) { $problems.Add("$k rose from $($first[$k]) to $($last[$k])") }
    }
    foreach ($k in 'heap_peak', 'pbufs_peak', 'rx_peak', 'libc_heap') {
        if ($last[$k] -gt $half[$k]) { $problems.Add("$k still rising in the second half: $($half[$k]) to $($last[$k])") }
    }
    if ($last['stack_untouched'] -lt $half['stack_untouched']) {
        $problems.Add("stack_untouched still falling in the second half: $($half['stack_untouched']) to $($last['stack_untouched'])")
    }
    Write-Host ''
    Write-Host 'Health at the end:'
    $last.GetEnumerator() | Sort-Object Name | ForEach-Object { Write-Host ('  {0,-16} {1}' -f $_.Name, $_.Value) }
}
if ($restarts -gt 0) { $problems.Add("the node restarted $restarts time(s)") }
if ($faults -gt 0) { $problems.Add("$faults fault record(s) printed: see console.log") }
$lossPercent = if ($sent -gt 0) { 100.0 * $lost / $sent } else { 100.0 }
Write-Host ('Pings: {0} sent, {1} lost ({2:N2} %)' -f $sent, $lost, $lossPercent)
if ($lossPercent -gt 1.0) { $problems.Add(('{0:N2} % of pings lost' -f $lossPercent)) }

Write-Host ''
if ($problems.Count -eq 0) {
    Write-Host 'PASS'
    exit 0
}
Write-Host 'FAIL'
$problems | ForEach-Object { Write-Host "  $_" }
exit 1
