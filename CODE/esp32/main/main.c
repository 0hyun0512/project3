#include <stdbool.h>
#include <stdlib.h>
#include "esp_netif.h"
#include <stdio.h>
#include <string.h>
#include "driver/uart.h"
#include "esp_event.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs_flash.h"

enum { WINDOW_MS = 300, BUCKET_MS = 100, BUCKETS = WINDOW_MS / BUCKET_MS, CAPACITY = 12, MAX_REPORTS = 8, HOTSPOTS = 3, UART_AP_LINES = 2 };

/* jiho 12/6 D-008: always-listen mode (menuconfig PROJECT3_ALWAYS_LISTEN, default y).
 * Promiscuous stays on; counters live in 100 ms buckets. On 'W'+grant the ESP replies at once with
 * the last 3 completed buckets (= last 300 ms). rf_done format is unchanged, so Zybo needs no change.
 * Off: the original behaviour (listen 300 ms only after 'W').
 * jiho 12/6 D-009: up to 2 team hotspots (PROJECT3_TEST_SSID, PROJECT3_TEST_SSID2), each BSSID learned
 * from its beacon. rf_done = both together; one {"kind":"ap",...} line per configured hotspot before it.
 * P3_SELF_TEST (defined only by work/tests/esp32_window): no Zybo, a fake 'W' every 1 s, output to USB console. */
#ifdef CONFIG_PROJECT3_ALWAYS_LISTEN
#define ALWAYS 1
#else
#define ALWAYS 0
#endif
/* jiho 12/6 D-010: ap lines also carry ba (Block Ack frames = download replies, decodable on 1x1 C5)
 * and air_us (sum of the 802.11 Duration field of matched frames = rough airtime estimate, overlaps possible).
 * PROJECT3_AUTO_CHANNEL (default y): one Wi-Fi scan at boot, tune to hotspot 1's channel (else 2's, else menuconfig). */
#ifndef CONFIG_PROJECT3_TEST_SSID2
#define CONFIG_PROJECT3_TEST_SSID2 ""
#endif
/* jiho 12/11 D-011: optional 3rd hotspot (PROJECT3_TEST_SSID3). Counted in rf_done and packet lines like the others.
 * Its ap line (slot 3) goes to the USB console only: Zybo wifi_parse_ap() accepts slot 1..2 and would mark the
 * whole report invalid on slot 3. Raise UART_AP_LINES to 3 once the Zybo side accepts slot 3. */
#ifndef CONFIG_PROJECT3_TEST_SSID3
#define CONFIG_PROJECT3_TEST_SSID3 ""
#endif
typedef struct {
    uint32_t timestamp;
    uint32_t tx, rx, bssid;
    int8_t rssi;
    uint8_t type;
} Header;

typedef struct {
    const char *ssid;      // from menuconfig, never sent out
    bool learned;          // BSSID known
    uint8_t bssid[6];
    unsigned count[BUCKETS + 1], data[BUCKETS + 1], ba[BUCKETS + 1];
    uint32_t air[BUCKETS + 1];   // sum of Duration fields, us
    uint32_t last_beacon_ms; // time of the last beacon with this SSID (test print only)
} Hotspot;

static QueueHandle_t queue;
static SemaphoreHandle_t permits;
static Hotspot hotspots[HOTSPOTS] = {
    { .ssid = CONFIG_PROJECT3_TEST_SSID },
    { .ssid = CONFIG_PROJECT3_TEST_SSID2 },
    { .ssid = CONFIG_PROJECT3_TEST_SSID3 },
};
static uint32_t salt;
static portMUX_TYPE statistics_lock = portMUX_INITIALIZER_UNLOCKED;
static unsigned observed[BUCKETS + 1], data_frames[BUCKETS + 1], dropped[BUCKETS + 1];
static unsigned slot; // bucket being filled now
#ifdef P3_SELF_TEST
static unsigned all_frames[BUCKETS + 1]; // test only: every frame on the channel, before the filter
#endif
static bool accepting;

static uint32_t alias(const uint8_t *mac) {
    if (!mac) return 0;
    uint32_t hash = salt;
    for (unsigned i = 0; i < 6; ++i) hash = (hash ^ mac[i]) * 16777619u;
    return hash ? hash : 1;
}

