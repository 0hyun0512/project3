# EXAMSHIELD Zybo PS / PL 코드

2026-12-06. 첨부 `filter.v`와 GitHub `0hyun0512/project3`의 ESP32/STM32 인터페이스를 기준으로 만든 별도 작업 폴더다. 원본 저장소에는 업로드하지 않았다.

## 구성

```text
ESP32 --UART--> AXI UARTLite --AXI--> PS (FreeRTOS, JSON 해석/장시간 분석)
STM32 --nRF24--> PS (기존 GPIO SPI) --> AXI GPIO --> PL의 3개 병렬 FIR
                                              <-- 게이트 에너지 <--
PS --내장 USB UART--> PC (JSONL 로그 저장)
```

- PL: 첨부 필터 그대로 사용. LP/BP/HP FIR 및 제곱·에너지 비교가 병렬 조합회로로 합성된다.
- PS: 64비트 코일 에너지 누적, ESP32 요청/수신, AP별 기준값·변화·후보 주기·분별 통계.
- 현재 코일 패킷은 12샘플뿐이다. AXI GPIO로 전달하며 DMA는 사용하지 않는다.
- Wi-Fi 통계를 형식적으로 FPGA에 다시 보내지 않는다.

## 파일

| 파일 | 용도 |
|---|---|
| hardware/create_design.tcl | PS, AXI GPIO 2개, UARTLite, UART IRQ, filter 연결 및 주소 배정 |
| hardware/build_bitstream.tcl | 구현/비트스트림 생성, 타이밍 확인, XSA 내보내기 |
| hardware/filter.v | 사용자가 제공한 필터, 내용 변경 없음 |
| hardware/pins.xdc | 팀 저장소의 기존 핀 배정 |
| hardware/upstream_build.tcl | 비교용 원본, 실행하지 않아도 됨 |
| software/main.c | FreeRTOS 앱, UART ISR, 코일/금속 측정, 시험 관리 |
| software/wifi_trend.c / .h | UART JSON 파서 및 PS 장기 분석 |
| software/app_config.h | 주소, 주기, 시험 시간, 실험용 임계값 |
| software/common/ | 기존 STM32와 일치하는 nRF 패킷/드라이버 |
| tests/ | PS 분석 테스트, 필터 시뮬레이션·합성 검증 |

## 1. Vivado에서 열기

Vivado 도구가 한글 경로에서 실패하는 일을 피하려면 이 폴더를 예를 들어 `C:/fpga_projects/project3_zybo_ps_pl`로 복사한다. 기존 GUI 프로젝트와 합치지 않고 별도 프로젝트를 생성한다.

1. 현재 프로젝트를 저장하고 **File > Project > Close**.
2. Tcl Console에서 실행한다.

```tcl
source C:/fpga_projects/project3_zybo_ps_pl/hardware/create_design.tcl
```

기본은 Zybo Z7-20, 생성 위치는 `C:/fpga_projects/examshield_hw`다. 기존 프로젝트가 있으면 덮어쓰지 않고 중단한다. 다른 위치/모델을 원하면 스크립트 상단 기본값을 수정한다. 배치 실행 시에는 다음 인자를 쓸 수 있다.

```powershell
vivado -mode batch -source C:/fpga_projects/project3_zybo_ps_pl/hardware/create_design.tcl -tclargs 20 C:/fpga_projects/examshield_hw
```

3. Sources의 `system.bd`를 더블클릭하면 연결을 볼 수 있다.
4. 블록을 검토한 다음 Tcl Console에서 실행한다.

```tcl
source C:/fpga_projects/project3_zybo_ps_pl/hardware/build_bitstream.tcl
```

생성되는 `examshield.xsa`를 Vitis에 사용한다. 타이밍 위반 시 스크립트는 XSA 내보내기를 중단한다. setup만 아니라 hold/DRC/미제약 경로도 보고서로 확인해야 한다.

### 주요 설정

| 항목 | 값 |
|---|---|
| ARM | Cortex-A9 core 0, 보드 프리셋 |
| PL FCLK0 | **50 MHz** |
| radio_io | 0x41200000, CH1 4비트 출력 / CH2 1비트 입력 |
| fir_io | 0x41210000, CH1 14비트 출력 / CH2 32비트 입력 |
| esp_uart | 0x40600000, 115200 / 8N1 |
| UART interrupt | IRQ_F2P[0] → GIC ID 61, 상승 에지 |
| PC UART | PS UART1 / MIO48~49, 0xE0001000 |

