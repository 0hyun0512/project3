# Zybo Z7-20 · Vivado/SDK 2017.4 실행 폴더

`CODE/zybo`(Vivado/Vitis 2019.2 이상, FreeRTOS 10용)를 **Vivado/SDK 2017.4 + FreeRTOS 9 BSP(freertos901_xilinx)** 에서
빌드하고 실제 보드(Zybo Z7-20)에서 실행되도록 옮긴 폴더다. 2026-12-06 실보드에서 동작을 확인했다.

## 폴더 위치
반드시 `CODE/zybo_2017_4/`에 둔다. `sdk_build.tcl`이 `../common/*.h`(radio.h, protocol.h)를 가져다 쓴다.

## 파일

| 파일 | 내용 |
|---|---|
| main.c | `CODE/zybo/main.c`(커밋 358871d)의 2017.4 이식본. 아래 "바뀐 점" 참고 |
| app_config.h, debug_log.c/.h, wifi_trend.c/.h, filter.v, pins.xdc, LOGGING.md | `CODE/zybo`(358871d)와 동일 |
| build_2017.tcl | Vivado 2017.4 블록 디자인 + 비트스트림 + HDF. DDR 16비트, ESP UART 인터럽트(IRQ_F2P[0] = GIC 61) |
| sdk_build.tcl | xsct: BSP(freertos901_xilinx, tick 1000 Hz, heap 256 KB) + 앱 빌드, libm, newlib heap 256 KB/stack 64 KB |
| program_zybo.tcl | JTAG: 리셋 → 비트스트림 → ps7_init → DDR 검사 → ELF 실행 → 상태 확인 |
| run_all_20.bat | 전체: Vivado → SDK → 보드 실행 → 시리얼 확인 (약 7분) |
| run_sw_20.bat | 하드웨어 변경 없을 때: SDK → 보드 실행 → 시리얼 확인 (약 2분) |
| run_program_zybo.bat | 이미 빌드된 것을 보드에 올리기만 (전원 껐다 켠 뒤, 약 30초) |
| run_serial_live.bat / serial_live.ps1 | PC 시리얼(COM11) 실시간 보기 + 명령 키(S/E/D/V/R/Q), logs\에 원본 저장 |
| run_serial_test.bat / serial_test.ps1 | 'S'를 보내고 30초 응답을 serial_test.log에 저장 |
| run_pl_selftest.bat / pl_selftest.tcl | PL 자체 검사: FIR 필터(3대역+게이트) 기대값 비교, JD1-JD2·JC 루프백 |
| exam_dashboard.html | 새 펌웨어용 웹 대시보드(Web Serial, Chrome/Edge). 시험·센서·Wi-Fi 추세·통신 상태 |

## 준비
1. Vivado 2017.4 + Xilinx SDK 2017.4
2. Digilent 보드 파일(zybo-z7-20)을 Vivado 2017.4의 `data/boards/board_files`에 설치
3. **.bat 안의 설치 경로**(`C:\Users\oyb03\Vivado\2017.4`, `C:\Users\oyb03\SDK\2017.4`)를 자기 PC 경로로 바꾼다
4. Zybo: JP5 = JTAG, PROG/UART USB 연결, 전원 ON

## 실행
- 처음 또는 하드웨어(build_2017.tcl, filter.v, pins.xdc) 변경 후: `run_all_20.bat`
- 소프트웨어만 바꿨을 때: `run_sw_20.bat`
- 보드 전원을 껐다 켰을 때(JTAG 방식이라 프로그램이 지워짐): `run_program_zybo.bat`
- 보기: `run_serial_live.bat` 또는 `exam_dashboard.html` (COM11은 한 프로그램만 열 수 있다)

## 웹 UI 통합 의심 점수

`exam_dashboard.html` 상단 왼쪽에 큰 규칙 기반 통합 점수를 표시하고, 오른쪽에는 작은 시험 타이머를 배치한다. 작은 화면에서는 점수와 타이머가 위아래로 배치된다. HTML만 새로 열면 되며 FPGA/펌웨어 재빌드나 추가 시리얼 명령은 필요 없다.

