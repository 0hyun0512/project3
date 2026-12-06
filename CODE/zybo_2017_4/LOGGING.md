# UART 상세 로그 사용법

## 실행

이번 변경은 PS C 코드만이다. 현재 50MHz/ESP UART IRQ가 포함된 XSA를 사용한다면 Vivado를 다시 빌드할 필요는 없다.

Vitis 앱에 **main.c, wifi_trend.c, debug_log.c** 세 C 파일과 각각의 헤더, app_config.h, CODE/common 헤더를 포함한 후 다시 빌드·다운로드한다. debug_log.c를 빼면 링크 오류가 난다. Cortex-A9 FreeRTOS heap은 기존 안내대로 최소 256KiB를 사용한다.

1. PC의 Serial Monitor를 먼저 115200 8N1, flow control 없음으로 연결한다.
2. 앱을 실행한다(Debug로 main에 멈췄다면 Resume).
3. BOOT/INIT/TASK/ready를 확인한 뒤 S로 측정을 시작한다.
4. PC UART에서 V/R/Q로 상세도를 바꿀 수 있다. 명령은 대문자 한 글자이며 기존 S/E/D는 유지한다.

| 명령 | 범위 |
|---|---|
| V | 기본값. 요청/응답/오류, AP 입력 통계, STM32 샘플, PL 평균 처리 결과 |
| R | V + ESP32가 보낸 JSON 원문과 PL의 입력 샘플별 게이트 에너지 |
| Q | 추가 상세 추적 끄기. 결과 JSON, health, 부팅/치명 오류는 유지 |
| S / E / D | 시작 / 종료 / 종료 후 분별 요약 재출력 |

## 보이는 과정

출력은 한 줄에 JSON 하나다. 사람이 읽을 수 있는 tag/message와 숫자 필드를 같이 둔다.

| tag 또는 kind | 의미 |
|---|---|
| BOOT | main 도달. UART 초기화 후에 지연 출력됨 |
| INIT | PC UART 준비, FPGA 레지스터 접근 시작, Queue/버퍼 및 태스크 생성 |
| TASK | ESP receive, Coil/metal, WiFi analysis, Console 시작과 우선순위 |
| UART_TX | ESP32에 실제 W+grant 요청을 보냄 |
| ESP_RAW | R에서 packet/ap/rf_done 수신 원문. Wi-Fi 전파 자체가 아니라 ESP의 UART 보고 |
| ESP_AP | AP slot, learned, 해시 별칭, count/data/ba/Duration 합계를 해석한 값 |
| UART_DONE | grant, 응답 시간, 프레임 개수, ESP 보고 생략 수, AP 보고 개수 |
| UART_ERROR | 시간 초과, JSON/길이 오류, UART 오류·버퍼 넘침, ESP 미준비, PS 보고 큐 넘침 |
| STM_TX | nRF로 보낸 session/sequence/mode, 센서 횟수 및 이전 실패 |
| STM_RX | 요청과 일치한 STM32 응답. flags 및 코일의 부호 있는 원본 12샘플 |
| STM_ERROR | 송신 실패·응답 시간 초과·센서 결과 무효·nRF 초기화 실패 |
| PL_RESULT | FIR 이력 초기화, 초기 4개 제외, 64비트 누적 후 평균/임계값, PS 처리 시간 |
| wifi_trend | PS의 AP별 baseline/delta/이상 활동/후보 주기 계산 결과 |
| health | 5초마다 버퍼·UART 오류 및 누락 카운터 |

예시(숫자는 설명용):

```json
{"kind":"debug","tag":"UART_TX","ms":1050,"grant":12,"exam_id":1,"message":"ESP W+grant request sent"}
{"kind":"debug","tag":"UART_DONE","ms":1206,"grant":12,"roundtrip_ms":156,"count":44,"data":1,"esp_reported_dropped":36,"ap_records":1,"message":"ESP reply decoded; forwarding to PS analysis"}
```

UART_ERROR의 reason_flags는 비트 합이다: 1=800ms timeout, 2=JSON/라인 길이 오류, 4=UART/수신 버퍼 오류, 8=ESP ok:false, 16=PS reports 큐가 가득 참. grant가 일치하지 않거나 필수 필드가 잘못되면 정상 결과로 사용하지 않는다.

STM mode는 1=금속, 2=코일이다. flags의 VALID=1, HIT=2다. 코일 최종 판정은 STM HIT를 그대로 사용하지 않고 PL 에너지를 기준으로 한다. PL raw_energies는 입력 12샘플에 대한 **게이트 적용 출력**이며 LP/BP/HP 세 대역을 각각 읽은 값은 아니다. 현재 Verilog 포트는 energy 하나만 제공한다.

