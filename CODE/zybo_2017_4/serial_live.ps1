# Zybo live serial viewer (PC UART COM11, 115200 8N1) for the 2017.4 port of CODE/zybo/main.c.
# Keys: S=exam start  E=end+summary  D=summary again  V/R/Q=debug normal/detail/off (board)
#       A=show all debug lines on/off (this window)  H=help  X=exit
# Every received line is also saved as-is to logs\serial_live_<date>.jsonl.
$here = $PSScriptRoot
$logDir = Join-Path $here 'logs'
if (-not (Test-Path $logDir)) { New-Item -ItemType Directory -Path $logDir | Out-Null }
$logFile = Join-Path $logDir ("serial_live_{0}.jsonl" -f (Get-Date -Format 'yyyyMMdd_HHmmss'))

function Show([string]$color, [string]$text) {
    Write-Host ("{0}  {1}" -f (Get-Date -Format 'HH:mm:ss'), $text) -ForegroundColor $color
}
function YN($b) { if ($b) { 'O' } else { 'X' } }
function Help {
    Write-Host ''
    Write-Host ' [S] 시험 시작   [E] 종료+요약   [D] 요약 다시   [V]/[R]/[Q] 보드 디버그 보통/상세/끄기' -ForegroundColor White
    Write-Host ' [A] 상세 줄 모두 보기 켜기/끄기   [H] 도움말   [X] 끝내기' -ForegroundColor White
    Write-Host " 원본 기록: $logFile" -ForegroundColor DarkGray
    Write-Host ''
}

$port = $null
try {
    $port = Get-CimInstance Win32_PnPEntity -Filter "Name LIKE '%(COM%'" |
        Where-Object { $_.PNPDeviceID -like 'FTDIBUS*' -and $_.PNPDeviceID -match 'B\\0000$' } |
        ForEach-Object { if ($_.Name -match '\((COM\d+)\)') { $Matches[1] } } | Select-Object -First 1
} catch {}
if (-not $port) { $port = 'COM11' }

$sp = New-Object System.IO.Ports.SerialPort $port, 115200, 'None', 8, 'One'
$sp.ReadTimeout = 50
$sp.NewLine = "`n"
try { $sp.Open() } catch {
    Write-Host "$port 을(를) 열 수 없어요: $($_.Exception.Message)" -ForegroundColor Red
    Write-Host '다른 프로그램(시리얼 모니터, 대시보드, 시리얼 테스트)이 이 포트를 쓰고 있으면 먼저 닫아 주세요.' -ForegroundColor Red
    exit 1
}
Write-Host "Zybo 실시간 보기 - $port 115200" -ForegroundColor Green
Help

$showAll = $false
$wifiInvalid = 0
$espErrors = @{}
$reasonText = @{ 1 = '응답 없음'; 2 = 'JSON 오류'; 4 = 'UART 오류'; 8 = 'ESP 미준비(핫스팟 못 찾음)'; 16 = 'PS 큐 가득' }
$stmText = @{ 1 = '송신 실패'; 2 = '응답 시간 초과'; 3 = '센서 결과 무효'; 4 = 'nRF 초기화 실패' }