- 최근 30초 안에서 센서별 최신 6개 유효 판정의 감지 비율을 사용한다.
- 점수(0~100) = 금속 감지 비율 × 20 + 코일 감지 비율 × 40 + Wi-Fi 이상 활동 비율 × 40.
- Wi-Fi는 `wifi_trend`의 `slot:0`, `valid:true`, `ready:true`인 `unusual_activity`만 반영한다. AP별 보고는 합계와 중복 집계하지 않는다. 단순 Wi-Fi 존재·원시 패킷 수를 바로 점수화하지 않는다.
- 센서별 최소 3개의 유효 판정이 필요하다. 최신 보고가 무효이거나 10초 넘게 없거나 연결이 끊기면 숫자 대신 판단 대기를 표시한다. 새 연결·보드 재부팅·새 시험은 점수를 초기화하고, 시험 종료 시에는 당시 점수를 고정한다.
- 제목을 누르면 센서별 감지 횟수와 기여 점수를 볼 수 있다. 가중치는 금속 존재만으로 높은 점수가 나오지 않게 정한 시연용 초기값이다. 검증·보정된 확률이 아니며, 서로 다른 센서가 같은 기기를 관측했다는 의미도 아니다.
- 검사: `node CODE/zybo_2017_4/tests/test_dashboard_fusion.cjs`. Node.js만 필요하다.

## CODE/zybo와 바뀐 점
**main.c** — FreeRTOS 9에 없는 API만 바꿨고, 동작·출력 JSON은 같다.
- StreamBuffer(ESP UART 수신) → 같은 깊이(8192)의 바이트 큐
- xStreamBufferBytesAvailable → uxQueueMessagesWaiting
- xPortInstallInterruptHandler / vPortEnableInterrupt / XScuGic_SetPriTrigTypeByDistAddr
  → FreeRTOS 9 포트의 GIC 인스턴스(xInterruptController)에 XScuGic_Connect / SetPriorityTriggerType(0xF0, 상승 에지) / Enable
- 모든 태스크에서 portTASK_USES_FLOATING_POINT() 호출. 이 BSP는 configUSE_TASK_FPU_SUPPORT = 1이라 태스크에 FPU 문맥이 기본으로 없다.

**DDR 16비트** — 이 보드는 JTAG 메모리 시험에서 DDR 바이트 레인 3(DQ[31:24])의 값이 깨졌다
(위 8비트만 틀리고 아래 24비트는 정상, ELF 되읽기 46워드 중 35워드 오류). 그래서 `PCW_UIPARAM_DDR_BUS_WIDTH = 16 Bit`로 레인 0·1만 쓴다(512 MB).
원인(보드 불량/설정)은 미확인. **이 보드에 올리는 빌드는 어떤 스크립트든 16비트 설정이 필요하다.** `CODE/zybo/build.tcl`에는 없다.

## 실보드 확인 결과 (2026-12-06 18:32, 30초)
- SDK 빌드·링크 성공, DDR 검사 통과, FreeRTOS 정상
- STM32 ↔ nRF: 요청 30회 중 응답 24회(6회 550 ms 초과), PL 코일 필터 동작(평균 에너지 49~3098, 임계 57600)
- ESP32 ↔ JD UART(인터럽트): 30초 5346 B 수신, UART 오류·넘침 0. 단 ESP32가 핫스팟을 아직 못 찾아 `ok:false`(reason 8)
- 실행에서 interrupt ID 61은 생성된 xparameters.h(`XPAR_FABRIC_ESP_UART_INTERRUPT_INTR 61U`)로 확인

## 동기화
`CODE/zybo`의 공통 파일이 바뀌면 이 폴더에도 복사한다. `CODE/zybo/main.c`가 바뀌면 위 "바뀐 점"을 다시 적용해야 한다.