ESP_RAW의 line은 임의의 UART 바이트가 잘못된 JSON을 만들지 않도록 byte 단위 U00xx escape를 사용한다. 한글 UTF-8 바이트도 이 방식으로 보일 수 있다. PC Python에서 `record['line'].encode('latin1').decode('utf-8', errors='replace')`로 표시용 문자열을 복원할 수 있다. 로그 버퍼보다 큰 원문 표현은 잘못된 JSON 대신 생략하고 debug_format_drops를 올린다. ESP가 원래 보고하지 않은 프레임/정보를 복원하는 기능은 아니다.

## 다른 통신을 보호하는 방식

- ESP UART ISR에서는 바이트 복사와 카운터 증가만 한다. printf/로그 큐/포맷 작업을 넣지 않았다.
- 수신/센서 태스크의 추가 상세 로그는 고정 크기 DebugEvent를 `xQueueSend(..., 0)`으로 복사한다. 동적 할당, UART 출력, 대기 시간을 사용하지 않는다.
- 새 상세 로그의 문자열 변환과 PC 전송은 우선순위 1 Console에서 수행한다. 기존 결과 로그도 큐가 가득 찼을 때 기다리지 않게 변경했다.
- Console은 PC UART TX FIFO에 공간이 있는 경우만 최대 16바이트/tick을 쓰고 양보한다. UART를 기다리며 busy-wait하지 않는다. JSON의 마지막 줄바꿈까지 보낸 뒤 다음 기록을 선택한다.
- 기존 결과 JSON 큐를 상세 로그보다 먼저 소비한다. 상세 로그는 평균 4096B/s, 최대 4096바이트 burst의 token bucket으로 제한한다. 전체 PC UART 용량은 115200 8N1에서 이론상 11520B/s다.
- 큐/대역폭이 부족하면 **상세 로그를 버리고 생략 횟수를 기록**한다. 모든 상세 로그 보존과 무제한 전송을 동시에 보장하지 않는다.
- 시험 중 AP 별칭 변경으로 분 요약을 출력할 때도 로그 큐를 기다리지 않는다. 시험 종료 상태의 D/E 요약은 분석 태스크가 출력 큐를 기다릴 수 있지만 ISR/수신 태스크와는 분리된다.
- 부팅 직접 출력은 태스크/측정 시작 전만 사용하며 UART FIFO 고장 시 폴링 횟수 제한으로 빠져나온다.

추가 메모리 복사와 인터럽트/태스크 실행 비용까지 0이 되는 것은 아니다. 실제 보드에서 로그 Q/V/R 상태의 응답 시간과 아래 지표를 비교해야 통신에 대한 영향 범위를 확인할 수 있다. 핀·baud·ESP/STM 패킷 규격·PL 연산은 변경하지 않았다.

## health 판독과 로그가 전혀 없을 때

- uart_rx_bytes: ESP→PS에서 읽은 바이트 수. S 이후 늘지 않으면 배선/ESP 요청 응답부터 확인.
- uart_errors / rx_overflows: 하드웨어 오류 및 PS 수신 StreamBuffer 넘침. 증가하면 수신 문제.
- rx_pending: 아직 파싱하지 않은 수신 바이트.
- report_drops: PS 분석 큐가 가득 차 생략된 보고. 증가하면 분석이 밀리고 있음.
- result_log_drops: PC용 결과/상태 로그의 큐/길이 제한 생략. 캡처/PL 계산을 멈추지 않는다.
- debug_queue_drops / debug_rate_drops / debug_format_drops: 상세 로그의 큐/대역폭/길이 제한 생략. R에서 증가할 수 있고 수신 프레임 누락과 다르다.

UART 초기화 실패 자체는 UART로 출력할 수 없다. Vitis Watch에서 전역 `boot_stage`와 `boot_uart_stalls`를 확인한다. stage: 1=main 진입, 2=PC UART 준비, 3=FPGA 레지스터 접근 단계, 4=자원 생성, 5=태스크 생성 및 scheduler 진입, 91=UART 설정/주소 불일치, 92=UART 초기화 실패, 93=자원 할당 실패, 94=태스크 생성 실패, 95=scheduler 비정상 복귀. boot_uart_stalls가 증가하면 부팅 UART 출력 대기 제한에 걸린 것이다.

실물 비교 시험: 같은 핫스팟 트래픽/코일 입력에서 Q/V/R을 각각 실행해 UART_ERROR·rx_overflows·report_drops·응답 시간 변화를 비교한다. 상세 로그 drop은 허용하되 실제 수신/분석 누락은 원인을 확인한다. 이 보드 시험은 아직 수행하지 않았다.
