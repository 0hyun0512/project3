#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "FreeRTOS.h"
#include "event_groups.h"
#include "queue.h"
#include "semphr.h"
#include "task.h"
#include "timers.h"
#include "xil_io.h"
#include "xuartlite_l.h"
#include "xuartps.h"
#include "xparameters.h"
#include "../common/radio.h"

#define RADIO_IO 0x41200000u
#define FIR_IO   0x41210000u
#define ESP_UART 0x40600000u
#define PC_UART  0xe0001000u
#define SCAN_MS  20000
#define RF_DATA_THRESHOLD 8
#define FIR_ENERGY_THRESHOLD 57600u

enum { SCK = 1, MOSI = 2, CSN = 4, CE = 8, OUTPUT_SIZE = 224 };
typedef struct { char data[OUTPUT_SIZE]; } Message;
static QueueHandle_t serial_out;
static SemaphoreHandle_t spi_lock;
static EventGroupHandle_t flags;
static TimerHandle_t examination;
static unsigned gpio = CSN;
static unsigned grant_id;

static void output(const char *line) {
    Message message = {0};
    snprintf(message.data, sizeof message.data, "%s", line);
    xQueueSend(serial_out, &message, portMAX_DELAY);
}

static void set_pins(unsigned mask, unsigned value) {
    gpio = (gpio & ~mask) | value;
    Xil_Out32(RADIO_IO, gpio);
}

static void radio_transfer(uint8_t *data, unsigned size) {
    xSemaphoreTake(spi_lock, portMAX_DELAY);
    set_pins(CSN | SCK, 0);
    for (unsigned i = 0; i < size; ++i) {
        uint8_t sent = data[i], received = 0;
        for (unsigned bit = 0; bit < 8; ++bit) {
            set_pins(MOSI, sent & 0x80 ? MOSI : 0);
            set_pins(SCK, SCK);
            received = (uint8_t)((received << 1) | (Xil_In32(RADIO_IO + 8) & 1));
            set_pins(SCK, 0);
            sent <<= 1;
        }
        data[i] = received;
    }
    set_pins(CSN, CSN);
    xSemaphoreGive(spi_lock);
}

static void radio_ce(int enabled) { set_pins(CE, enabled ? CE : 0); }
static void radio_wait_ms(unsigned ms) { vTaskDelay(pdMS_TO_TICKS(ms) + 1); }

static unsigned coil_energy(const RadioPacket *result) {
    uint32_t total = 0;
    Xil_Out32(FIR_IO, 1u << 13);
    for (unsigned i = 0; i < SAMPLE_COUNT; ++i) {
        const unsigned sample = (uint16_t)result->samples[i] & 0xfff;
        Xil_Out32(FIR_IO, sample);
        Xil_Out32(FIR_IO, sample | (1u << 12));
        const uint32_t energy = Xil_In32(FIR_IO + 8);
        if (i >= 4) total += energy;
    }
    return total / (SAMPLE_COUNT - 4);
}

static int fetch_measurement(RadioPacket *request, RadioPacket *result) {
    if (!radio_send(request)) return 0;
    radio_listen();
    const TickType_t start = xTaskGetTickCount();
    while (xTaskGetTickCount() - start < pdMS_TO_TICKS(550)) {
        if (radio_receive(result) && result->type == RADIO_RESULT &&
            result->session == request->session && result->sequence == request->sequence &&
            result->mode == request->mode) {
            radio_ce(0);
            return 1;
        }
        vTaskDelay(1);
    }
    radio_ce(0);
    return 0;
}