UARTLite는 PL에 있는 통신 IP이고 PS가 JSON을 해석한다. 코일 경로는 PS→PL→PS다.

**50 MHz 선정 이유:** 첨부 회로는 FIR→제곱→비교→선택이 한 사이클에 이어진다. 초기 100 MHz OOC 합성 검증에서 setup WNS 약 -4.94 ns가 나와 기본 클록을 낮췄다. 필터를 파이프라인화하면 strobe/출력 완료 인터페이스와 PS 읽기 코드도 함께 변경해야 한다. 최종 구현 후 타이밍이 기준이며 OOC 합성만으로 보드 동작을 보장하지 않는다.

Board Store에 설치한 보드 경로는 스크립트가 사용자 캐시에서 찾는다. 찾지 못하면 Vivado 시작 전 환경변수 `EXAMSHIELD_BOARD_REPO`에 보드 저장소 디렉터리를 지정한다. 임의의 부품으로 대체하지 않는다.

## 2. 물리 배선

| ESP32-C5 | Zybo Z7 | FPGA 핀 |
|---|---|---|
| GPIO6 TX | JD2 (`esp_rx`) | T15 |
| GPIO7 RX | JD1 (`esp_tx`) | T14 |
| GND | JD5 또는 JD11 | 공통 GND |

각 보드는 자체 전원을 사용한다. 두 전원 출력은 서로 잇지 않는다. GPIO7은 ESP32-C5 스트래핑 핀이므로 리셋 시 Zybo 출력이 부팅 상태에 영향을 주는지 팀 실물 보드에서 확인한다.

| nRF24 핀 | Zybo 핀 | 신호 |
|---|---|---|
| SCK | JC1 / V15 | radio_sck |
| MOSI | JC2 / W15 | radio_mosi |
| MISO | JC3 / T11 | radio_miso |
| CSN | JC4 / T10 | radio_csn |
| CE | JC7 / W14 | radio_ce |

nRF24 전원은 3.3V·GND이며 모듈의 요구 전류/디커플링을 확인한다. 기존 팀 nRF 구성(2476MHz, 주소 EXAM3, 32바이트 패킷)을 유지한다.

## 3. Vitis 소프트웨어 설정

1. Vivado와 같은 버전의 Vitis를 열고 영문 경로의 workspace를 선택한다.
2. **Platform Component**를 생성하고 위 `examshield.xsa`를 지정한다.
3. `ps7_cortexa9_0`, OS **freertos10_xilinx** 도메인을 선택한다. Linux 도메인이 아니다.
4. BSP 설정을 아래와 같이 맞춘 뒤 플랫폼을 빌드한다. Vitis 버전에 따라 항목의 UI 이름은 다를 수 있다.
5. 해당 플랫폼/도메인으로 **Application Component / Empty Application** 생성.
6. 기본 main을 제거하고 `software` 안의 파일들을 앱 src에 복사한다. `common` 하위 폴더를 유지한다. `wifi_trend.c`도 빌드 대상이어야 한다.
7. C 표준 GNU11 이상, 경고 `-Wall -Wextra`, 수학 라이브러리 **m**를 추가한다. `printf` 실수 출력이 가능한 libc 설정을 사용한다. nano printf를 사용하면 `_printf_float` 활성화가 추가로 필요할 수 있다.
8. 링커 스크립트에서 코드/정적 데이터/heap/stack을 **DDR**에 배치한다. 앱 heap/stack도 충분히 확보한다(예: 각각 256KiB/64KiB). FreeRTOS heap은 별도 설정이다.
9. 앱을 빌드하고 JTAG로 FPGA bitstream 및 PS 초기화를 포함하여 실행한다. 별도 보드 초기화 없이 ELF만 실행하면 DDR/클록/FPGA 주소가 준비되지 않는다.

### BSP 필수 설정

- tick rate: 1000Hz, 32비트 tick.
- preemption, dynamic allocation, mutexes, task notifications, stream buffers 사용.
- task priorities 최소 6개(0~5), FreeRTOS total heap 최소 256KiB.
- `INCLUDE_vTaskDelay=1`, `INCLUDE_vTaskSuspend=1`, `INCLUDE_vTaskDelete=1`.
- `configASSERT` 활성화 권장. malloc/stack overflow hook을 켜면 hook 구현도 추가한다.
- ARM CA9 interrupt port helper `xPortInstallInterruptHandler` / `vPortEnableInterrupt` 사용.
- ISR 우선순위는 GIC 0xF0. FromISR 호출이 허용되는 BSP 우선순위 범위인지 확인한다. GIC를 앱에서 다시 초기화하지 않는다.
- BSP의 stdin/stdout도 PS UART1로 설정한다. 프로그램은 이 UART의 주소를 확인하고 다르면 시작을 거부한다.