/* Index of the learned team hotspot whose BSSID equals mac, or -1. */
static int match_hotspot(const uint8_t *mac) {
    if (!mac) return -1;
    for (int h = 0; h < HOTSPOTS; ++h)
        if (hotspots[h].learned && !memcmp(mac, hotspots[h].bssid, 6)) return h;
    return -1;
}

static void on_packet(void *data, wifi_promiscuous_pkt_type_t kind) {
    const wifi_promiscuous_pkt_t *pkt = data;
    const uint8_t *frame = pkt->payload;
    const unsigned len = pkt->rx_ctrl.sig_len;
    const uint8_t *tx = NULL, *rx = NULL, *bssid = NULL;
    int h = -1;
#ifdef P3_SELF_TEST
    portENTER_CRITICAL(&statistics_lock);
    if (accepting) ++all_frames[slot];
    portEXIT_CRITICAL(&statistics_lock);
#endif
    if (len < 14) return;
    switch (kind) {
        case WIFI_PKT_MGMT:
            if (len < 28) return;
            rx = frame + 4; tx = frame + 10; bssid = frame + 16;
            // Beacon (0x80): 24 B header + 12 B fixed fields, then IE tag 0 (SSID) at offset 36.
            if (frame[0] == 0x80 && len >= 38 && frame[36] == 0 && len >= 38u + frame[37]) {
                const unsigned n = frame[37];
                for (int i = 0; i < HOTSPOTS; ++i) {
                    Hotspot *hs = &hotspots[i];
                    // Re-learn on every beacon: a phone hotspot gets a new random BSSID each time it is toggled.
                    if (!hs->ssid[0] || n != strlen(hs->ssid) || memcmp(frame + 38, hs->ssid, n)) continue;
                    portENTER_CRITICAL(&statistics_lock);
                    memcpy(hs->bssid, bssid, 6);
                    hs->learned = true;
                    hs->last_beacon_ms = (uint32_t)(esp_timer_get_time() / 1000);
                    portEXIT_CRITICAL(&statistics_lock);
                }
            }
            h = match_hotspot(bssid);
            break;
        case WIFI_PKT_DATA:
            if (len < 28 || (frame[1] & 3) == 3) return;
            rx = frame + 4; tx = frame + 10;
            bssid = (frame[1] & 1) ? rx : (frame[1] & 2) ? tx : frame + 16;
            h = match_hotspot(bssid);
            break;
        case WIFI_PKT_CTRL: {
            unsigned subtype = frame[0] >> 4;
            if (subtype != 8 && subtype != 9 && subtype != 10 && subtype != 11 &&
                subtype != 12 && subtype != 13) return;
            rx = frame + 4;
            if (len >= 20 && subtype != 12 && subtype != 13) tx = frame + 10;
            h = match_hotspot(rx);       // Associated by RA/TA match; not a BSSID field.
            if (h < 0) h = match_hotspot(tx);
            if (h >= 0) bssid = hotspots[h].bssid;
            break;
        }
        default:
            return;
    }
    if (h < 0) return;
    portENTER_CRITICAL(&statistics_lock);
    if (accepting) {
        ++observed[slot];
        ++hotspots[h].count[slot];
        if (kind == WIFI_PKT_DATA) { ++data_frames[slot]; ++hotspots[h].data[slot]; }
        if (kind == WIFI_PKT_CTRL && (frame[0] >> 4) == 9) ++hotspots[h].ba[slot];
        const unsigned duration = frame[2] | (frame[3] << 8);
        if (!(duration & 0x8000)) hotspots[h].air[slot] += duration; // bit 15 set = AID, not a time
        Header header = {
            .timestamp = (uint32_t)(esp_timer_get_time() / 1000),
            .tx = alias(tx), .rx = alias(rx), .bssid = alias(bssid),
            .rssi = pkt->rx_ctrl.rssi,
            .type = (uint8_t)kind
        };
        if (xSemaphoreTake(permits, 0) == pdTRUE) {
            if (xQueueSend(queue, &header, 0) != pdTRUE) {
                xSemaphoreGive(permits);
                ++dropped[slot];
            }
        } else ++dropped[slot];
    }
    portEXIT_CRITICAL(&statistics_lock);
}

static void send_line(const char *line) {
#ifdef P3_SELF_TEST
    fputs(line, stdout);
#else
    uart_write_bytes(UART_NUM_1, line, strlen(line));
#endif
}

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static void clear_bucket(unsigned b) {
    observed[b] = data_frames[b] = dropped[b] = 0;
#ifdef P3_SELF_TEST
    all_frames[b] = 0;
#endif
    for (int h = 0; h < HOTSPOTS; ++h) hotspots[h].count[b] = hotspots[h].data[b] = hotspots[h].ba[b] = hotspots[h].air[b] = 0;
}

