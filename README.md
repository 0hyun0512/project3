# 시험장 보조 탐지 시스템

금속, 유도형 이어폰 시연 코일의 교류 자기장, 시험용 Wi-Fi 핫스팟 활동을 수집합니다. 감독관이 좌석을 선택하면 관측 결과가 발표용 시험장 화면에 표시됩니다. 감지 표시가 뜨면 현장에서 확인합니다. 시스템이 측정하는 것은 신호와 통신량이며 부정행위 여부나 전송 내용은 판단할 수 없습니다.

| 위치 | 내용 |
| --- | --- |
| [CIRCUIT](CIRCUIT/README.md) | 4개 보드 핀과 회로, 전압과 센서 검증 |
| [CODE](CODE) | UNO, STM32, ESP32-C5, Zybo PS/PL 소스 |
| [DASHBOARD](DASHBOARD/index.html) | 시험장, Wi-Fi·FreeRTOS, 보드별 디버그 HTML |

## 발표 및 개발

    python3 -m http.server 3000 --directory DASHBOARD

발표 PC에서 위 명령을 실행하고 데스크톱 Chrome 또는 Edge로 localhost:3000을 엽니다. HTML 파일을 직접 열어 시뮬레이션할 수도 있습니다. **시험장**에서 좌석과 시연 상황을 고르고 **검사 시작**을 누릅니다. 일반 펜 기준, 금속, 유도 코일, 핫스팟, 측정 부족을 재현합니다. 장비 시연은 **Zybo 연결**에서 PC의 USB UART를 선택합니다. 각각의 검사는 좌석 하나에 대응합니다.

**Wi-Fi · FreeRTOS** 화면에는 토큰, 측정 진행률, 프레임 헤더와 RSSI가 있습니다. **디버그** 화면에는 MDS 응답, ADC/DMA, nRF 레지스터·응답 타임아웃, ESP32 UART와 토큰 이벤트가 보드별로 표시됩니다.

## 펌웨어 빌드

### UNO 및 NUCLEO-F103RB

    arduino-cli core install arduino:avr
    arduino-cli lib install 'FreeRTOS'
    arduino-cli core install STMicroelectronics:stm32 --additional-urls https://github.com/stm32duino/BoardManagerFiles/raw/main/package_stmicroelectronics_index.json
    arduino-cli lib install 'STM32duino FreeRTOS'
    CODE/arduino-build.sh uno
    CODE/arduino-build.sh stm32

UNO는 Arduino IDE 또는 arduino-cli upload -p <포트> --fqbn arduino:avr:uno CODE/uno 로 올립니다. STM32는 stm32-build에 생성된 BIN/HEX를 ST-LINK와 STM32CubeProgrammer로 플래시합니다. UNO는 AVR UNO R3 기준입니다. STM32의 DMA1 CH1과 TIM3은 스케치가 전용으로 사용합니다.

### ESP32-C5

ESP-IDF 5.5.2의 C5 툴체인을 활성화한 뒤 CODE/esp32에서 실행합니다.

    idf.py set-target esp32c5    # 처음 한 번만. 다시 실행하면 sdkconfig가 초기화되어 SSID가 빈칸이 됩니다
    idf.py menuconfig
    idf.py build
    idf.py -p <포트> flash monitor

**Project 3 RF monitor**에서 팀 시험 핫스팟 이름(SSID 1, 선택으로 SSID 2)을 입력합니다. ESP32는 그 이름의 비콘에서 BSSID를 스스로 알아내므로, 폰 핫스팟을 다시 켜서 BSSID가 바뀌어도 설정을 고칠 필요가 없습니다. 부팅할 때 한 번 스캔해 핫스팟 1의 2.4 GHz 채널로 맞추며(Auto channel), 두 핫스팟은 같은 채널이어야 합니다. 감시는 항상 켜져 있고(Always listen), Zybo가 요청하면 최근 300 ms 통계를 바로 보냅니다. 통신량 지표는 핫스팟별 프레임 수 `count`와 Block Ack 수 `ba`입니다. ESP32-C5는 안테나가 하나라 고속 데이터 프레임은 거의 해독하지 못하므로 `data`는 판정에 쓰지 않는 것을 권장합니다. 팀 핫스팟 외의 Wi-Fi는 버리고, MAC 주소는 부팅마다 바뀌는 별칭으로만 내보내며, 패킷 본문은 저장하지 않습니다. UART 형식과 필드 설명은 [CODE/esp32/README.md](CODE/esp32/README.md)에 있습니다.

