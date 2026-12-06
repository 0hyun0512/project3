# Zybo PS / PL 단일 빌드

Zybo의 공식 소스 위치는 **CODE/zybo**다. 기존 20초 스캔 main.c를 장시간 Wi-Fi 분석 버전으로 교체했다. 별도 zybo_ps_pl 폴더는 제거했다. ESP32/STM32/UNO 펌웨어와 팀원 filter.v, pins.xdc는 유지한다.

## 파일과 하드웨어

| 파일 | 역할 |
|---|---|
| main.c | Cortex-A9 FreeRTOS 앱, ESP UART ISR, 코일/금속 요청, 시험 관리 |
| wifi_trend.c / .h | 최신 packet/ap/rf_done JSON 구분, AP별 장시간 분석 |
| debug_log.c / .h | 상세 로그 형식·대역폭 제한·비차단 UART 분할 전송 |
| app_config.h | 주소·주기·시험 시간·실험 임계값 |
| filter.v | 팀원 3개 병렬 FIR + 제곱 + 에너지 게이트, 원본 유지 |
| build.tcl | PS/PL 연결 생성, 기본적으로 비트스트림 및 XSA까지 생성 |
| build_bitstream.tcl | 생성된 프로젝트의 구현/타이밍 확인/XSA 내보내기 |
| pins.xdc | 기존 팀 배선 유지 |
| ../common/radio.h, protocol.h | STM32와 공유하는 유일한 nRF 규격 |
| tests/, validation/, VALIDATION.md | 검증 코드·실제 리포트·검증 범위 |

```text
ESP32 → PL의 UARTLite → PS: JSON 수신·해석·AP별 시계열 분석
STM32 → nRF24 → PS → AXI GPIO → PL: 3개 병렬 FIR → 게이트 에너지 → PS
PS → 내장 USB UART → PC: JSONL 로그
```

| 설정 | 값 |
|---|---|
| PL FCLK0 | 50MHz |
| radio_io | 0x41200000, CH1=4비트 출력 / CH2=1비트 입력 |
| fir_io | 0x41210000, CH1=14비트 출력 / CH2=32비트 입력 |
| esp_uart | 0x40600000, 115200 8N1 |
| UARTLite IRQ | IRQ_F2P[0] → GIC ID 61, 상승 에지 |
| PC UART | PS UART1 / MIO48~49, 0xE0001000 |

control[11:0]은 부호 있는 샘플, [12]는 상승 strobe, [13]은 clear다. STM32는 ADC-2048 값을 보내므로 PS에서 다시 빼지 않는다. 샘플 묶음마다 이력을 초기화하고 첫 4출력을 제외해 64비트로 에너지를 누적한다. 코일은 PL 에너지로 판정하며 STM32의 원시 HIT로 우회하지 않는다.

## Vivado

전체 저장소를 영문 경로(예: C:/fpga_projects/project3)에 두고 Digilent 보드 파일을 설치한다. 기존 GUI 프로젝트는 저장 후 닫는다. 기존 파일/프로젝트를 덮어쓰는 -force 생성은 하지 않는다.

전체 빌드(기존과 같은 인자 10 또는 20):

```powershell
vivado -mode batch -source CODE/zybo/build.tcl -tclargs 20
```

기본 결과는 `CODE/zybo/build-20/project3.xpr`, `project3.xsa`다. Z7-10은 10을 사용한다. 다른 출력 위치와 블록 생성만 실행하려면:

```powershell
vivado -mode batch -source CODE/zybo/build.tcl -tclargs 20 C:/fpga_projects/zybo-review design
```

GUI Tcl Console에서 블록 생성만 실행하려면:

```tcl
set argv {20 C:/fpga_projects/zybo-review design}
source C:/fpga_projects/project3/CODE/zybo/build.tcl
```

`system.bd`를 열어 연결을 검토한다. 이후 같은 세션에서 `source C:/fpga_projects/project3/CODE/zybo/build_bitstream.tcl`로 비트스트림을 생성할 수 있다. setup 위반 시 XSA 내보내기는 중단한다. 전체 구현의 hold/DRC/미제약 경로도 확인해야 한다.

