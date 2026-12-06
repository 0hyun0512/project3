# 회로 연결과 핀 매핑

검색봉의 UNO와 STM32는 UART 9600 8N1로 연결합니다. STM32와 Zybo에는 nRF24L01이 각각 하나 필요합니다. Zybo와 ESP32는 3.3 V UART 115200 8N1로 연결하며, 발표 PC에는 Zybo 온보드 USB UART/JTAG를 연결합니다. 유도장 송신과 수신에는 각각 코일과 증폭기가 필요합니다.

```mermaid
flowchart LR
  phone["스마트폰 테스트 톤"] --> amp1["LM386 송신"] --> coil1["송신 코일"]
  coil1 -. 교류 자기장 .-> coil2["수신 코일"]
  coil2 --> amp2["LM386 수신 + 1.65 V 바이어스"] -->|PA0| stm["NUCLEO-F103RB"]
  uno["UNO"] -->|D5| sw["로드 스위치 / MOSFET"] --> mds["MDS-60"]
  mds -->|LED1 광센서 또는 신호 변환 → D2| uno
  uno <-->|D8/D9 ↔ PA9/PA10 · UART 9600| stm
  stm <-->|SPI1| nrf1["검색봉 nRF24L01"]
  nrf1 <-->|2476 MHz| nrf2["본부 nRF24L01"]
  nrf2 <-->|JC1/2/3/4/7| zybo["Zybo Z7 · PS/PL"]
  esp["ESP32-C5"] <-->|GPIO6/7 ↔ JD2/1| zybo
  zybo <-->|USB UART| pc["발표 PC"]
```

## Arduino UNO R3

| UNO 핀 | 연결 | 기능 |
| --- | --- | --- |
| D2 | LED1 광센서 또는 검증된 신호 변환기 출력 | 감지 시 HIGH |
| D5 | 100 Ω 직렬 → MOSFET 게이트 또는 로드 스위치 EN | HIGH에만 구동, 게이트/EN에 10 kΩ 풀다운 |
| D8 RX | STM32 PA9 TX, 필요시 74AHCT1G125 버퍼 | 금속 토큰 명령 |
| D9 TX | 1 kΩ 직렬 → STM32 PA10 RX, 그 점에서 2 kΩ → GND | 5 V UART를 약 3.33 V로 변환 |
| GND | STM32 및 MDS 인터페이스 공통 | 기준 전위 |

보유한 MDS-60 간이형 금속 탐지기 DIY 키트의 사양은 DC 3~5 V, 대기 전류 5 mA 미만, 동작 전류 40 mA 미만, PCB 86 × 61 mm입니다.

- **전원** — 기판의 J1 전원 +/− 표시를 확인한 뒤, 정격 5 V 전원 → 고측 로드 스위치 → MDS-60 VCC로 연결합니다. MDS-60 GND는 UNO GND와 연결합니다. UNO D5는 스위치의 활성 HIGH EN을 제어하며, 센서 전류는 스위치를 통과합니다. 스위치는 5 V 입력과 40 mA 이상의 부하를 지원하고 기동 시 전류 여유가 있는 제품을 사용합니다.
- **감지 입력** — 제품 사진에서 J1 전원 단자, 표시 LED1, SP1 부저를 확인했습니다. 보이는 면에는 별도 OUT 표기가 없습니다. 먼저 금속을 가까이 댔을 때 LED1이 켜지는지 확인합니다.
- **납땜 없이 LED 신호 읽기** — LED1을 향해 포토트랜지스터를 고정하고 검은 튜브로 주변광을 가립니다. NPN 포토트랜지스터의 컬렉터는 UNO 5 V, 이미터는 10 kΩ으로 UNO GND에 연결합니다. 이미터 전압을 비교기 또는 슈미트 트리거에 넣고 최종 출력이 LED 꺼짐에 LOW, 켜짐에 HIGH가 되도록 맞춘 뒤 UNO D2에 연결합니다. LED가 빠르게 깜박이면 비교기 앞에 검파·유지 회로를 두고 D2가 판독 구간에서 안정적으로 유지되는지 확인합니다.
- **기판 신호 직접 측정** — 오실로스코프 기준 접지는 J1의 음극에 연결합니다. LED1의 두 패드를 각각 기준 접지 대비 측정하고, 금속을 가까이 대기 전후에 변하는 패드와 파형을 기록합니다. 멀티미터로도 지속적인 DC 변화는 확인할 수 있습니다. 극성·전압·펄스 여부를 확인한 뒤 필요한 버퍼나 반전·검파를 거쳐 D2가 감지 시 HIGH인 0~5 V 디지털 입력을 받게 합니다. 센서 전원이 꺼졌을 때 신호선 역급전 여부도 확인합니다.
- **안정화 시간** — 코드의 125 ms는 초기값입니다. 실측 후 이 값을 변경하면 STM32 UART·토큰 제한과 Zybo 응답 대기도 함께 확인합니다.

## NUCLEO-F103RB