### Zybo Z7

Zybo 코드는 **[CODE/zybo](CODE/zybo/README.md)** 한 곳만 사용합니다. main.c는 시험 전체 Wi-Fi 분석 버전으로 교체했고, build.tcl도 그 코드에 맞는 UART 인터럽트 및 PL 50MHz 설정으로 갱신했습니다. 기존 필터/물리 핀 배정은 유지합니다.

    vivado -mode batch -source CODE/zybo/build.tcl -tclargs 20

Z7-10은 10을 사용합니다. 결과 XSA는 CODE/zybo/build-20/project3.xsa입니다. 이전 XSA에는 UART IRQ 연결이 없어 사용할 수 없습니다. 새 XSA로 Vitis 플랫폼을 다시 생성하거나 갱신해야 합니다.

Vitis에는 main.c 하나만이 아니라 wifi_trend.c/.h, debug_log.c/.h, app_config.h 및 CODE/common 헤더도 포함합니다. FreeRTOS tick 1kHz, heap 최소 256KiB, 수학 라이브러리 m, DDR 배치 등 전체 설정은 [Zybo 안내](CODE/zybo/README.md)에 있습니다.

## 현재 데이터 흐름과 운용

- ESP32는 연속 관측하고 Zybo 요청에 최근 약 300ms의 packet/ap/rf_done JSON을 응답합니다.
- PS는 AP별 기준 대비 변화, 후보 주기, 분별 통계를 기록합니다. channel/bytes 등 미제공 값은 null/TODO입니다.
- STM32/UNO는 기존 nRF 프로토콜과 금속/코일 선택 규칙을 유지합니다. PL은 3개 병렬 FIR 및 게이트 에너지를 계산합니다.
- PC UART 115200 8N1에서 S=시험 시작, E=종료 및 요약, D=종료 후 요약 재출력입니다. 기본 시험 시간은 120분입니다.
- 새 PS의 출력은 ready/exam/wifi_trend/wifi_minute/exam_summary/sensor/debug입니다. 기존 DASHBOARD는 이전 20초 scan/token/wifi 형식용이므로 새 이벤트의 화면 연동은 별도로 필요합니다. 현재 검증은 시리얼 터미널에서 수행합니다.
- 연속 ESP 관측과 nRF의 동시 사용은 RF 간섭 시험이 필요합니다. rf_done을 수신 중단 신호로 해석하지 않습니다.

## 검증 상태

[검증 기록](CODE/zybo/VALIDATION.md)에 필터 XSIM 424입력, PS 파서/분석 테스트, ARM 구문 검사, 블록 연결 및 50MHz 필터 OOC 합성 타이밍 결과를 기록했습니다. 전체 Z7-20 배치배선·비트스트림·XSA 생성도 통과했습니다. 실제 Vitis BSP/앱 링크, 외부 I/O 지연 조건 보완 및 실물 통합 검증은 남아 있습니다. 보드 프리셋 DDR 경고도 기록했습니다.

UART 상세 로그를 보려면 기본 V, 원문 포함 R, 추가 추적 끄기 Q를 사용합니다. 부팅/ESP/STM/PL 로그와 비차단 출력 정책은 [CODE/zybo/LOGGING.md](CODE/zybo/LOGGING.md)에 있습니다.
