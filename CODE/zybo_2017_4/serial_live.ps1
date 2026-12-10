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
$coilThr = 15000  # updated from PL_RESULT.threshold
$wifiInvalid = 0
$espErrors = @{}
$reasonText = @{ 1 = '응답 없음'; 2 = 'JSON 오류'; 4 = 'UART 오류'; 8 = 'ESP 미준비(핫스팟 못 찾음)'; 16 = 'PS 큐 가득' }
$stmText = @{ 1 = '송신 실패'; 2 = '응답 시간 초과'; 3 = '센서 결과 무효'; 4 = 'nRF 초기화 실패' }
$modeText = @{ 1 = '금속'; 2 = '코일' }
$cmdText = @{
    'exam already running; press E first' = '이미 시험 중이에요. 새 시험은 E를 먼저 누르세요'
    'previous exam summary still being sent; press S again after the summary' = "이전 시험 요약을 보내는 중이에요. '시험 요약' 줄이 뜬 뒤 S를 다시 누르세요"
    'exam already ending' = '이미 종료 중이에요'
    'no exam running' = '진행 중인 시험이 없어요'
    'summary is available after E' = '요약은 E로 시험을 끝낸 뒤에 볼 수 있어요'
}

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
                if ($o.sensor -eq 'coil') { $text += "  에너지 $($o.energy) (임계 $coilThr)" }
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
                    'STM_ERROR' {
                        $extra = ''
                        if ($o.reason -eq 2 -and $null -ne $o.wait_ms) { $extra = ' | {0}ms 동안 {1}번 확인, 채널 신호 감지 {2}번, 엉뚱한 패킷 {3}개' -f $o.wait_ms, $o.polls, $o.rpd_hits, $o.mismatched_replies }
                        if ($o.reason -eq 2 -and $null -ne $o.tx_ack) { $extra += $(if ($o.tx_ack) { ' | 요청은 STM32가 받음(ACK, 재전송 {0}번) → 응답이 안 옴' -f $o.tx_retries } elseif ($o.tx_result -eq 'ACK_TIMEOUT') { ' | 요청 ACK 확인 안 됨(ACK_TIMEOUT: nRF가 송신 완료/실패를 알려 주지 않음)' } else { ' | 요청 ACK 못 받음(재전송 {0}번 모두 실패) → STM32가 요청을 못 받음' -f $o.tx_retries }) } elseif ($o.reason -eq 3 -and $o.wait_ms) { $extra = ' | 응답은 {0}ms 만에 왔지만 STM32가 결과를 무효로 보냄' -f $o.wait_ms }
                        Show 'DarkYellow' ("STM32/nRF 오류: {0} (seq {1}, {2}){3}" -f $stmText[[int]$o.reason], $o.sequence, $modeText[[int]$o.mode], $extra)
                    }
                    'NRF_DIAG' {
                        $when = if ($o.sequence -eq 0) { '초기화 직후' } else { '시간 초과 {0}번 연속, seq {1}' -f $o.consecutive_timeouts, $o.sequence }
                        $state = if ($o.config_ok) { '설정 정상' } else { '설정 이상(모듈이 설정을 잃었거나 ACK 설정이 다름)' }
                        $addr = if ($o.address_ok) { 'EXAM3' } else { '틀림' }
                        Show $(if ($o.config_ok) { 'DarkCyan' } else { 'Red' }) ("Zybo nRF [{0}]: {1} | 채널 {2}, CONFIG 0x{3:X2}, STATUS 0x{4:X2}, FIFO 0x{5:X2}, RF_SETUP 0x{6:X2}, 주소 {7}, ACK {8}, 재전송 설정 0x{9:X2}" -f $when, $state, $o.rf_ch, [int]$o.config, [int]$o.status, [int]$o.fifo_status, [int]$o.rf_setup, $addr, $(if ($o.en_aa -eq 1) { '켜짐' } else { '꺼짐' }), [int]$o.setup_retr)
                    }
                    'STM_STATS' {
                        $rate = if ($o.requests) { [math]::Round(100 * $o.replies / $o.requests) } else { 0 }
                        $col = if ($rate -ge 90) { 'Green' } elseif ($rate -ge 50) { 'Yellow' } else { 'Red' }
                        Show $col ("STM32 통신 최근 {0}회: 응답 {1}({2}%), 시간 초과 {3}, 결과 무효 {4}, 요청 ACK 없음 {5}, 재전송 {13}번 | 응답 평균 {6}ms 최대 {7}ms | 채널 신호 {8}% | 연속 시간 초과 {9}(최장 {10}) | 이번 시험 {11}/{12}" -f $o.requests, $o.replies, $rate, $o.timeouts, $o.invalid, $o.tx_no_ack, $o.avg_reply_ms, $o.max_reply_ms, $o.rpd_percent, $o.consecutive_timeouts, $o.longest_timeout_streak, $o.exam_replies, $o.exam_requests, $o.tx_retries)
                    }
                    'CMD' {
                        $msg = if ($cmdText.ContainsKey($o.message)) { $cmdText[$o.message] } else { $o.message }
                        Show 'Magenta' ("명령 {0} 무시됨: {1}" -f $o.command, $msg)
                    }
                    'ERROR'     { Show 'Red' "오류: $($o.message)" }
                    { $_ -in 'TASK', 'BOOT', 'INIT' } { Show 'Gray' "$($o.tag): $(if ($o.task) { $o.task + ' ' })$($o.message)" }
                    'PL_RESULT' { if ($o.threshold) { $coilThr = $o.threshold }; if ($showAll) { Show 'DarkGreen' ("PL 필터 평균 에너지 {0} (임계 {1})" -f $o.mean_energy, $o.threshold) } }
                    'STM_RX'    { if ($showAll) { Show 'DarkGreen' ("STM32 응답 seq {0} {1} flags {2}, {3}ms 만에 도착 ({4}번 확인, 요청 ACK {6}, 재전송 {7}번) samples [{5}]" -f $o.sequence, $modeText[[int]$o.mode], $o.flags, $o.reply_ms, $o.polls, ($o.samples -join ','), (YN $o.tx_ack), $o.tx_retries) } }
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