50MHz는 필터의 100MHz 합성 타이밍 위반 때문에 선정했다. 주파수 샘플링은 STM32의 8kHz이며 PL 실행 클록과 다르다. UART IRQ 연결이 없는 과거 XSA는 새 main.c와 호환되지 않으므로 **반드시 새로 생성한 XSA로 Vitis 플랫폼을 갱신**한다.

## Vitis

1. 동일 릴리스의 Vitis에서 위 XSA로 Platform Component를 생성한다.
2. CPU `ps7_cortexa9_0`, OS `freertos10_xilinx`를 선택한다.
3. BSP: tick 1000Hz, 32비트 tick, preemption, dynamic allocation, mutex, notification, stream buffer, software timer 사용. FreeRTOS heap 최소 256KiB, priority 수 최소 6.
4. `INCLUDE_vTaskDelay`, `INCLUDE_vTaskSuspend`, `INCLUDE_vTaskDelete`를 1로 설정한다. assert 권장. overflow/malloc hook을 켜면 hook 구현도 추가한다.
5. stdin/stdout은 PS UART1로 설정한다. ISR GIC 우선순위 0xF0이 BSP의 FromISR 허용 범위인지 확인하고 별도의 GIC를 재초기화하지 않는다.
6. Empty Application을 만든다. `main.c`, `wifi_trend.c`, `wifi_trend.h`, `debug_log.c`, `debug_log.h`, `app_config.h`를 앱의 `src/zybo/`에, `CODE/common` 헤더를 `src/common/`에 배치한다. 기존 템플릿 main은 제거하고 세 C 파일을 모두 빌드 대상에 포함한다.
7. GNU11 이상, `-Wall -Wextra`, 수학 라이브러리 `m`를 사용한다. 실수 printf가 가능한 libc 설정이 필요하다(nano 사용 시 `_printf_float` 옵션 확인).
8. 정적 데이터/코드/heap/stack은 DDR에 배치한다. 앱 heap 256KiB, stack 64KiB를 시작값으로 사용할 수 있다. FreeRTOS heap과는 별도다.
9. 플랫폼과 앱을 빌드하고 PS 초기화·비트스트림 다운로드를 포함해 JTAG 실행한다. 최종 Vitis 링크/보드 검증은 아직 필요하다.

## 태스크 및 운용

| 태스크 | 우선순위 | 이유 |
|---|---:|---|
| ESP receive | 5 | ISR 버퍼 소비·응답 수신 우선 |
| Coil/metal | 3 | 센서 시간 제한과 짧은 PL 입출력 |
| WiFi trend | 2 | 장기 계산은 수신에 의해 선점 가능 |
| Console | 1 | 출력은 수신보다 후순위 |

ISR은 FIFO→StreamBuffer 복사만 한다. 보고/출력 Queue, 상태 보호 Mutex, 실행 상태 EventGroup, 요약 요청 Notification을 사용한다. 코일 12샘플 묶음은 GPIO로 전달하며 DMA를 사용하지 않는다. STM32의 pick_sensor 규칙에 맞춰 카운터/실패 상태를 요청에 포함하며 6회 라운드가 끝나면 새 라운드로 계속 측정한다.

PC UART 115200 8N1 명령:

- `S`: 시험 시작, 기본 120분. 첫 요청 전 400ms 예열.
- `E`: 종료와 분별 요약. 요약 완료 전 재시작은 거부.
- `D`: 종료 상태에서 분별 요약 재출력.
- `V` / `R` / `Q`: 일반 추적 / ESP 원문·PL 샘플별 상세 / 추가 추적 끄기. [UART 로그 안내](LOGGING.md) 참고.

ESP32에는 300ms 주기로 W+grant를 요청한다. 응답이 늦으면 몰아서 요청하지 않는다. PS에는 전체 합계(slot=0) 및 AP 1/2별로 최근 128개 샘플과 최대 240분 요약을 저장한다. PC에서 JSONL을 저장해야 재부팅 후에도 기록이 남는다. SD 저장은 미구현이다.