/* Always-listen: start a new 100 ms bucket and throw away queued headers older than the window. */
static void rotate(void) {
    portENTER_CRITICAL(&statistics_lock);
    slot = (slot + 1) % (BUCKETS + 1);
    clear_bucket(slot);
    portEXIT_CRITICAL(&statistics_lock);
    Header old;
    const uint32_t now = now_ms();
    while (xQueuePeek(queue, &old, 0) == pdTRUE && now - old.timestamp > WINDOW_MS + BUCKET_MS) {
        if (xQueueReceive(queue, &old, 0) == pdTRUE) xSemaphoreGive(permits);
    }
}

static void monitor(void *unused) {
    (void)unused;
    char line[192];
    unsigned session = 0, granted = 0;
    // A fixed BSSID in menuconfig (old way) applies to hotspot 1 only.
    int loaded = sscanf(CONFIG_PROJECT3_TEST_BSSID, "%2hhx:%2hhx:%2hhx:%2hhx:%2hhx:%2hhx",
                        &hotspots[0].bssid[0], &hotspots[0].bssid[1], &hotspots[0].bssid[2],
                        &hotspots[0].bssid[3], &hotspots[0].bssid[4], &hotspots[0].bssid[5]);
    if (loaded == 6) hotspots[0].learned = true;
    const bool configured = loaded == 6 || hotspots[0].ssid[0] || hotspots[1].ssid[0] || hotspots[2].ssid[0];
    if (ALWAYS && configured) {
        portENTER_CRITICAL(&statistics_lock);
        accepting = true;
        portEXIT_CRITICAL(&statistics_lock);
        ESP_ERROR_CHECK(esp_wifi_set_promiscuous(true));
    }
    int64_t next_rotation = esp_timer_get_time() + BUCKET_MS * 1000;
#ifdef P3_SELF_TEST
    int64_t next_request = esp_timer_get_time() + 1000000;
#endif
    for (;;) {
        const int64_t now = esp_timer_get_time();
        if (ALWAYS && now >= next_rotation) {
            rotate();
            next_rotation += BUCKET_MS * 1000;
            if (next_rotation <= now) next_rotation = now + BUCKET_MS * 1000;
            continue;
        }
#ifdef P3_SELF_TEST
        if (now < next_request) {
            const int64_t until = (ALWAYS && next_rotation < next_request) ? next_rotation : next_request;
            vTaskDelay(pdMS_TO_TICKS((until - now) / 1000) + 1);
            continue;
        }
        next_request += 1000000;
        granted = granted % 255 + 1;
#else
        uint8_t byte;
        const TickType_t wait = ALWAYS ? pdMS_TO_TICKS((next_rotation - now) / 1000) + 1 : portMAX_DELAY;
        if (uart_read_bytes(UART_NUM_1, &byte, 1, wait) != 1 || byte != 'W') continue;
        if (uart_read_bytes(UART_NUM_1, &byte, 1, pdMS_TO_TICKS(50)) != 1) continue;
        granted = byte;
#endif
        if (!configured) {
            snprintf(line, sizeof line, "{\"kind\":\"rf_done\",\"grant\":%u,\"ok\":false,\"count\":0,\"dropped\":0}\n", granted);
            send_line(line);
            continue;
        }
        if (!ALWAYS) {
            portENTER_CRITICAL(&statistics_lock);
            accepting = true;
            slot = 0;
            for (unsigned b = 0; b <= BUCKETS; ++b) clear_bucket(b);
            portEXIT_CRITICAL(&statistics_lock);
            ESP_ERROR_CHECK(esp_wifi_set_promiscuous(true));
            vTaskDelay(pdMS_TO_TICKS(WINDOW_MS));
            ESP_ERROR_CHECK(esp_wifi_set_promiscuous(false));
            portENTER_CRITICAL(&statistics_lock);
            accepting = false;
            portEXIT_CRITICAL(&statistics_lock);
        }
        unsigned total = 0, data_count = 0, lost = 0, everything = 0;
        struct { bool configured, learned; uint32_t alias, beacon_ago, air; unsigned count, data, ba; } ap[HOTSPOTS];
        bool known = false;
        portENTER_CRITICAL(&statistics_lock);
        for (int h = 0; h < HOTSPOTS; ++h) {
            ap[h].configured = hotspots[h].ssid[0] || (h == 0 && loaded == 6);
            ap[h].learned = hotspots[h].learned;
            ap[h].alias = hotspots[h].learned ? alias(hotspots[h].bssid) : 0;
            ap[h].count = ap[h].data = ap[h].ba = ap[h].air = 0;
            ap[h].beacon_ago = hotspots[h].learned ? now_ms() - hotspots[h].last_beacon_ms : 0;
            known = known || hotspots[h].learned;
        }
        for (unsigned b = 0; b <= BUCKETS; ++b) {
            if (ALWAYS && b == slot) continue; // the bucket still filling is not part of the last 300 ms
            total += observed[b]; data_count += data_frames[b]; lost += dropped[b];
#ifdef P3_SELF_TEST
            everything += all_frames[b];
#endif
            for (int h = 0; h < HOTSPOTS; ++h) { ap[h].count += hotspots[h].count[b]; ap[h].data += hotspots[h].data[b];
                                                ap[h].ba += hotspots[h].ba[b]; ap[h].air += hotspots[h].air[b]; }
        }
        portEXIT_CRITICAL(&statistics_lock);
        (void)everything;
        if (!known) { // no beacon with a configured SSID heard yet
            snprintf(line, sizeof line, "{\"kind\":\"rf_done\",\"grant\":%u,\"ok\":false,\"count\":0,\"dropped\":0}\n", granted);
            send_line(line);
            continue;
        }
        const uint32_t reported_at = now_ms();
        Header header;
        while (xQueueReceive(queue, &header, 0) == pdTRUE) {
            xSemaphoreGive(permits);
            if (ALWAYS && reported_at - header.timestamp > WINDOW_MS + BUCKET_MS) continue; // older than the window
            if (session++ >= MAX_REPORTS) { ++lost; continue; }
            const char *types[] = {"관리", "제어", "데이터"};
            snprintf(line, sizeof line,
                     "{\"kind\":\"packet\",\"grant\":%u,\"tx\":\"%08lx\",\"rx\":\"%08lx\",\"bssid\":\"%08lx\",\"rssi\":%d,\"frame\":\"%s\",\"ts\":%lu}\n",
                     granted, (unsigned long)header.tx, (unsigned long)header.rx,
                     (unsigned long)header.bssid, header.rssi, types[header.type], (unsigned long)header.timestamp);
            send_line(line);
        }
        session = 0;
        for (int h = 0; h < HOTSPOTS; ++h) {
            if (!ap[h].configured) continue;
#ifdef P3_SELF_TEST // test adds beacon_ago = ms since the last beacon of this SSID (large = hotspot silent or on another channel)
            snprintf(line, sizeof line, "{\"kind\":\"ap\",\"grant\":%u,\"slot\":%d,\"learned\":%s,\"alias\":\"%08lx\",\"count\":%u,\"data\":%u,\"ba\":%u,\"air_us\":%lu,\"beacon_ago\":%lu}\n",
                     granted, h + 1, ap[h].learned ? "true" : "false", (unsigned long)ap[h].alias, ap[h].count, ap[h].data,
                     ap[h].ba, (unsigned long)ap[h].air, (unsigned long)ap[h].beacon_ago);
#else
            snprintf(line, sizeof line, "{\"kind\":\"ap\",\"grant\":%u,\"slot\":%d,\"learned\":%s,\"alias\":\"%08lx\",\"count\":%u,\"data\":%u,\"ba\":%u,\"air_us\":%lu}\n",
                     granted, h + 1, ap[h].learned ? "true" : "false", (unsigned long)ap[h].alias, ap[h].count, ap[h].data,
                     ap[h].ba, (unsigned long)ap[h].air);
#endif
#ifdef P3_SELF_TEST
            send_line(line);
#else
            if (h < UART_AP_LINES) send_line(line);
            else fputs(line, stdout); // slot 3: USB console only (see D-011 note)
#endif
        }
#ifdef P3_SELF_TEST
        snprintf(line, sizeof line, "{\"kind\":\"rf_done\",\"grant\":%u,\"ok\":true,\"count\":%u,\"data\":%u,\"dropped\":%u,\"all\":%u,\"always\":%d}\n",
                 granted, total, data_count, lost, everything, ALWAYS);
#else
        snprintf(line, sizeof line, "{\"kind\":\"rf_done\",\"grant\":%u,\"ok\":true,\"count\":%u,\"data\":%u,\"dropped\":%u}\n",
                 granted, total, data_count, lost);
#endif
        send_line(line);
    }
}

