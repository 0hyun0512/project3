#ifndef APP_CONFIG_H
#define APP_CONFIG_H
#include <stdint.h>
#define RADIO_IO_BASE 0x41200000u
#define FILTER_IO_BASE 0x41210000u
#define ESP_UART_BASE 0x40600000u
#define PC_UART_BASE 0xE0001000u
/* IRQ_F2P[0] -> GIC SPI 61, as wired by build.tcl. */
#define ESP_UART_IRQ_ID 61u
#define GIC_DISTRIBUTOR_BASE 0xF8F01000u
#define WIFI_POLL_MS 300u
#define WIFI_TIMEOUT_MS 800u
#define EXAM_DURATION_MS (120u * 60u * 1000u)
#define TREND_MINUTES 240u
#define TREND_HISTORY 128u
#define BASELINE_SAMPLES 30u
#define ALERT_MIN_INCREASE 10.0
#define ALERT_SIGMA 3.0
#define ALERT_CONSECUTIVE 3u
#define COIL_PERIOD_MS 1000u
#define COIL_ENERGY_THRESHOLD 15000u /* 12/9: lowered from 57600; idle (no coil) reached 51142 by single-sample spikes, >=15000 in 5 of 743 idle runs */
#define DEBUG_DEFAULT_LEVEL 1u /* Q=0 off, V=1 flow/values, R=2 raw ESP/PL details */
#define DEBUG_QUEUE_LENGTH 48u
#define DEBUG_BYTES_PER_SECOND 4096u /* debug only; functional result JSON has priority */
#define PC_TX_BYTES_PER_TICK 16u /* FIFO writes only, no busy-wait in a running task */
#define DEBUG_HEALTH_MS 5000u
/* D-009/D-010 AP slot and alias are parsed from the current 'ap' records.
 * TODO: add reported channel/boot identity; do not infer channel from packet samples.
 * TODO: window_seq/start_ms/end_ms/bytes/boot_id are not in the current rf_done protocol.
 */
#endif
