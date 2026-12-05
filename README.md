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

    idf.py set-target esp32c5
    idf.py menuconfig
    idf.py build
    idf.py -p <포트> flash monitor

**Project 3 RF monitor**에서 팀의 시험 AP BSSID와 2.4 GHz 채널을 설정합니다. 팀의 휴대폰과 시험 AP에서 테스트 파일을 전송해 데이터 프레임 수 변화를 확인합니다. 대시보드는 MAC 주소를 부팅마다 바뀌는 별칭으로 표시합니다. 패킷 본문은 저장하지 않습니다.

### Zybo Z7

1. Vivado와 동일 릴리스의 Vitis, Digilent 보드 파일을 준비합니다. Vivado에서 아래 명령을 실행합니다. Z7-20은 마지막 인자를 20으로 바꿉니다.

       vivado -mode batch -source CODE/zybo/build.tcl -tclargs 10

2. CODE/zybo/build-10/project3.xsa 또는 Z7-20의 XSA를 가져와 Vitis 플랫폼을 생성합니다. Cortex-A9 코어 0의 freertos10_xilinx 도메인, PS UART1 115200, 1 kHz RTOS tick, 소프트웨어 타이머를 설정합니다. BSP heap은 최소 48 KiB로 잡습니다.
3. 앱 프로젝트에 CODE/zybo/main.c를 추가합니다. 파일을 복사한다면 상대 경로 ../common에 radio.h와 protocol.h도 배치합니다. XSA의 비트스트림을 내려보내고 PS 애플리케이션을 JTAG으로 실행합니다. PC가 UART로 S를 보내면 검사가 시작됩니다.

## 토큰 및 데이터 연결

Zybo는 ESP32의 300 ms 감시 구간과 nRF 송수신 구간을 분리합니다. ESP32는 W와 1바이트 번호를 받고, 감시를 끈 뒤 같은 번호의 rf_done을 보냅니다. 종료 응답이 누락되면 Zybo는 nRF를 쉬게 하고 감시 토큰을 다시 요청합니다. STM32는 금속 구동이 끝난 뒤에 코일 ADC를 엽니다. Zybo는 nRF 프레임의 검사·요청 번호가 일치하는 응답만 받습니다. Zybo PL은 8 kHz 샘플의 FIR 대역 통과 및 제곱 에너지를 계산합니다.

측정 진행률은 유효 결과 수 ÷ 목표 6회입니다. 진행률이 부족한 자원에는 토큰을 다시 배정하고, 검사 제한 시간 20초를 넘기면 측정 부족으로 종료합니다. FreeRTOS 우선순위, 큐, SPI 뮤텍스, 카운팅 세마포어, 이벤트 그룹, STM32 ADC DMA 알림, 소프트웨어 타이머를 사용합니다.

PC UART는 한 줄에 JSON 객체 하나를 전송합니다. scan, token, sensor, packet, wifi, debug 이벤트를 지원합니다. 아래는 두 번째 유효 코일 측정에서 신호가 감지된 예입니다.

    {"kind":"sensor","sensor":"coil","valid":true,"hit":true,"n":2,"energy":88490}

센서와 코일 및 Wi-Fi 감지 임계값은 실측으로 보정합니다. 핫스팟에서 받은 관리·제어·데이터 프레임 중 감지에 쓰는 데이터 프레임 수에는 재전송이 포함될 수 있습니다.