/* true if two found hotspots are on different channels (ESP32 hears only one channel). */
static bool different_channels(const int *channel) {
    for (int a = 0; a < HOTSPOTS; ++a)
        for (int b = a + 1; b < HOTSPOTS; ++b)
            if (channel[a] && channel[b] && channel[a] != channel[b]) return true;
    return false;
}

/* Boot scan (console only, Zybo UART untouched). Returns the channel to listen on. */
static int pick_channel(void) {
    int channel[HOTSPOTS] = { 0 };
#ifdef CONFIG_PROJECT3_AUTO_CHANNEL
    const bool automatic = true;
#else
    const bool automatic = false;
#endif
#ifdef P3_SELF_TEST
    const bool scan_wanted = true; // test always prints where each hotspot is
#else
    const bool scan_wanted = automatic;
#endif
    static wifi_ap_record_t found[30];
    for (int attempt = 0; scan_wanted && attempt < 3; ++attempt) {
        wifi_scan_config_t scan = { 0 };
        uint16_t n = 30;
        if (esp_wifi_scan_start(&scan, true) != ESP_OK || esp_wifi_scan_get_ap_records(&n, found) != ESP_OK) continue;
        bool missing = false;
        for (int h = 0; h < HOTSPOTS; ++h) {
            if (!hotspots[h].ssid[0] || channel[h]) continue;
            for (int i = 0; i < n; ++i)
                if (!strcmp((const char *)found[i].ssid, hotspots[h].ssid)) { channel[h] = found[i].primary; break; }
            if (!channel[h]) missing = true;
        }
        if (!missing) break;
    }
    int use = CONFIG_PROJECT3_CHANNEL;
    if (automatic && channel[0] >= 1 && channel[0] <= 13) use = channel[0];
    else if (automatic && channel[1] >= 1 && channel[1] <= 13) use = channel[1];
    else if (automatic && channel[2] >= 1 && channel[2] <= 13) use = channel[2];
    for (int h = 0; h < HOTSPOTS; ++h)
        if (hotspots[h].ssid[0])
            printf("{\"kind\":\"scan\",\"slot\":%d,\"found\":%s,\"channel\":%d}\n", h + 1, channel[h] ? "true" : "false", channel[h]);
    printf("{\"kind\":\"scan\",\"listen\":%d,\"auto\":%s,\"same\":%s}\n", use, automatic ? "true" : "false",
           different_channels(channel) ? "false" : "true");
    return use;
}

