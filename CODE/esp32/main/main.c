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

enum { WINDOW_MS = 300, CAPACITY = 12, MAX_REPORTS = 8 };
typedef struct {
    uint32_t timestamp;
    uint32_t tx, rx, bssid;
    int8_t rssi;
    uint8_t type;
} Header;

static QueueHandle_t queue;
static SemaphoreHandle_t permits;
static uint8_t hotspot[6];
static uint32_t salt;
static portMUX_TYPE statistics_lock = portMUX_INITIALIZER_UNLOCKED;
static unsigned observed, data_frames, dropped;
static bool accepting;
static bool learned; // jiho 12/6: hotspot BSSID known (fixed in menuconfig or learned from SSID beacon)

static uint32_t alias(const uint8_t *mac) {
    if (!mac) return 0;
    uint32_t hash = salt;
    for (unsigned i = 0; i < 6; ++i) hash = (hash ^ mac[i]) * 16777619u;
    return hash ? hash : 1;
}

static void on_packet(void *data, wifi_promiscuous_pkt_type_t kind) {
    const wifi_promiscuous_pkt_t *pkt = data;
    const uint8_t *frame = pkt->payload;
    const unsigned len = pkt->rx_ctrl.sig_len;
    const uint8_t *tx = NULL, *rx = NULL, *bssid = NULL;
    if (len < 14) return;
    switch (kind) {
        case WIFI_PKT_MGMT:
            if (len < 28) return;
            rx = frame + 4; tx = frame + 10; bssid = frame + 16;
            // jiho 12/6: beacon (0x80) whose SSID equals the configured name -> remember its BSSID.
            // Beacon body: 24 B header + 12 B fixed fields, then IE tag 0 (SSID) at offset 36.
            if (!learned && CONFIG_PROJECT3_TEST_SSID[0] && frame[0] == 0x80 && len >= 38) {
                const unsigned n = frame[37];
                if (frame[36] == 0 && n == strlen(CONFIG_PROJECT3_TEST_SSID) && len >= 38 + n &&
                    !memcmp(frame + 38, CONFIG_PROJECT3_TEST_SSID, n)) {
                    portENTER_CRITICAL(&statistics_lock);
                    memcpy(hotspot, bssid, 6);
                    learned = true;
                    portEXIT_CRITICAL(&statistics_lock);
                }
            }
            break;
        case WIFI_PKT_DATA:
            if (len < 28 || (frame[1] & 3) == 3) return;
            rx = frame + 4; tx = frame + 10;
            bssid = (frame[1] & 1) ? rx : (frame[1] & 2) ? tx : frame + 16;
            break;
        case WIFI_PKT_CTRL: {
            unsigned subtype = frame[0] >> 4;
            if (subtype != 8 && subtype != 9 && subtype != 10 && subtype != 11 &&
                subtype != 12 && subtype != 13) return;
            rx = frame + 4;
            if (len >= 20 && subtype != 12 && subtype != 13) tx = frame + 10;
            if (memcmp(rx, hotspot, 6) && (!tx || memcmp(tx, hotspot, 6))) return;
            bssid = hotspot; // Associated by RA/TA match; not a BSSID field.
            break;
        }
        default:
            return;
    }
    if (!learned || memcmp(bssid, hotspot, 6)) return;
    portENTER_CRITICAL(&statistics_lock);
    if (accepting) {
        ++observed;
        if (kind == WIFI_PKT_DATA) ++data_frames;
        Header header = {
            .timestamp = (uint32_t)(esp_timer_get_time() / 1000),
            .tx = alias(tx), .rx = alias(rx), .bssid = alias(bssid),
            .rssi = pkt->rx_ctrl.rssi,
            .type = (uint8_t)kind
        };
        if (xSemaphoreTake(permits, 0) == pdTRUE) {
            if (xQueueSend(queue, &header, 0) != pdTRUE) {
                xSemaphoreGive(permits);
                ++dropped;
            }
        } else ++dropped;
    }
    portEXIT_CRITICAL(&statistics_lock);
}

static void send_line(const char *line) {
    uart_write_bytes(UART_NUM_1, line, strlen(line));
}

static void monitor(void *unused) {
    (void)unused;
    char line[192];
    uint8_t byte;
    unsigned session = 0;
    int loaded = sscanf(CONFIG_PROJECT3_TEST_BSSID, "%2hhx:%2hhx:%2hhx:%2hhx:%2hhx:%2hhx",
                        &hotspot[0], &hotspot[1], &hotspot[2], &hotspot[3], &hotspot[4], &hotspot[5]);
    for (;;) {
        if (uart_read_bytes(UART_NUM_1, &byte, 1, portMAX_DELAY) != 1 || byte != 'W') continue;
        unsigned granted = 0;
        if (uart_read_bytes(UART_NUM_1, &byte, 1, pdMS_TO_TICKS(50)) != 1) continue;
        granted = byte;
        if (loaded == 6) learned = true;
        if (loaded != 6 && !CONFIG_PROJECT3_TEST_SSID[0]) {
            snprintf(line, sizeof line, "{\"kind\":\"rf_done\",\"grant\":%u,\"ok\":false,\"count\":0,\"dropped\":0}\n", granted);
            send_line(line);
            continue;
        }
        portENTER_CRITICAL(&statistics_lock);
        accepting = true;
        observed = data_frames = dropped = 0;
        portEXIT_CRITICAL(&statistics_lock);
        ESP_ERROR_CHECK(esp_wifi_set_promiscuous(true));
        vTaskDelay(pdMS_TO_TICKS(WINDOW_MS));
        ESP_ERROR_CHECK(esp_wifi_set_promiscuous(false));
        portENTER_CRITICAL(&statistics_lock);
        accepting = false;
        unsigned total = observed, data_count = data_frames, lost = dropped;
        const bool known = learned;
        portEXIT_CRITICAL(&statistics_lock);
        if (!known) { // jiho 12/6: no beacon with the configured SSID heard in this window
            snprintf(line, sizeof line, "{\"kind\":\"rf_done\",\"grant\":%u,\"ok\":false,\"count\":0,\"dropped\":0}\n", granted);
            send_line(line);
            continue;
        }
        Header header;
        while (xQueueReceive(queue, &header, 0) == pdTRUE) {
            xSemaphoreGive(permits);
            if (session++ >= MAX_REPORTS) { ++lost; continue; }
            const char *types[] = {"관리", "제어", "데이터"};
            snprintf(line, sizeof line,
                     "{\"kind\":\"packet\",\"grant\":%u,\"tx\":\"%08lx\",\"rx\":\"%08lx\",\"bssid\":\"%08lx\",\"rssi\":%d,\"frame\":\"%s\",\"ts\":%lu}\n",
                     granted, (unsigned long)header.tx, (unsigned long)header.rx,
                     (unsigned long)header.bssid, header.rssi, types[header.type], (unsigned long)header.timestamp);
            send_line(line);
        }
        session = 0;
        snprintf(line, sizeof line, "{\"kind\":\"rf_done\",\"grant\":%u,\"ok\":true,\"count\":%u,\"data\":%u,\"dropped\":%u}\n",
                 granted, total, data_count, lost);
        send_line(line);
    }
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
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_NULL));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_channel(CONFIG_PROJECT3_CHANNEL, WIFI_SECOND_CHAN_NONE));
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
