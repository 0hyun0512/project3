# ESP32-C5 Wi-Fi 관찰 펌웨어

담당 박지호. 기준 코드 `CODE/esp32/main/main.c`, `Kconfig.projbuild` (커밋 `4383d21`).

ESP32-C5가 **팀이 허가한 시험 핫스팟 최대 2개**의 Wi-Fi 프레임 **헤더만** 세서, Zybo가 요청할 때마다 핫스팟별 최근 300 ms 통계를 UART로 보냅니다. 판정(HIT)과 시험 시간 전체 누적은 Zybo가 합니다.

- 팀 핫스팟이 아닌 Wi-Fi 프레임은 세지 않고 버립니다.
- 패킷 본문은 저장하지 않습니다.
- MAC 주소는 부팅마다 바뀌는 salt를 넣은 해시 별칭(16진 8자리)으로만 내보냅니다. 원래 MAC은 복원할 수 없습니다.
- 시스템은 "통신 흔적"을 관찰할 뿐, 부정행위 여부나 전송 내용은 판단하지 않습니다.

## 1. 빌드와 설정
```
. ~/esp/esp-idf/export.sh            # ESP-IDF 5.5.2
cd CODE/esp32
idf.py set-target esp32c5            # 처음 한 번만 (다시 하면 sdkconfig 초기화 → SSID 빈칸)
idf.py menuconfig                    # Project 3 RF monitor
idf.py build
idf.py -p <포트> flash monitor       # monitor 종료: Ctrl+]
```
`sdkconfig`는 각자 설정이므로 커밋하지 않습니다(.gitignore).

| menuconfig 항목 | 기본값 | 뜻 |
| --- | --- | --- |
| Authorized 2.4 GHz hotspot channel | 6 | 자동 채널이 꺼졌거나 스캔에서 못 찾았을 때 쓸 채널 (1~13) |
| Authorized test hotspot BSSID | 빈칸 | 옛 방식. 넣으면 핫스팟 1의 BSSID로 고정. 보통 비워 둠 |
| Test hotspot SSID | 빈칸 | 핫스팟 1 이름. 비콘에서 BSSID를 스스로 알아냄 |
| Second test hotspot SSID | 빈칸 | 핫스팟 2 이름 (선택). 핫스팟 1과 같은 채널이어야 함 |
| Auto channel | 켜짐 | 부팅 때 한 번 스캔해 핫스팟 1 채널(없으면 2, 둘 다 없으면 위 채널)로 맞춤 |
| Always listen | 켜짐 | 감시를 항상 켜 두고 'W'에 바로 응답. 끄면 'W' 받은 뒤 300 ms 듣는 옛 방식 |

- 폰 핫스팟을 다시 켜서 BSSID가 바뀌면 다음 비콘에서 자동으로 다시 학습합니다. **채널**이 바뀌었으면 ESP32를 리셋합니다(채널은 부팅 때만 찾음).
- 2.4 GHz 1~13 채널만 봅니다. 아이폰은 "호환성 최대화"를 켜야 2.4 GHz로 켜집니다.
- 폰 핫스팟은 연결된 기기가 없으면 비콘을 줄이거나 멈출 수 있으니, 시연 때는 기기를 하나씩 연결해 둡니다.

## 2. 배선 (Zybo와, 둘 다 3.3 V)
| ESP32-C5 | Zybo | FPGA 핀 | 방향 |
| --- | --- | --- | --- |
| GPIO6 (UART1 TX) | JD2 | T15 | ESP → Zybo |
| GPIO7 (UART1 RX) | JD1 | T14 | Zybo → ESP |
| GND | JD5 또는 JD11 | — | 공통 |

115200 8N1, 흐름 제어 없음. 전원선은 잇지 않고 ESP32는 자기 USB 전원을 씁니다. GPIO6/7의 부팅 스트래핑 여부는 아직 확인 전입니다.

## 3. Zybo → ESP32
| 바이트 | 값 | 뜻 |
| --- | --- | --- |
| 1 | `'W'` (0x57) | Wi-Fi 결과 요청 |
| 2 | 1~255 | 요청 번호 `grant`. ESP32가 그대로 돌려줌 |

두 번째 바이트가 50 ms 안에 안 오면 무시하고, `'W'`가 아닌 바이트는 버립니다.

## 4. ESP32 → Zybo
`'W'` 한 번에 **`packet` 0~8줄 → `ap` 0~2줄 → `rf_done` 1줄**을 보냅니다. 한 줄에 JSON 하나, 끝은 `\n`입니다. 아래 예시의 숫자는 형식 설명용입니다.

### `packet` — 최근 300 ms에 들린 팀 핫스팟 프레임 중 앞의 최대 8개
```json
{"kind":"packet","grant":40,"tx":"616483fb","rx":"2129e631","bssid":"2129e631","rssi":-18,"frame":"데이터","ts":43974}
```
| 필드 | 형식 | 뜻 |
| --- | --- | --- |
| `grant` | 1~255 | 요청 번호 |
| `tx` / `rx` | 16진 8자리 | 보낸/받는 기기 MAC 별칭. 주소 칸이 없는 제어 프레임은 `tx`가 `"00000000"` |
| `bssid` | 16진 8자리 | 프레임이 속한 핫스팟 별칭 (`ap` 줄 `alias`와 같으면 그 핫스팟) |
| `rssi` | dBm | 신호 세기 |
| `frame` | `"관리"`/`"제어"`/`"데이터"` | 프레임 종류 (UTF-8) |
| `ts` | ms | ESP32 부팅 후 시간 |