| STM32 보드 핀 | 연결 | 기능 |
| --- | --- | --- |
| PA0 / A0 | 수신 증폭기 후단 ADC 노드 | ADC1 IN0, TIM3 8 kHz, DMA1 CH1 |
| PA5 / D13 | 검색봉 nRF SCK | SPI1 클록 |
| PA6 / D12 | 검색봉 nRF MISO | SPI1 수신 |
| PA7 / D11 | 검색봉 nRF MOSI | SPI1 송신 |
| PB0 / A3 | 검색봉 nRF CE | 송수신 모드 |
| PB1 / Morpho | 검색봉 nRF CSN | SPI 선택 |
| PA9 / D8 | UNO D8 RX | USART1 TX |
| PA10 / D2 | 변환된 UNO D9 TX | USART1 RX |
| 3V3 / GND | 검색봉 nRF VCC / GND | 모듈 옆 100 nF + 10 µF |
| GND | UNO 및 수신 증폭기 | 공통 기준 |

송신은 스마트폰의 아날로그 오디오 한 채널 → LM386 입력 → DC 차단용 출력 커플링 → 47 Ω 직렬 저항 → 송신 코일입니다. 모듈의 출력 커패시터 유무와 정격을 먼저 확인하세요. 첫 시험은 낮은 출력의 1 kHz 톤으로 진행하고 전류·발열을 확인합니다.

수신은 코일 → AC 결합 → LM386 → 1 µF AC 결합 → 4.7 kΩ 직렬 → PA0입니다. PA0을 10 kΩ 두 개로 3.3 V와 GND 사이에서 1.65 V에 바이어스하고 PA0에서 GND에 10 nF를 연결합니다. 외부 쇼트키 클램프를 쓰고, MCU에 연결하기 전 바이어스와 증폭기 최대 출력에서 ADC 노드가 0~3.3 V 범위인지 오실로스코프로 확인합니다. LM386 전원은 실제 모듈 정격을 따르고 수신 쪽 GND는 NUCLEO와 공유합니다. 코일과 기준 잡음을 실측해 STM32 RMS 및 Zybo FIR 에너지 임계값을 보정합니다.

## ESP32-C5-DevKitC-1 N8R8

| 보드 GPIO | 연결 | 기능 |
| --- | --- | --- |
| GPIO6 TX | Zybo JD2 | UART1 TX |
| GPIO7 RX | Zybo JD1 | UART1 RX |
| GND | Zybo JD5 또는 JD11 | UART 기준 |

ESP32는 자체 USB 전원을 사용하며 Zybo와 전원선은 잇지 않습니다. 둘 다 3.3 V 논리입니다. ESP-IDF 설정에는 팀 시험 핫스팟 이름(SSID)을 입력합니다. 채널은 부팅할 때 스캔해 자동으로 맞추므로, 핫스팟을 다시 켜서 채널이 바뀌었다면 ESP32를 리셋합니다. GPIO6/7이 ESP32-C5의 부팅 스트래핑 핀인지는 아직 확인하지 않았으니, 부팅이 이상하면 Zybo 선을 뽑고 다시 부팅해 봅니다.

## Zybo Z7-10 / Z7-20

아래 JC·JD 핀 매핑은 두 모델에 공통입니다. 비트스트림을 생성할 때는 보드 라벨의 Z7-10 또는 Z7-20 표기를 확인해 Vivado 빌드 인자 10 또는 20을 선택합니다.

| Pmod 물리 번호 | FPGA 패키지 핀 | 연결 |
| --- | --- | --- |
| JC1 | V15 | 본부 nRF SCK |
| JC2 | W15 | 본부 nRF MOSI |
| JC3 | T11 | 본부 nRF MISO |
| JC4 | T10 | 본부 nRF CSN |
| JC7 | W14 | 본부 nRF CE |
| JC5 또는 JC11 | GND | 본부 nRF GND |
| JC6 또는 JC12 | 3.3 V | 본부 nRF VCC |
| JD1 | T14 | ESP32 GPIO7, Zybo TX |
| JD2 | T15 | ESP32 GPIO6, Zybo RX |
| JD5 또는 JD11 | GND | ESP32 GND |
| USB UART/JTAG | PS UART1 MIO 48/49 | 발표 PC |

nRF IRQ는 사용하지 않습니다. nRF 원모듈에 3.3 V를 공급하고 어댑터의 입력 정격은 별도로 확인합니다. PA/LNA형은 모듈 피크 전류를 감당하는 3.3 V 레귤레이터와 공통 GND를 사용합니다. 독립 USB 전원 레일은 서로 연결하지 않습니다.

## 실장 검증 순서

1. 각 보드 전원, 센서 출력 전압, UART 방향·레벨, nRF SPI 레지스터 응답을 확인합니다.
2. 금속 토큰 동안 D5와 MDS 응답을 확인합니다. D5가 LOW인 코일 토큰에서 1 kHz 코일을 가까이 댔을 때만 에너지가 증가하는지 확인합니다.
3. 시험 핫스팟에서 준비한 트래픽(영상 재생 또는 파일 다운로드)으로 화면 2의 Wi-Fi 프레임 수(`count`, `ba`)와 RSSI 변화를 확인합니다. 일반 펜으로 거리와 기준값을 정합니다. 금속 펜촉도 센서에 반응할 수 있습니다.
4. 전원을 끈 뒤 UART 또는 nRF 경로를 하나씩 분리하고, 재기동해 디버그 위치와 측정 부족 표시를 확인합니다.

- [ST NUCLEO-F103RB](https://www.st.com/en/evaluation-tools/nucleo-f103rb.html)
- [Digilent Zybo Z7 XDC](https://github.com/Digilent/digilent-xdc/blob/master/Zybo-Z7-Master.xdc)
- [ESP32-C5-DevKitC-1 하드웨어 가이드](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32c5/esp32-c5-devkitc-1/user_guide.html)