try {
    while ($true) {
        while ([Console]::KeyAvailable) {
            $k = [Console]::ReadKey($true).KeyChar.ToString().ToUpper()
            if ('SEDVRQ'.Contains($k) -and $k.Length -eq 1) { $sp.Write($k); Show 'Green' "-> 보드에 '$k' 보냄" }
            elseif ($k -eq 'A') { $showAll = -not $showAll; Show 'Green' ("상세 줄 모두 보기: " + (YN $showAll)) }
            elseif ($k -eq 'H') { Help }
            elseif ($k -eq 'X') { throw 'exit' }
        }
        $line = $null
        try { $line = $sp.ReadLine().TrimEnd() } catch [System.TimeoutException] { continue }
        if (-not $line) { continue }
        Add-Content -Path $logFile -Value $line -Encoding UTF8
        $o = $null
        try { $o = $line | ConvertFrom-Json } catch { Show 'Gray' $line; continue }
        switch ($o.kind) {
            'ready'        { Show 'Green' "준비됨 ($($o.commands))" }
            'exam'         { if ($o.state -eq 'running') { Show 'Green' "시험 시작 #$($o.exam_id)" } else { Show 'Green' "시험 종료 #$($o.exam_id)" } }
            'debug_config' { Show 'Green' "보드 디버그 레벨 = $($o.level)" }
            'fatal'        { Show 'Red' "치명적 오류: $($o.message)" }
            'sensor' {
                $name = if ($o.sensor -eq 'coil') { '코일' } else { '금속' }
                $color = if ($o.hit) { 'Red' } elseif (-not $o.valid) { 'DarkGray' } else { 'White' }
                $text = "센서 {0}  유효 {1}  감지 {2}" -f $name, (YN $o.valid), (YN $o.hit)
                if ($o.sensor -eq 'coil') { $text += "  에너지 $($o.energy) (임계 57600)" }
                Show $color $text
            }
            'wifi_trend' {
                if (-not $o.valid -and -not $showAll) { $wifiInvalid++; break }
                $color = if ($o.unusual_activity) { 'Yellow' } elseif (-not $o.valid) { 'DarkGray' } else { 'Cyan' }
                $who = if ($o.slot -eq 0) { '합계' } else { "핫스팟$($o.slot)" }
                $base = if ($o.ready) { "기준 $($o.baseline) 변화 $($o.delta)" } else { '기준값 수집 중' }
                Show $color ("Wi-Fi {0}  유효 {1}  count {2}  ba {3}  {4}  이상 {5}" -f $who, (YN $o.valid), $o.count, $o.ba, $base, (YN $o.unusual_activity))
            }
            'wifi_minute'  { Show 'Magenta' ("Wi-Fi 분 요약 slot{0} {1}분: 평균 count {2}, 최대 {3}, 평균 ba {4}" -f $o.slot, $o.minute, $o.mean_count_per_snapshot, $o.max_count, $o.mean_ba) }
            'exam_summary' { Show 'Magenta' ("시험 요약 #{0}: 보고 {1} (유효 {2}, 무효 {3}), UART 오류 {4}" -f $o.exam_id, $o.reports, $o.valid, $o.invalid, $o.rx_errors) }
            'health' {
                $esp = if ($espErrors.Count) { ($espErrors.GetEnumerator() | ForEach-Object { "$($_.Key) $($_.Value)회" }) -join ', ' } else { '없음' }
                Show 'DarkCyan' ("상태  ESP 수신 {0}B, UART 오류 {1}, 넘침 {2}, 로그 손실 {3}/{4}/{5} | 최근 Wi-Fi 무효 {6}회, ESP 오류: {7}" -f $o.uart_rx_bytes, $o.uart_errors, $o.rx_overflows, $o.result_log_drops, $o.debug_queue_drops, $o.debug_rate_drops, $wifiInvalid, $esp)
                $wifiInvalid = 0; $espErrors = @{}
            }
            'debug' {
                switch ($o.tag) {
                    'UART_ERROR' {
                        $reasons = @($reasonText.Keys | Sort-Object | Where-Object { ($o.reason_flags -band $_) -ne 0 } | ForEach-Object { $reasonText[$_] }) -join '+'
                        if ($showAll) { Show 'DarkYellow' "ESP 응답 오류: $reasons (grant $($o.grant), $($o.roundtrip_ms) ms)" }
                        else { if ($espErrors.ContainsKey($reasons)) { $espErrors[$reasons]++ } else { $espErrors[$reasons] = 1 } }
                    }
                    'STM_ERROR' { Show 'DarkYellow' ("STM32/nRF 오류: {0} (seq {1}, mode {2})" -f $stmText[[int]$o.reason], $o.sequence, $o.mode) }
                    'ERROR'     { Show 'Red' "오류: $($o.message)" }
                    { $_ -in 'TASK', 'BOOT', 'INIT' } { Show 'Gray' "$($o.tag): $(if ($o.task) { $o.task + ' ' })$($o.message)" }
                    'PL_RESULT' { if ($showAll) { Show 'DarkGreen' ("PL 필터 평균 에너지 {0} (임계 {1})" -f $o.mean_energy, $o.threshold) } }
                    'STM_RX'    { if ($showAll) { Show 'DarkGreen' ("STM32 응답 seq {0} mode {1} flags {2} samples [{3}]" -f $o.sequence, $o.mode, $o.flags, ($o.samples -join ',')) } }
                    default     { if ($showAll -or -not $o.tag) { Show 'DarkGray' $line } }
                }
            }
            default { Show 'Gray' $line }
        }
    }
} catch {
    if ($_.Exception.Message -ne 'exit') { Write-Host "중지: $($_.Exception.Message)" -ForegroundColor Red }
} finally {
    if ($sp.IsOpen) { $sp.Close() }
    Write-Host "포트를 닫았어요. 기록: $logFile" -ForegroundColor Green
}
