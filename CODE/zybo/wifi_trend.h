#ifndef WIFI_TREND_H
#define WIFI_TREND_H
#include <stdbool.h>
#include <stdint.h>
#include "app_config.h"
typedef struct {
    uint32_t exam_id, elapsed_ms, request_ms, roundtrip_ms;
    uint32_t count, data, dropped;
    uint32_t ba, duration_sum_us;
    uint8_t grant;
    bool valid;
} WifiReport;
typedef struct {
    bool present, learned;
    uint8_t slot;
    uint32_t alias, count, data, ba, duration_sum_us;
} ApSnapshot;
typedef struct {
    uint32_t reports, valid_reports, min_count, max_count;
    uint64_t snapshot_count_sum, snapshot_data_sum, reported_dropped_sum;
    uint64_t snapshot_ba_sum, snapshot_duration_sum_us;
} MinuteStats;
typedef struct {
    uint32_t exam_id, reports, valid_reports, invalid_reports;
    uint32_t baseline_n, high_run, history_n, history_head;
    uint32_t last_valid_ms;
    double baseline_mean, baseline_m2;
    double history[TREND_HISTORY];
    uint32_t times[TREND_HISTORY];
    MinuteStats minutes[TREND_MINUTES];
} WifiTrend;
typedef struct {
    double baseline, delta, period_ms, correlation;
    bool baseline_ready, unusual_activity, period_valid;
} TrendResult;
/* 1 = parsed rf_done, 0 = valid other flat JSON record, -1 = invalid/missing fields.
 * r's PS timestamps and exam_id are preserved; parse never invents ESP window times.
 */
int wifi_parse_report(const char *line, uint8_t grant, WifiReport *r);
/* 1 = parsed ap record, 0 = other record, -1 = invalid. air_us is a Duration-field sum,
 * NOT measured airtime, throughput, or channel utilization. */
int wifi_parse_ap(const char *line, uint8_t grant, ApSnapshot *ap);
void wifi_trend_reset(WifiTrend *t, uint32_t exam_id);
TrendResult wifi_trend_add(WifiTrend *t, const WifiReport *r);
#endif
