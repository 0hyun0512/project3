# 수행한 검증 (2026-12-06)

CODE/zybo에 통합한 코드의 검증 기록이다. 실물 보드에는 업로드하지 않았다.

| 항목 | 결과 / 범위 |
|---|---|
| 첨부 filter.v 보존 | 원본과 바이트 단위 동일 |
| Vivado 2026.1 블록 디자인 | 생성·validate_bd_design·HDL wrapper 생성 성공. FCLK0 50MHz 변경 후 재검증 성공 |
| XSIM | 424개 부호 있는 입력, 경곗값, 상승 strobe, held strobe, clear의 정수 기준 모델 비교 통과 |
| 필터 OOC 합성 | xc7z020clg400-1, 112 LUT / 81 FF / 4 DSP. 합성 오류 없음 |
| 초기 100MHz 합성 타이밍 | setup WNS -4.940ns. 이 설정은 채택하지 않음 |
| 채택한 50MHz 합성 타이밍 | setup WNS +5.060ns, hold +0.281ns, failing endpoints 0. 배치·배선 전 추정치 |
| PS 호스트 단위 테스트 | MSVC /W4 /WX: 기존 rf_done, 새 AP/BA/air_us, 키 순서/공백, 잘못된 필드·ID·정수 범위·중복 키·JSON 절단, 기준값/연속 증가/주기/누락/분 인덱스 검증 통과 |
| PS 전체 C 구문/API | Clang ARM Cortex-A9 타깃, 설치된 Xilinx/FreeRTOS 실제 헤더로 -Wall -Wextra -Werror 통과. xparameters/FreeRTOSConfig는 테스트용 설정이며 링크/실제 BSP 검증 아님 |
| Vitis 실제 BSP 생성·앱 링크 | 미수행. 생성된 최종 XSA 및 보드용 BSP로 학교에서 수행 필요 |
| 전체 설계 비트스트림/XSA | Vivado 2026.1 Z7-20 전체 합성·배치배선·비트스트림 및 project3.xsa 생성 성공. 내부 제약 경로 setup WNS +3.026ns, hold +0.027ns, failing endpoints 0 |
| 실물 UART/nRF/코일/DDR 장시간 시험 | 미수행 |

## 남아 있는 하드웨어 경고

Digilent 보드 프리셋 적용 시 PS DDR의 DQS_TO_CLK_DELAY 값 -0.050/-0.044/-0.035/-0.100에 대해 Vivado가 PSU-1~4 Critical Warning을 출력했다. 프리셋 값을 임의로 0으로 덮어쓰지 않았다. 실제 보드 리비전/DDR 설정을 확인하고 DDR 메모리 시험이 필요하다.

OOC 타이밍은 HD.CLK_SRC 미지정에 대한 일반 경고가 있다. 최종 배치배선 타이밍/DRC가 배포 기준이다. 테스트를 위해 프로젝트를 새 batch 세션에서 열 때 캐시 보드 경로가 없어 board part 속성이 해제되는 경고도 관측됐다. 전달 스크립트의 board.repoPaths 등록을 먼저 수행하거나 동일한 Board Store 저장소를 등록한 GUI에서 열어야 한다.

## 검증 파일

`validation/filter_timing_50mhz.rpt`, `validation/filter_utilization.rpt`에 실제 리포트를 포함했다.

참조 GitHub blob:

- ESP32: 283cbeaa9e95250397a10bd8f4fbd08a68a0fdef (AP별 JSON, BA, Duration 합계)
- STM32: cec4c0a62b5c595f086027a6a4032afac973c924 (부호 ADC 및 pick_sensor 승인 규칙)
- 기존 Zybo build.tcl: 25ce1a9a5abdf38aeb170375ccea8e1e891c5a87
- common/protocol.h: a4a4d7062b505f6406de65c14fc4e5eaf47077fe

## 재검증 예시

- Windows Developer Command Prompt, tests 폴더: `cl /nologo /W4 /WX /std:c11 /I.. test_wifi_trend.c ../wifi_trend.c /Fe:test_wifi_trend.exe`, 이어서 실행.
- `python test_filter.py tb_filter.v` → `xvlog ../filter.v tb_filter.v` → `xelab tb_filter -s filter_test` → `xsim filter_test -runall`.
- `vivado -mode batch -source synth_filter.tcl` (tests 폴더 기준).
- `python check_ps_syntax.py C:/Temp/examshield_syntax` (로컬 설치 경로 의존. 테스트 설정을 실제 BSP에 복사하지 말 것).

통합 변경: PS 및 하드웨어 파일은 CODE/zybo, 공통 헤더는 CODE/common을 사용한다. build.tcl의 기본 동작은 전체 빌드이며 design 인자는 블록 생성 및 검증만 수행한다.

통합 경로에서 PS ARM 구문/API 검사와 AP JSON·추세 호스트 테스트를 다시 실행해 통과했다. 필터와 핀 배정은 변경하지 않았다. 최종 Vitis 링크 및 실물 시험은 여전히 미수행이다.

전체 구현의 timing_summary에는 no_input_delay 2개와 no_output_delay 5개가 남아 있다. UART/nRF 외부 인터페이스의 지연 조건이 완전히 기술된 것은 아니므로 내부 타이밍 통과를 보드 간 타이밍 보증으로 해석하지 않는다. validation/system_timing_50mhz.rpt 및 system_utilization.rpt에 실제 전체 구현 보고서를 포함했다.

## 상세 로그 변경 검증

- ARM Cortex-A9 구문/API 검사에 debug_log.c를 포함하여 통과했다.
- MSVC /W4 /WX의 debug formatter/transport 테스트 통과: token bucket 과부하/시각 wrap, TX FIFO full에서 즉시 복귀, 1~767바이트 기록의 분할·줄바꿈 보존, 원문 escape, 잘못된 UART 바이트, 출력 길이 제한.
- 별도 Python JSON 파서로 모든 이벤트 JSONL, STM 부호 샘플과 PL 에너지 벡터를 검증했다.
- 기존 Wi-Fi JSON/기준값/주기/누락/분 인덱스 테스트도 재실행해 통과했다.
- 상세 로그는 Queue 대기 없이 고정 크기 이벤트로 캡처한다. ISR에서 출력/포맷을 하지 않는다. Console은 FIFO에 공간이 있을 때 최대 16바이트/tick만 쓴다. 새 상세 로그는 평균 4096B/s + 4096바이트 burst로 제한한다.
- 핀, ESP/STM 규격, PL RTL/Tcl은 바꾸지 않아 비트스트림 재생성은 불필요하다. Vitis에는 debug_log.c/h를 추가하고 다시 빌드해야 한다.
- 실제 보드에서 Q/V/R별 UART 오류·버퍼 넘침·보고 누락·응답 시간과 스택 여유를 비교하는 시험은 미수행이다. 메모리 복사/스케줄링 비용까지 0이라고 보장하지 않는다.

재실행: Developer Command Prompt에서 tests 폴더 기준 `cl /nologo /W4 /WX /std:c11 /I.. /Fo.build\ test_debug_log.c ../debug_log.c /Fe:.build\test_debug_log.exe` 후 `.build\test_debug_log.exe > .build\debug.jsonl`, `python check_debug_json.py .build/debug.jsonl`.

추가: double/sqrt/실수 printf를 사용하는 분석 태스크는 ARM CA9의 portTASK_USES_FLOATING_POINT()로 FPU 문맥 보존을 요청한다. TRACE 원문은 길이 초과 여부(truncated)와 byte escape 인코딩을 명시한다.