출력은 `ready`, `exam`, `wifi_trend`, `wifi_minute`, `exam_summary`, `sensor`, `debug`, `health`, `debug_config`다. 기존 DASHBOARD는 20초 scan/token/wifi 이벤트를 기대하므로 새 장시간 이벤트에 대한 UI 연동은 별도로 필요하다. 먼저 시리얼 터미널로 검증한다.

## 분석 의미와 남은 항목

- ESP32 최신 AP JSON의 slot/alias/count/data/ba/air_us를 처리한다. packet 최대 8개는 전체 시계열로 사용하지 않는다. 과거 aggregate-only rf_done도 지원한다.
- AP별 최초 30개 유효 스냅샷의 평균/분산이 기준이다. 이후 증가량·3개 연속 증가·분별 평균/최대·후보 주기를 계산한다. 임계값은 실험용이며 부정행위 확정이 아니다.
- 후보 주기는 최근 Pearson 시차 상관이며 불규칙 수신 간격에서 무효 처리한다. 300ms 내부 주기나 정확한 기본주기를 복원하지 않는다.
- `air_us`는 Duration 필드 합이다. PS는 `duration_sum_us`로 출력하며 실제 전파 점유시간/점유율/전송량으로 해석하지 않는다. ba도 다운로드 전용 증거가 아니다.
- 관측 시각은 PS 응답 수신 기준 근사값이다. 최근 300ms 창은 중복·누락이 있을 수 있어 합계를 시험 전체의 고유 프레임 수로 주장하지 않는다.
- channel/bytes/ESP boot ID/정확한 window_seq/start/end는 TODO다. 미제공 채널/바이트는 null이다. AP 별칭이 바뀌면 이전 요약을 출력하고 해당 분석 상태를 초기화한다.
- ESP는 2개 AP를 지원하지만 동시에 듣는 채널은 하나다. 다른 채널의 0은 통신 없음의 증거가 아니다.
- rf_done은 연속 관측 중단 응답이 아니다. nRF와의 RF 간섭은 통합 실측해야 한다.
- 첨부 필터의 5탭 계수는 엄밀한 대역 분리/SNR 추정을 보장하지 않는다. 에너지 임계값 57600은 게이트 필터에서 재보정해야 한다. 12샘플은 장시간 스펙트럼 분석용으로 짧다.

## 핀과 검증

핀 배선은 [CIRCUIT/README.md](../../CIRCUIT/README.md)를 따른다. ESP GPIO6 TX→JD2/T15, GPIO7 RX←JD1/T14, 공통 GND. nRF는 JC1/2/3/4/7, VCC 3.3V다. ESP와 Zybo는 자체 전원을 사용하고 전원 출력끼리 연결하지 않는다. GPIO7 스트래핑 영향은 실물 리셋 시험으로 확인해야 한다.

[VALIDATION.md](VALIDATION.md)에 XSIM·PS 테스트·50MHz OOC 합성 결과와 미수행 범위를 기록했다. 보드 프리셋 DDR DQS 지연 Critical Warning을 임의로 0으로 바꾸지 않았다. 전체 Z7-20 비트스트림/XSA 생성과 내부 배치배선 타이밍은 통과했다. 외부 I/O delay 제약 보완, Vitis 전체 링크, 실제 DDR·보드 간 통신 시험은 남아 있다.

상세 추적은 수신/센서 태스크에서 숫자 이벤트를 대기 없이 복사하고 Console에서 변환한다. PC 출력은 FIFO가 찼을 때 기다리지 않으며 상세 로그 예산은 기본 4096B/s다. 부족하면 로그를 생략하고 health에 기록한다. 초기화/통신/PL 처리 로그와 Vitis Watch의 boot_stage 설명은 [LOGGING.md](LOGGING.md)에 있다. 실물에서 영향 범위를 비교하는 시험은 남아 있다.