### `ap` — 설정된 핫스팟마다 1줄
```json
{"kind":"ap","grant":40,"slot":1,"learned":true,"alias":"2129e631","count":212,"data":3,"ba":40,"air_us":5200}
```
| 필드 | 형식 | 뜻 |
| --- | --- | --- |
| `slot` | 1 / 2 | 1 = SSID 1, 2 = SSID 2. 이름은 보내지 않음 |
| `learned` | bool | 그 핫스팟 BSSID를 아는지. `false`면 숫자는 모두 0 |
| `alias` | 16진 8자리 | 핫스팟 BSSID 별칭. 모르면 `"00000000"` |
| `count` | 정수 | 최근 300 ms 동안 그 핫스팟 관련 프레임 수 (관리+제어+데이터). **판정 추천값** |
| `data` | 정수 | 그중 데이터 프레임 수. C5가 고속 데이터를 못 풀어 거의 0 → 판정 비추천 |
| `ba` | 정수 | 그중 Block Ack 수. 다운로드 중 받는 기기가 보내는 응답이라 트래픽이 있을 때만 늘어남. **판정 추천값** |
| `air_us` | µs | 프레임 헤더 Duration 값의 합 = 채널 점유 대략치. 겹쳐 세서 300000을 넘을 수 있음. 상대 비교용 |

### `rf_done` — 항상 마지막 1줄, 필드 순서 고정
```json
{"kind":"rf_done","grant":40,"ok":true,"count":17,"data":0,"dropped":12}
{"kind":"rf_done","grant":40,"ok":false,"count":0,"dropped":0}
```
| 필드 | 형식 | 뜻 |
| --- | --- | --- |
| `ok` | bool | `true` = 핫스팟 하나 이상 BSSID를 알아서 감시함. `false` = 아직 못 찾음 (`data` 필드 없음) |
| `count`, `data` | 정수 | 두 핫스팟 합계 |
| `dropped` | 정수 | 못 보낸 `packet` 수 (대기열 12칸 넘침 + 8줄 초과). `count` 등 집계에는 영향 없음 |

최신 `CODE/zybo/main.c`와 `wifi_trend.c`는 키 순서에 의존하지 않고 `ap` 및 `rf_done`을 해석합니다. 과거 수신 코드와의 호환성을 위해 ESP32의 출력 순서는 유지합니다.

### 화면 전용 줄 (USB 콘솔, Zybo로 안 감)
부팅 때 스캔 결과를 출력합니다.
```json
{"kind":"scan","slot":1,"found":true,"channel":6}
{"kind":"scan","listen":6,"auto":true,"same":true}
```
`listen` = 실제로 듣는 채널, `same:false` = 두 핫스팟 채널이 달라 하나만 들림.
시험용 빌드(컴파일 정의 `P3_SELF_TEST`, Zybo 없이 1초마다 스스로 요청)에서는 `ap`에 `beacon_ago`(마지막 비콘 후 ms), `rf_done`에 `all`(채널의 모든 프레임 수)과 `always`가 추가됩니다.

## 5. 시간
| 값 | 뜻 |
| --- | --- |
| 100 ms × 3 | 늘 듣기 모드의 집계 칸. 'W'를 받으면 끝난 3칸(= 최근 300 ms)을 보냄 |
| 800 ms | Zybo가 `rf_done`을 기다리는 최대 시간 (Zybo 코드) |
| 약 100~150 ms | `packet` 8줄 + `ap` + `rf_done` 전송 시간 [추정, 115200 bps] |

## 6. 실측 (ESP32 단독 시험용 빌드, 1초마다 300 ms 창, 2026-12-06)
**핫스팟 1개, 노트북 파일 다운로드** (조건당 3판 × 20 s)
| 조건 | `count` 창 중앙값 | `data` 창 중앙값 |
| --- | --- | --- |
| idle | 32.5 / 6.5 / 10 | 0 / 1 / 1 |
| download | 230 / 231 / 241.5 | 0 / 0 / 0 |

창 하나 기준 `count ≥ 128`: idle 0/58, download 57/59. 과거 Zybo 기준인 `data ≥ 8`: download 0/59. 임계값은 결과를 보고 고른 값이라 확정 전입니다.

**핫스팟 2개 구분** (조건당 3판 × 25 s)
| 조건 | 핫스팟 2 창 평균 `count` | 핫스팟 2 `ba` 판당 합 | 핫스팟 1 창 평균 `count` |
| --- | --- | --- | --- |
| 둘 다 idle | 6.9 | 1 / 25 / 4 | 23.5 |
| 핫스팟 2 기기 영상 재생 | 26.8 | 172 / 161 / 132 | 16.0 |
| 핫스팟 1 노트북 YouTube | — | — | 23.9 (idle과 구분 안 됨) |

핫스팟 1은 연결된 노트북에 다른 통신이 계속 있었고, YouTube는 몇 초마다 몰아서 받아 300 ms 평균에 잘 드러나지 않았습니다. 300 ms 한 창보다 몇 초 누적한 `count`/`ba`로 보는 것이 안정적입니다. 실제 Zybo 토큰 타이밍에서는 통합 시험에서 다시 확인합니다.