### 태스크 우선순위

| 태스크 | 우선순위 | 이유 |
|---|---:|---|
| ESP receive | 5 | ISR 버퍼를 빨리 소비하고 요청 응답을 완성해야 함 |
| Coil/metal | 3 | 센서 요청/응답 시간 제한, 짧은 필터 입출력 |
| WiFi trend | 2 | 긴 분석은 수신/센서 태스크에 의해 선점 가능 |
| Console | 1 | 화면 출력/명령 처리, 데이터 수신을 막으면 안 됨 |

UART ISR은 하드웨어 FIFO를 StreamBuffer로 복사하기만 한다. 메시지 해석/통계/printf는 ISR에서 하지 않는다. 분석 보고 Queue, 출력 Queue, 상태 보호 Mutex(우선순위 상속), 실행 상태 EventGroup, 요약 요청 Task Notification을 사용한다. ESP32의 counting semaphore 및 STM32의 DMA/notification 구조도 기존대로 유지한다.

## 4. 운용 및 출력

PC 시리얼 터미널 115200 8N1에서 다음 **ASCII 대문자**를 보낸다.

- `S`: 시험 시작(기본 120분). 400ms 예열 후 첫 요청. `EXAM_DURATION_MS`로 변경.
- `E`: 종료 및 분별 요약 출력. 요약 완료 전 새 시험 시작은 거부한다.
- `D`: 종료 상태에서 분별 요약 재출력 요청. 시험 중에는 무시한다.

ESP32에는 300ms 주기로 `'W' + grant`를 요청한다. 응답이 늦으면 다음 요청을 몰아서 보내지 않는다. PC 로그는 별도로 JSONL 파일로 저장해야 재부팅 후에도 기록이 남는다. RAM에는 각 시계열의 최근 128개 샘플과 최대 240분의 분별 요약을 유지한다. SD 영구 저장은 아직 구현하지 않았다.

`wifi_trend`는 다음을 포함한다.

- `slot=0`: rf_done의 전체 합계, alias 00000000(실제 AP가 아님).
- `slot=1/2`: 새 `ap` 메시지에 포함된 AP별 해시 별칭, count, data, ba.
- `duration_sum_us`: ESP32의 `air_us`를 의미에 맞게 바꾼 출력 이름.
- baseline: 최초 30개 유효 응답의 평균/분산. 고정 기준값이며 첫 30개가 정상 환경이라고 가정한다.
- delta / unusual_activity: 기준 대비 증가와 3개 연속 증가. 실험용 임계값이며 부정행위 확정이 아니다.
- period: 최근 데이터의 Pearson 시차 상관, 16개 보고마다 계산. 간격이 300±50ms 범위에 들지 않으면 무효. 최소 64개 샘플, 시차 2~32개/최소 3주기 범위만 평가한다. 기본 대략 0.6~9.6초 후보 범위이며 기본주기/고조파를 확정하지 않는다.
- time_basis=ps_receipt_approx: PS가 응답을 받은 시각 기준, ESP 관측 구간의 정확한 시각이 아니다.
- bytes/channel=null: 아직 전달되지 않는 값. **TODO 주석 유지**, 추정값으로 채우지 않는다.

AP 별칭이 바뀌면 이전 시계열의 분 요약을 PC로 내보내고 해당 AP의 분석 상태를 초기화한다. 부팅 ID가 없어 ESP32 재부팅/같은 salt 해시 충돌을 완전히 판별할 수는 없다. slot은 설정상의 AP 번호이며 채널 번호나 좌석 위치가 아니다.

## 5. 최신 ESP32 JSON 대응 및 한계

확인한 최신 ESP32 blob: `283cbeaa9e95250397a10bd8f4fbd08a68a0fdef`.

```json
{"kind":"ap","grant":40,"slot":1,"learned":true,"alias":"abcdef01","count":20,"data":2,"ba":8,"air_us":1500}
{"kind":"rf_done","grant":40,"ok":true,"count":20,"data":2,"dropped":12}
```

