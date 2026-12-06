# Zybo serial check: send 'S' to each FTDI COM port at 115200 and record the JSON reply.
$log = Join-Path $PSScriptRoot 'serial_test.log'
Set-Content -Path $log -Value "Zybo serial test $(Get-Date -Format s)" -Encoding UTF8
function Say($text) { Write-Host $text; Add-Content -Path $log -Value $text -Encoding UTF8 }

$ports = @()
try {
    $ports = Get-CimInstance Win32_PnPEntity -Filter "Name LIKE '%(COM%'" |
        Where-Object { $_.PNPDeviceID -like 'FTDIBUS*' -and $_.PNPDeviceID -match 'B\\0000$' } |
        ForEach-Object { if ($_.Name -match '\((COM\d+)\)') { $Matches[1] } }
} catch {}
if (-not $ports) { $ports = @('COM10', 'COM11') }
Get-CimInstance Win32_PnPEntity -Filter "Name LIKE '%(COM%'" | ForEach-Object { Say "$($_.Name) = $($_.PNPDeviceID)" }
Say "UART (channel B) ports: $($ports -join ', ')"

foreach ($name in $ports) {
    Say "=== $name ==="
    try {
        $sp = New-Object System.IO.Ports.SerialPort $name, 115200, 'None', 8, 'One'
        $sp.ReadTimeout = 500
        $sp.NewLine = "`n"
        $sp.Open()
        Start-Sleep -Milliseconds 300
        $sp.DiscardInBuffer()
        $sp.Write('S')
        $start = Get-Date
        $got = 0
        while (((Get-Date) - $start).TotalSeconds -lt 30) {
            try {
                $line = $sp.ReadLine().TrimEnd()
                $got++
                Say $line
                if ($line -match '"state":"(complete|insufficient)"') { break }
            } catch [System.TimeoutException] {
                if ($got -eq 0 -and ((Get-Date) - $start).TotalSeconds -gt 5) { break }
            }
        }
        if ($got -eq 0) { Say '(no response in 5 s)' }
        $sp.Close()
    } catch {
        Say "Error: $($_.Exception.Message)"
    }
}
Say 'DONE'