static int monitor_wifi(unsigned *count, unsigned *data, unsigned *dropped) {
    char line[OUTPUT_SIZE];
    unsigned length = 0;
    bool overflow = false;
    grant_id = grant_id % 255 + 1;
    *count = *data = *dropped = 0;
    while (!XUartLite_IsReceiveEmpty(ESP_UART)) (void)XUartLite_RecvByte(ESP_UART);
    XUartLite_SendByte(ESP_UART, 'W');
    XUartLite_SendByte(ESP_UART, (uint8_t)grant_id);
    const TickType_t start = xTaskGetTickCount();
    while (xTaskGetTickCount() - start < pdMS_TO_TICKS(800)) {
        if (XUartLite_IsReceiveEmpty(ESP_UART)) {
            // AXI UARTLite has a 16-byte RX FIFO. Delay at most one 1 ms tick.
            vTaskDelay(1);
            continue;
        }
        const char byte = XUartLite_RecvByte(ESP_UART);
        if (byte != '\n') {
            if (length < sizeof line - 2) line[length++] = byte;
            else overflow = true;
            continue;
        }
        line[length] = 0;
        if (!overflow) {
            unsigned id;
            if (sscanf(line, "{\"kind\":\"rf_done\",\"grant\":%u", &id) == 1 && id == grant_id) {
                if (sscanf(line, "{\"kind\":\"rf_done\",\"grant\":%u,\"ok\":true,\"count\":%u,\"data\":%u,\"dropped\":%u}",
                           &id, count, data, dropped) == 4) return 1;
                if (strstr(line, "\"ok\":false")) return -1;
            }
            if (sscanf(line, "{\"kind\":\"packet\",\"grant\":%u", &id) == 1 && id == grant_id) {
                line[length++] = '\n';
                line[length] = 0;
                output(line);
            }
        }
        length = 0;
        overflow = false;
    }
    return 0;
}

static void timeout(TimerHandle_t timer) {
    (void)timer;
    xEventGroupSetBits(flags, 8);
}

static void console(void *unused) {
    (void)unused;
    Message message;
    for (;;) {
        if (xQueueReceive(serial_out, &message, pdMS_TO_TICKS(10) + 1) == pdPASS) {
            for (const char *p = message.data; *p; ++p) XUartPs_SendByte(PC_UART, *p);
        }
        while (XUartPs_IsReceiveData(PC_UART)) {
            if (XUartPs_RecvByte(PC_UART) == 'S' && !(xEventGroupGetBits(flags) & 16))
                xEventGroupSetBits(flags, 32);
        }
    }
}