void app_main(void) {
    esp_err_t error = nvs_flash_init();
    if (error == ESP_ERR_NVS_NO_FREE_PAGES || error == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        error = nvs_flash_init();
    }
    ESP_ERROR_CHECK(error);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    config.nvs_enable = false;
    ESP_ERROR_CHECK(esp_wifi_init(&config));
    // STA mode, never connected: needed for the boot scan; promiscuous works the same as in NULL mode.
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_channel(pick_channel(), WIFI_SECOND_CHAN_NONE));
    wifi_promiscuous_filter_t filters = {
        .filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_CTRL | WIFI_PROMIS_FILTER_MASK_DATA
    };
    wifi_promiscuous_filter_t ctrl = { .filter_mask = WIFI_PROMIS_CTRL_FILTER_MASK_ALL };
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous_filter(&filters));
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous_ctrl_filter(&ctrl));
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous_rx_cb(on_packet));
    uart_config_t serial = {
        .baud_rate = 115200, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1, .flow_ctrl = UART_HW_FLOWCTRL_DISABLE, .source_clk = UART_SCLK_DEFAULT
    };
    ESP_ERROR_CHECK(uart_param_config(UART_NUM_1, &serial));
    ESP_ERROR_CHECK(uart_set_pin(UART_NUM_1, 6, 7, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    ESP_ERROR_CHECK(uart_driver_install(UART_NUM_1, 1024, 2048, 0, NULL, 0));
    queue = xQueueCreate(CAPACITY, sizeof(Header));
    permits = xSemaphoreCreateCounting(CAPACITY, CAPACITY);
    configASSERT(queue && permits);
    salt = esp_random();
    if (xTaskCreate(monitor, "RF window", 4096, NULL, 6, NULL) != pdPASS) abort();
}