- PS는 키 순서/공백에 의존하지 않고 `packet`, `ap`, `rf_done`을 구분한다. `packet` 최대 8줄은 전체 시계열로 사용하지 않는다. 이전 aggregate-only 형식도 지원한다.
- ba는 Block Ack 프레임 수다. 다운로드 전용 증거/수신 바이트량으로 해석하지 않는다.
- **air_us는 Duration 필드 합계다. 실제 RF 점유시간/전송량/점유율이 아니다.** 중복 예약과 서로 겹치는 시간이 있어 300000으로 나눠 사용률로 표시하지 않는다.
- ESP32가 2개 AP를 지원해도 동시에 듣는 채널은 하나다. 부팅 스캔의 채널 정보는 USB 콘솔로만 출력되며 Zybo UART에는 아직 없다. 다른 채널 AP의 0개 관측은 통신 없음의 증거가 아니다.
- 최근 300ms 창은 요청마다 겹치거나 빠질 수 있다. count 합을 시험 전체의 고유 패킷 수로 표시하지 않는다. 분 통계는 **관측 스냅샷 평균·최대**다.
- UART의 dropped는 헤더 Queue 누락과 8개 제한에 의한 생략이 섞인 값이다. 무선 누락률로 사용하지 않는다.
- 향후 channel, window_seq/start/end, bytes, boot_id 등을 ESP에서 제공하면 정확한 시각·누적량 계산을 추가한다. 현재 total_bytes는 null이다.
- 연속 관측에서는 rf_done 응답이 ESP32 감시 중단을 의미하지 않는다. nRF와 수신 간섭을 보드에서 측정해야 한다.

## 6. 코일 처리 및 필터 주의점

- STM32는 `ADC-2048` 부호 있는 샘플을 보내므로 PS에서 다시 2048을 빼지 않는다. -2048~2047 범위를 검사한다.
- STM32의 `pick_sensor` 승인 규칙에 맞춰 metal/coil 카운터·실패 상태를 요청에 넣는다. 6회씩 처리한 뒤 새 라운드로 계속 측정한다.
- 첨부 filter의 clear와 상승 strobe를 사용하며, 각 12샘플 묶음마다 FIR 이력을 초기화한다. 첫 4출력은 제외하고 **uint64_t로 누적**한다. 떨어진 측정 묶음을 연속 샘플로 연결하지 않는다.
- 코일 HIT는 PL의 게이트 에너지 기준으로 판정한다. STM32의 원시 분산 HIT를 OR해서 필터 판정을 우회하지 않는다. metal HIT는 기존 STM32/Uno 결과를 사용한다.
- 5탭 필터는 주석에 적힌 주파수 대역이 깔끔히 분리됨을 보장하지 않는다. 샘플별 제곱 비교는 엄밀한 SNR 추정이 아니다. 1/8 감쇠 및 임계값 57600은 실측 재보정이 필요하다.
- 12샘플(8kHz에서 1.5ms) 묶음은 안정적인 장시간 스펙트럼 추정용으로 짧다. FFT/주파수 정확도를 주장하려면 연속 샘플 수·전송 프로토콜을 확장해야 한다.

## 7. 검증과 다음 보드 시험

`VALIDATION.md`에 실제 수행한 항목과 미수행 항목을 구분했다. C 분석 로직 호스트 테스트, 필터 XSIM 시뮬레이션, Vivado 블록 검증/필터 OOC 합성은 보드 동작 검증을 대신하지 않는다.

학교에서 확인할 순서: 비트스트림 타이밍/DRC → Vitis BSP 및 앱 전체 빌드 → PC ready → ESP JSON 수신 → nRF readback → 코일 수치와 기준 입력 비교 → AP 1/2 변화 로그 → 장시간 로그/overflow 검증.

## 출처

- ESP32: https://github.com/0hyun0512/project3/blob/main/CODE/esp32/main/main.c
- STM32: https://github.com/0hyun0512/project3/blob/main/CODE/stm32/stm32.ino
- 기반 Vivado/nRF 코드: https://github.com/0hyun0512/project3/tree/main/CODE/zybo
- UARTLite 드라이버: https://github.com/Xilinx/embeddedsw/blob/master/XilinxProcessorIPLib/drivers/uartlite/src/xuartlite_l.h
- CA9 FreeRTOS interrupt API: https://github.com/Xilinx/embeddedsw/blob/master/ThirdParty/bsp/freertos10_xilinx/src/Source/portable/GCC/ARM_CA9/portmacro.h