static void supervisor(void *unused) {
    (void)unused;
    char line[OUTPUT_SIZE];
    unsigned session = 0, sequence = 0;
    for (;;) {
        xEventGroupWaitBits(flags, 32, pdTRUE, pdFALSE, portMAX_DELAY);
        xEventGroupClearBits(flags, 15);
        xEventGroupSetBits(flags, 16);
        output("{\"kind\":\"scan\",\"state\":\"running\"}\n");
        const bool nrf_ready = radio_init();
        output(nrf_ready ? "{\"kind\":\"debug\",\"board\":\"zybo\",\"message\":\"nRF SPI ready\"}\n"
                         : "{\"kind\":\"debug\",\"board\":\"zybo\",\"message\":\"nRF SPI register readback failed\"}\n");
        unsigned metal = 0, coil = 0, wifi = 0;
        bool rf_safe = true;
        uint8_t failed_mag = 0;
        ++session;
        xTimerStart(examination, portMAX_DELAY);
        while (!(xEventGroupGetBits(flags) & 8) && (xEventGroupGetBits(flags) & 7) != 7) {
            const unsigned choice = nrf_ready ? pick_sensor(metal, coil, failed_mag) : 0;
            const unsigned progress = choice == METAL ? metal : coil;
            if ((!rf_safe || wifi <= progress || !choice) && wifi < SAMPLE_TARGET) {
                output("{\"kind\":\"token\",\"owner\":\"wifi\",\"ms\":300}\n");
                unsigned count, data, dropped;
                const int status = monitor_wifi(&count, &data, &dropped);
                // ESP is passive and owns a fixed lease. On an unknown state keep nRF muted.
                rf_safe = status != 0;
                if (status > 0 && ++wifi == SAMPLE_TARGET) xEventGroupSetBits(flags, 4);
                snprintf(line, sizeof line,
                         "{\"kind\":\"wifi\",\"valid\":%s,\"hit\":%s,\"n\":%u,\"count\":%u,\"data\":%u,\"dropped\":%u}\n",
                         status > 0 ? "true" : "false", status > 0 && data >= RF_DATA_THRESHOLD ? "true" : "false",
                         wifi, count, data, dropped);
                output(line);
                if (status <= 0) {
                    output(status == -1 ? "{\"kind\":\"debug\",\"board\":\"esp32\",\"message\":\"Test BSSID missing\"}\n"
                                        : "{\"kind\":\"debug\",\"board\":\"esp32\",\"message\":\"UART RF lease response timeout\"}\n");
                    // A confirmed idle ESP permits magnetic work even with no BSSID.
                    if (status < 0 && (!nrf_ready || !choice)) vTaskDelay(pdMS_TO_TICKS(150) + 1);
                    if (status > -1 || !choice) continue;
                } else continue;
            }
            if (!choice || !rf_safe) {
                vTaskDelay(pdMS_TO_TICKS(100) + 1);
                continue;
            }
            const char *sensor = choice == METAL ? "metal" : "coil";
            snprintf(line, sizeof line, "{\"kind\":\"token\",\"owner\":\"%s\",\"ms\":425}\n", sensor);
            output(line);
            RadioPacket request = {
                .magic = PROTOCOL_MAGIC, .type = RADIO_POLL, .sequence = ++sequence, .session = session,
                .mode = choice, .flags = failed_mag, .metal_count = metal, .coil_count = coil
            };
            RadioPacket response;
            const int received = fetch_measurement(&request, &response);
            bool valid = received && (response.flags & VALID);
            failed_mag = valid ? 0 : choice;
            unsigned energy = valid && choice == COIL ? coil_energy(&response) : 0;
            bool hit = valid && ((response.flags & HIT) || energy >= FIR_ENERGY_THRESHOLD);
            if (valid && choice == METAL && ++metal == SAMPLE_TARGET) xEventGroupSetBits(flags, 1);
            if (valid && choice == COIL && ++coil == SAMPLE_TARGET) xEventGroupSetBits(flags, 2);
            snprintf(line, sizeof line,
                     "{\"kind\":\"sensor\",\"sensor\":\"%s\",\"valid\":%s,\"hit\":%s,\"n\":%u,\"energy\":%u}\n",
                     sensor, valid ? "true" : "false", hit ? "true" : "false",
                     choice == METAL ? metal : coil, energy);
            output(line);
            if (!valid) {
                snprintf(line, sizeof line, "{\"kind\":\"debug\",\"board\":\"%s\",\"message\":\"%s\"}\n",
                         !received ? "stm32" : choice == METAL ? "uno" : "stm32",
                         !received ? "nRF result timeout" : choice == METAL ? "MDS UART result missing" : "ADC DMA timeout or input clipping");
                output(line);
            }
        }
        xTimerStop(examination, portMAX_DELAY);
        output(metal >= SAMPLE_TARGET && coil >= SAMPLE_TARGET && wifi >= SAMPLE_TARGET
                   ? "{\"kind\":\"scan\",\"state\":\"complete\"}\n"
                   : "{\"kind\":\"scan\",\"state\":\"insufficient\"}\n");
        xEventGroupClearBits(flags, 16);
    }
}

int main(void) {
    static XUartPs pc;
#if defined(SDT)
    XUartPs_Config *pc_config = XUartPs_LookupConfig(PC_UART);
#else
    XUartPs_Config *pc_config = XUartPs_LookupConfig(XPAR_XUARTPS_0_DEVICE_ID);
#endif
    if (!pc_config || pc_config->BaseAddress != PC_UART ||
        XUartPs_CfgInitialize(&pc, pc_config, PC_UART) != XST_SUCCESS ||
        XUartPs_SetBaudRate(&pc, 115200) != XST_SUCCESS) return 1;
    Xil_Out32(RADIO_IO, CSN);
    XUartLite_WriteReg(ESP_UART, XUL_CONTROL_REG_OFFSET, XUL_CR_FIFO_RX_RESET | XUL_CR_FIFO_TX_RESET);
    serial_out = xQueueCreate(32, sizeof(Message));
    spi_lock = xSemaphoreCreateMutex();
    flags = xEventGroupCreate();
    examination = xTimerCreate("Deadline", pdMS_TO_TICKS(SCAN_MS), pdFALSE, NULL, timeout);
    if (!serial_out || !spi_lock || !flags || !examination) return 1;
    if (xTaskCreate(console, "PC UART", 768, NULL, 2, NULL) != pdPASS ||
        xTaskCreate(supervisor, "Tokens", 1536, NULL, 3, NULL) != pdPASS) return 1;
    vTaskStartScheduler();
    return 1;
}
