/* 2017.4 port (Xilinx SDK 2017.4, freertos901_xilinx) of CODE/zybo/main.c, GitHub commit 358871d (2026-12-06 18:25).
 * FreeRTOS 10 APIs missing in FreeRTOS 9 replaced; logic, timing and output JSON unchanged:
 *  - StreamBuffer (ESP UART RX)        -> byte queue of the same depth (8192)
 *  - xStreamBufferBytesAvailable       -> uxQueueMessagesWaiting
 *  - xPortInstallInterruptHandler etc. -> XScuGic_Connect on the FreeRTOS 9 port GIC instance
 *  - every task calls portTASK_USES_FLOATING_POINT(): this BSP gives tasks no FPU context by default
 *    (configUSE_TASK_FPU_SUPPORT=1), and compiler/newlib may use VFP registers for copies.
 * Local debug additions (2026-12-06, behaviour unchanged): STM_RX/STM_ERROR carry reply/wait time, poll count and
 * RPD hits (nRF channel power > -64 dBm while listening); NRF_DIAG dumps the Zybo nRF registers after radio_init and
 * on the 1st and every 10th consecutive timeout; STM_STATS summarises every 10 requests; ignored S/E/D commands
 * are reported as CMD lines.
 * nRF auto-ACK (team common/radio.h: EN_AA=1, SETUP_RETR=0x3F, radio_send returns RadioTxResult):
 * the request is retransmitted until the STM32 ACKs it. The Zybo listens for the reply even without an ACK
 * (ACK lost, or an STM32 built without auto-ACK), and after a reply keeps RX on for RADIO_ACK_RX_GUARD_MS
 * so the STM32's retries still get our ACK. STM_RX/STM_ERROR report tx_result and tx_retries (ARC_CNT). */
/* FreeRTOS application for Cortex-A9 core 0. See README.md for BSP requirements. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "event_groups.h"
#include "xil_io.h"
#include "xuartlite_l.h"
#include "xuartps.h"
#include "xscugic.h"
#include "xparameters.h"
#include "wifi_trend.h"
#include "debug_log.h"
#include "../common/radio.h"

#if configTICK_RATE_HZ != 1000
#error "Set the FreeRTOS BSP tick rate to 1000 Hz"
#endif
enum { RUNNING=1, LINE_SIZE=256, LOG_SIZE=DEBUG_LINE_SIZE, SCK=1, MOSI=2, CSN=4, CE=8 };
typedef struct { char text[LOG_SIZE]; } LogLine;
typedef struct { bool running, ending; uint32_t id; TickType_t start; } ExamState;
typedef struct { WifiReport aggregate; ApSnapshot ap[2]; } WifiBatch;
static QueueHandle_t logs, reports, debug_events;
static QueueHandle_t esp_rx; /* FreeRTOS 9: byte queue instead of a StreamBuffer */
static SemaphoreHandle_t state_lock;
static EventGroupHandle_t events;
static TaskHandle_t analysis_handle;
static ExamState exam;
static uint32_t radio_gpio=CSN;
static volatile uint32_t rx_overflows, rx_errors, rx_bytes;
static volatile uint32_t report_overflows, log_overflows;
static volatile uint32_t debug_queue_drops, debug_rate_drops, debug_format_drops;
static volatile uint32_t debug_level=DEBUG_DEFAULT_LEVEL;
/* Inspect these in Vitis Watch even if UART initialization never succeeds. */
volatile uint32_t boot_stage=0,boot_uart_stalls=0;
static WifiTrend trend[3]; /* 0=aggregate, 1/2=AP slots; static DDR, never on a task stack */
static uint32_t ap_alias[3];
extern XScuGic xInterruptController; /* owned and initialized by the FreeRTOS 9 port before tasks run */

static uint32_t ticks_ms(TickType_t ticks) { return (uint32_t)(ticks * portTICK_PERIOD_MS); }
static void trace_push(unsigned level,DebugEvent *event) {
    if(debug_level<level || !debug_events)return;
    event->ms=ticks_ms(xTaskGetTickCount());
    /* Fixed-size copy only. No formatting, UART access, allocation, or queue wait. */
    if(xQueueSend(debug_events,event,0)!=pdPASS){taskENTER_CRITICAL();++debug_queue_drops;taskEXIT_CRITICAL();}
}
static void trace_values(unsigned level,DebugCode code,uint32_t a,uint32_t b,uint32_t c,uint32_t d,uint32_t e,uint32_t f) {
    if(debug_level<level)return;
    DebugEvent event={0};event.code=code;event.a=a;event.b=b;event.c=c;event.d=d;event.e=e;event.f=f;
    trace_push(level,&event);
}
/* Pre-scheduler output only, after PC UART has been configured. Bounded on TX fault. */
static void boot_write(const char *line) {
    for(const char *p=line;*p;++p){
        unsigned polls=0;
        while(XUartPs_IsTransmitFull(PC_UART_BASE))if(++polls==100000u){++boot_uart_stalls;return;}
        XUartPs_WriteReg(PC_UART_BASE,XUARTPS_FIFO_OFFSET,(uint8_t)*p);
    }
}
static ExamState state_get(void) {
    ExamState s;
    xSemaphoreTake(state_lock,portMAX_DELAY); s=exam; xSemaphoreGive(state_lock);
    return s;
}
static void log_line(const char *format, ...) {
    LogLine line; va_list args; va_start(args,format);
    const int length=vsnprintf(line.text,sizeof line.text,format,args); va_end(args);
    if (length<0 || (unsigned)length>=sizeof line.text) {
        taskENTER_CRITICAL(); ++log_overflows; taskEXIT_CRITICAL(); return;
    }
    if (xQueueSend(logs,&line,0)!=pdPASS) {
        taskENTER_CRITICAL(); ++log_overflows; taskEXIT_CRITICAL();
    }
}
/* Archive output may wait for the low-priority console, never used by acquisition/ISR. */
static void dump_line(const char *format, ...) {
    LogLine line; va_list args; va_start(args,format);
    const int length=vsnprintf(line.text,sizeof line.text,format,args);va_end(args);
    if(length<0 || (unsigned)length>=sizeof line.text){
        taskENTER_CRITICAL();++log_overflows;taskEXIT_CRITICAL();return;
    }
    /* No archive backpressure while acquisition is running (e.g. AP alias change).
     * At rest a dump can wait on the console; S/E/ESP reception never waits here. */
    const TickType_t wait=(xEventGroupGetBits(events)&RUNNING)?0:portMAX_DELAY;
    if(xQueueSend(logs,&line,wait)!=pdPASS){taskENTER_CRITICAL();++log_overflows;taskEXIT_CRITICAL();}
}

/* This ISR only empties the hardware FIFO. No parsing, printf, filtering, or waiting. */
static void uart_isr(void *unused) {
    (void)unused; BaseType_t wake=pdFALSE; uint32_t status;
    do {
        status=XUartLite_GetStatusReg(ESP_UART_BASE);
        if (status & (XUL_SR_OVERRUN_ERROR|XUL_SR_FRAMING_ERROR|XUL_SR_PARITY_ERROR)) ++rx_errors;
        if (status & XUL_SR_RX_FIFO_VALID_DATA) {
            const uint8_t b=(uint8_t)XUartLite_ReadReg(ESP_UART_BASE,XUL_RX_FIFO_OFFSET);
            ++rx_bytes;
            if (xQueueSendFromISR(esp_rx,&b,&wake)!=pdPASS) ++rx_overflows;
        }
    } while (status & XUL_SR_RX_FIFO_VALID_DATA);
    portYIELD_FROM_ISR(wake);
}
static bool uart_irq_start(void) {
    XUartLite_WriteReg(ESP_UART_BASE,XUL_CONTROL_REG_OFFSET,
                      XUL_CR_FIFO_RX_RESET|XUL_CR_FIFO_TX_RESET);
    /* Use the FreeRTOS port's GIC instance. Do NOT initialize a competing GIC instance. */
    /* FreeRTOS 9 has no xPortInstallInterruptHandler: connect on the port's own GIC instance (portZynq7000.c). */
    if (XScuGic_Connect(&xInterruptController,ESP_UART_IRQ_ID,(Xil_InterruptHandler)uart_isr,NULL)!=XST_SUCCESS) return false;
    /* UARTLite IRQ is rising-edge (type 3). Lowest usable priority 0xF0 = FreeRTOS tick priority, numerically
     * above configMAX_API_CALL_INTERRUPT_PRIORITY<<3, so FromISR calls are allowed. */
    XScuGic_SetPriorityTriggerType(&xInterruptController,ESP_UART_IRQ_ID,
                                   portLOWEST_USABLE_INTERRUPT_PRIORITY<<portPRIORITY_SHIFT,3);
    XScuGic_Enable(&xInterruptController,ESP_UART_IRQ_ID);
    XUartLite_EnableIntr(ESP_UART_BASE);
    return true;
}

static void radio_pins(unsigned mask,unsigned value) {
    radio_gpio=(radio_gpio&~mask)|value; Xil_Out32(RADIO_IO_BASE,radio_gpio);
}
static void radio_transfer(uint8_t *data,unsigned size) {
    /* Only coil_task owns this radio; do not add another SPI user without a mutex. */
    radio_pins(CSN|SCK,0);
    for (unsigned i=0;i<size;++i) {
        uint8_t sent=data[i],received=0;
        for (unsigned bit=0;bit<8;++bit) {
            radio_pins(MOSI,(sent&0x80)?MOSI:0); radio_pins(SCK,SCK);
            received=(uint8_t)((received<<1)|(Xil_In32(RADIO_IO_BASE+8)&1));
            radio_pins(SCK,0); sent<<=1;
        }
        data[i]=received;
    }
    radio_pins(CSN,CSN);
}
static void radio_ce(int enabled) { radio_pins(CE,enabled?CE:0); }
static void radio_wait_ms(unsigned ms) { vTaskDelay(pdMS_TO_TICKS(ms)+1); }
/* STM32 link statistics, owned by coil_task only (debug output; no effect on measurement). */
typedef struct { uint32_t requests,replies,timeouts,invalid,tx_failed,tx_retries,reply_ms_sum,reply_ms_max,polls,rpd_hits; } StmWindow;
static StmWindow stm_window;
static uint32_t stm_streak,stm_streak_max,stm_exam_requests,stm_exam_replies,stm_last_reply_ms;
static void nrf_snapshot(uint32_t sequence) {
    uint8_t address[6]={0x0a,0xff,0xff,0xff,0xff,0xff}; /* R_REGISTER RX_ADDR_P0, 5 bytes */
    radio_transfer(address,sizeof address);
    DebugEvent event={0};event.code=DBG_NRF_DIAG;
    event.a=sequence;event.b=radio_read(0x00);event.c=radio_read(0x05);event.d=radio_read(0x07);
    event.e=radio_read(0x17);event.f=stm_streak;
    event.payload.pl.values[0]=radio_read(0x06);event.payload.pl.values[1]=radio_read(0x11);
    event.payload.pl.values[2]=radio_read(0x01);event.payload.pl.values[3]=radio_read(0x02);
    event.payload.pl.values[4]=memcmp(address+1,"EXAM3",5)==0;
    event.payload.pl.values[5]=radio_read(0x04);event.payload.pl.values[6]=radio_read(0x08); /* SETUP_RETR, OBSERVE_TX */
    trace_push(1,&event);
}
static void stm_stats_flush(void) {
    StmWindow *w=&stm_window;
    if(w->requests<10u)return;
    DebugEvent event={0};event.code=DBG_STM_STATS;
    event.a=w->requests;event.b=w->replies;event.c=w->timeouts;event.d=w->invalid;
    event.e=w->replies?w->reply_ms_sum/w->replies:0;event.f=w->reply_ms_max;
    event.payload.pl.values[0]=w->tx_failed;event.payload.pl.values[1]=w->polls?w->rpd_hits*100u/w->polls:0;
    event.payload.pl.values[2]=stm_streak;event.payload.pl.values[3]=stm_streak_max;
    event.payload.pl.values[4]=stm_exam_requests;event.payload.pl.values[5]=stm_exam_replies;
    event.payload.pl.values[6]=w->tx_retries;
    trace_push(1,&event);
    memset(w,0,sizeof *w);
}
static bool measurement(const RadioPacket *request,RadioPacket *reply) {
    unsigned mismatched=0; uint32_t polls=0,rpd_hits=0;
    ++stm_window.requests;++stm_exam_requests;
    const RadioTxResult tx=radio_send(request);
    const uint32_t acked=tx==RADIO_ACK_OK;
    const uint32_t retries=radio_read(0x08)&0x0fu; /* OBSERVE_TX ARC_CNT: retransmissions of this request */
    stm_window.tx_retries+=retries;
    if(!acked)++stm_window.tx_failed;
    /* Listen even without an ACK: the request may have arrived and only the ACK was lost,
     * and an STM32 built without auto-ACK still answers. */
    radio_listen(); const TickType_t start=xTaskGetTickCount();
    while (xTaskGetTickCount()-start<pdMS_TO_TICKS(550)) {
        ++polls; if (radio_read(0x09)&1u) ++rpd_hits; /* RPD: power > -64 dBm on channel 76 (includes our own reply) */
        if (radio_receive(reply)) {
            if(reply->type==RADIO_RESULT && reply->session==request->session &&
               reply->sequence==request->sequence && reply->mode==request->mode) {
                const uint32_t waited=ticks_ms(xTaskGetTickCount()-start);
                radio_wait_ms(RADIO_ACK_RX_GUARD_MS); /* stay in RX: our auto-ACK may have been lost, let the STM32 retry */
                radio_ce(0);
                stm_last_reply_ms=waited;
                ++stm_window.replies;++stm_exam_replies;stm_window.reply_ms_sum+=waited;
                if(waited>stm_window.reply_ms_max)stm_window.reply_ms_max=waited;
                stm_window.polls+=polls;stm_window.rpd_hits+=rpd_hits;stm_streak=0;
                DebugEvent event={0};event.code=DBG_STM_RX;event.a=waited;event.b=polls;event.c=rpd_hits;
                event.d=(uint32_t)tx;event.e=retries;event.payload.radio=*reply;trace_push(1,&event);
                return true;
            }
            ++mismatched;
        }
        vTaskDelay(1);
    }
    ++stm_window.timeouts;stm_window.polls+=polls;stm_window.rpd_hits+=rpd_hits;
    if(++stm_streak>stm_streak_max)stm_streak_max=stm_streak;
    DebugEvent event={0};event.code=DBG_STM_ERROR;event.a=2;event.b=request->sequence;event.c=request->mode;
    event.d=mismatched;event.e=ticks_ms(xTaskGetTickCount()-start);event.f=rpd_hits;event.payload.pl.values[0]=polls;
    event.payload.pl.values[1]=(uint32_t)tx;event.payload.pl.values[2]=retries;event.payload.pl.values[3]=1; /* 3: ACK fields present */
    trace_push(1,&event);
    if(stm_streak==1u || stm_streak%10u==0u) nrf_snapshot(request->sequence); /* still listening: CE high */
    radio_ce(0);return false;
}
static uint32_t coil_mean_energy(const RadioPacket *r,bool *valid) {
    /* Radio protocol uses already centered signed ADC samples. Reject out-of-range input.
     * Never subtract 2048 again here; STM32 must follow ../common/protocol.h. */
    *valid=false;const TickType_t start=xTaskGetTickCount();
    DebugEvent event={0};event.code=DBG_PL;event.c=COIL_ENERGY_THRESHOLD;
    for (unsigned i=0;i<SAMPLE_COUNT;++i)
        if (r->samples[i]<-2048 || r->samples[i]>2047) {trace_push(1,&event);return 0;}
    uint64_t total=0;
    Xil_Out32(FILTER_IO_BASE,1u<<13);
    (void)Xil_In32(FILTER_IO_BASE); /* ordered AXI transaction; hold synchronous clear */
    Xil_Out32(FILTER_IO_BASE,0);
    (void)Xil_In32(FILTER_IO_BASE);
    for (unsigned i=0;i<SAMPLE_COUNT;++i) {
        const uint32_t sample=(uint16_t)r->samples[i]&0xFFFu;
        Xil_Out32(FILTER_IO_BASE,sample); /* strobe low */
        (void)Xil_In32(FILTER_IO_BASE);
        Xil_Out32(FILTER_IO_BASE,sample|(1u<<12)); /* rising strobe */
        /* AXI GPIO round-trip is longer than the filter's one-clock update. */
        const uint32_t energy=Xil_In32(FILTER_IO_BASE+8);
        event.payload.pl.values[i]=energy;
        if (i>=4) total+=energy; /* omit zero-history warmup */
    }
    *valid=true;
    const uint32_t mean=(uint32_t)(total/(SAMPLE_COUNT-4));
    event.a=1;event.b=mean;event.d=SAMPLE_COUNT-4;
    event.e=ticks_ms(xTaskGetTickCount()-start);event.f=debug_level>=2?SAMPLE_COUNT:0;
    trace_push(1,&event);return mean;
}

static void wifi_task(void *unused) {
    (void)unused;
    portTASK_USES_FLOATING_POINT();
    trace_values(1,DBG_TASK,1,5,0,0,0,0);
    if (!uart_irq_start()) {log_line("{\"kind\":\"fatal\",\"message\":\"UART IRQ setup failed\"}");vTaskDelete(NULL);return;}
    uint8_t grant=0; uint32_t last_exam=0;
    for (;;) {
        xEventGroupWaitBits(events,RUNNING,pdFALSE,pdFALSE,portMAX_DELAY);
        ExamState s=state_get(); if (!s.running) continue;
        if (s.id!=last_exam) {
            last_exam=s.id;
            /* Let a new exam's rolling window fill; exact ESP boundaries remain unavailable. */
            vTaskDelay(pdMS_TO_TICKS(WIFI_POLL_MS+100u));
            const ExamState current=state_get();
            if (!current.running || current.id!=s.id) continue;
        }
        /* UART stream has a single reader. Discard old responses before a new transaction. */
        uint8_t byte; while (xQueueReceive(esp_rx,&byte,0)==pdPASS) {}
        grant=(uint8_t)(grant%255u+1u);
        const TickType_t start=xTaskGetTickCount();
        WifiBatch batch={0}; WifiReport *r=&batch.aggregate;
        r->exam_id=s.id; r->grant=grant;
        r->request_ms=ticks_ms(start-s.start);
        const uint32_t old_errors=rx_errors,old_overflows=rx_overflows;
        XUartLite_SendByte(ESP_UART_BASE,'W'); XUartLite_SendByte(ESP_UART_BASE,grant);
        trace_values(1,DBG_UART_TX,grant,s.id,0,0,0,0);
        char line[LINE_SIZE]; unsigned length=0; bool too_long=false,done=false,ap_error=false;
        while (!done && xTaskGetTickCount()-start<pdMS_TO_TICKS(WIFI_TIMEOUT_MS)) {
            if (xQueueReceive(esp_rx,&byte,pdMS_TO_TICKS(10))!=pdPASS) continue;
            if (byte=='\r') continue;
            if (byte!='\n') {
                if (length<sizeof line-1) line[length++]=(char)byte;
                else too_long=true;
                continue;
            }
            line[length]=0;
            if(debug_level>=2){DebugEvent event={0};event.code=DBG_RAW;event.a=grant;event.b=too_long;memcpy(event.payload.raw,line,length+1);trace_push(2,&event);}
            if (!too_long) {
                const int report_status=wifi_parse_report(line,grant,r);
                if (report_status==1) done=true;
                else {
                    if(report_status<0)ap_error=true;
                    ApSnapshot ap={0}; const int parsed=wifi_parse_ap(line,grant,&ap);
                    if (parsed==1) {
                        if(batch.ap[ap.slot-1].present)ap_error=true;
                        batch.ap[ap.slot-1]=ap;
                    } else if(parsed<0)ap_error=true;
                }
            } else ap_error=true;
            /* packet lines are optional diagnostic samples, not the full time series. */
            length=0; too_long=false;
        }
        r->roundtrip_ms=ticks_ms(xTaskGetTickCount()-start);
        r->elapsed_ms=ticks_ms(xTaskGetTickCount()-s.start);
        uint64_t ba_total=0,duration_total=0;
        for(unsigned i=0;i<2;++i)if(batch.ap[i].present){ba_total+=batch.ap[i].ba;duration_total+=batch.ap[i].duration_sum_us;}
        if(ba_total>UINT32_MAX || duration_total>UINT32_MAX)ap_error=true;
        else {r->ba=(uint32_t)ba_total;r->duration_sum_us=(uint32_t)duration_total;}
        const bool esp_ok=r->valid;
        if (!done || ap_error || old_errors!=rx_errors || old_overflows!=rx_overflows) r->valid=false;
        const unsigned aps=(unsigned)batch.ap[0].present+(unsigned)batch.ap[1].present;
        if(r->valid)trace_values(1,DBG_UART_DONE,grant,r->roundtrip_ms,r->count,r->data,r->dropped,aps);
        else {
            const uint32_t reason=(!done?1u:0u)|(ap_error?2u:0u)|
                ((old_errors!=rx_errors || old_overflows!=rx_overflows)?4u:0u)|((done&&!esp_ok)?8u:0u);
            trace_values(1,DBG_UART_ERROR,grant,r->roundtrip_ms,reason,rx_errors-old_errors,rx_overflows-old_overflows,0);
        }
        for(unsigned i=0;i<2;++i)if(batch.ap[i].present){
            const ApSnapshot *ap=&batch.ap[i];
            DebugEvent event={0};event.code=DBG_AP;event.a=ap->slot;event.b=ap->alias;event.c=ap->count;
            event.d=ap->data;event.e=ap->ba;event.f=ap->duration_sum_us;event.payload.radio.flags=ap->learned;
            trace_push(1,&event);
        }
        ExamState current=state_get();
        if (current.id==s.id && current.running && xQueueSend(reports,&batch,0)!=pdPASS) {
            ++report_overflows;trace_values(1,DBG_UART_ERROR,grant,r->roundtrip_ms,16,0,0,0);
        }
        /* Fixed start-to-start polling if reply fits; never issue catch-up request bursts. */
        const TickType_t spent=xTaskGetTickCount()-start;
        if (spent<pdMS_TO_TICKS(WIFI_POLL_MS)) vTaskDelay(pdMS_TO_TICKS(WIFI_POLL_MS)-spent);
    }
}

static void coil_task(void *unused) {
    (void)unused; uint8_t sequence=0; uint32_t active_id=0; bool ready=false;
    portTASK_USES_FLOATING_POINT();
    trace_values(1,DBG_TASK,2,3,0,0,0,0);
    unsigned metal_count=0,coil_count=0; uint8_t failed=0;
    for (;;) {
        xEventGroupWaitBits(events,RUNNING,pdFALSE,pdFALSE,portMAX_DELAY);
        ExamState s=state_get(); if (!s.running) continue;
        const TickType_t start=xTaskGetTickCount();
        if (s.id!=active_id) {
            metal_count=coil_count=0;failed=0;
            memset(&stm_window,0,sizeof stm_window);stm_streak=stm_streak_max=stm_exam_requests=stm_exam_replies=0;
        }
        if (s.id!=active_id || !ready) { ready=radio_init()!=0; active_id=s.id; nrf_snapshot(0); }
        if (!ready) {
            log_line("{\"kind\":\"debug\",\"message\":\"nRF init failed\"}");
            trace_values(1,DBG_STM_ERROR,4,0,0,0,0,0);
        } else {
            if (metal_count>=SAMPLE_TARGET && coil_count>=SAMPLE_TARGET) {
                metal_count=coil_count=0;failed=0;
            }
            const uint8_t mode=pick_sensor(metal_count,coil_count,failed);
            RadioPacket request={0},response={0};
            request.magic=PROTOCOL_MAGIC; request.type=RADIO_POLL;
            request.sequence=++sequence; request.session=(uint8_t)s.id; request.mode=mode;
            request.metal_count=(uint8_t)metal_count; request.coil_count=(uint8_t)coil_count;
            request.flags=failed; /* STM32 validates the same pick_sensor() choice. */
            trace_values(1,DBG_STM_TX,request.session,request.sequence,mode,metal_count,coil_count,failed);
            const bool got=measurement(&request,&response);
            bool valid=got && (response.flags&VALID),filter_valid=false;
            if(got&&!valid){++stm_window.invalid;trace_values(1,DBG_STM_ERROR,3,request.sequence,mode,0,stm_last_reply_ms,0);}
            uint32_t energy=0;
            if (valid && mode==COIL) { energy=coil_mean_energy(&response,&filter_valid); valid=filter_valid; }
            failed=valid?0:mode;
            /* Count requests, not successes: a sensor that keeps failing still finishes its 6 turns,
             * so the other sensor is not starved (metal and coil keep alternating every second).
             * The STM32 recomputes pick_sensor() from these counts, so it stays in step. */
            if (mode==METAL) ++metal_count;
            if (mode==COIL) ++coil_count;
            const bool hit=valid && (mode==COIL ? energy>=COIL_ENERGY_THRESHOLD : (response.flags&HIT)!=0);
            ExamState current=state_get();
            if (current.running && current.id==s.id)
                log_line("{\"kind\":\"sensor\",\"exam_id\":%lu,\"elapsed_ms\":%lu,\"sensor\":\"%s\",\"valid\":%s,\"hit\":%s,\"energy\":%lu}",
                    (unsigned long)s.id,(unsigned long)ticks_ms(xTaskGetTickCount()-s.start),
                    mode==COIL?"coil":"metal",valid?"true":"false",hit?"true":"false",(unsigned long)energy);
            stm_stats_flush();
        }
        /* Continuous ESP listening no longer implies mutual exclusion with nRF.
         * Measure RF coexistence; do not claim an rf_done response means radio silence. */
        const TickType_t spent=xTaskGetTickCount()-start;
        if (spent<pdMS_TO_TICKS(COIL_PERIOD_MS)) vTaskDelay(pdMS_TO_TICKS(COIL_PERIOD_MS)-spent);
    }
}

static void dump_one_trend(unsigned slot) {
    const WifiTrend *t=&trend[slot];
    for (unsigned i=0;i<TREND_MINUTES;++i) {
        const MinuteStats *m=&t->minutes[i]; if (!m->reports) continue;
        dump_line("{\"kind\":\"wifi_minute\",\"exam_id\":%lu,\"slot\":%u,\"alias\":\"%08lx\",\"minute\":%u,\"reports\":%lu,\"valid\":%lu,\"mean_count_per_snapshot\":%.2f,\"min_count\":%lu,\"max_count\":%lu,\"mean_ba\":%.2f,\"mean_duration_sum_us\":%.2f}",
            (unsigned long)t->exam_id,slot,(unsigned long)ap_alias[slot],i,(unsigned long)m->reports,(unsigned long)m->valid_reports,
            m->valid_reports?(double)m->snapshot_count_sum/m->valid_reports:0,
            (unsigned long)m->min_count,(unsigned long)m->max_count,
            m->valid_reports?(double)m->snapshot_ba_sum/m->valid_reports:0,
            m->valid_reports?(double)m->snapshot_duration_sum_us/m->valid_reports:0);
    }
}
static void dump_minutes(void) {
    for(unsigned slot=0;slot<3;++slot)dump_one_trend(slot);
    dump_line("{\"kind\":\"exam_summary\",\"exam_id\":%lu,\"reports\":%lu,\"valid\":%lu,\"invalid\":%lu,\"rx_errors\":%lu,\"rx_overflows\":%lu,\"report_overflows\":%lu,\"log_overflows\":%lu,\"debug_queue_drops\":%lu,\"debug_rate_drops\":%lu,\"total_bytes\":null,\"channel\":null,\"target\":null}",
        (unsigned long)trend[0].exam_id,(unsigned long)trend[0].reports,(unsigned long)trend[0].valid_reports,
        (unsigned long)trend[0].invalid_reports,(unsigned long)rx_errors,(unsigned long)rx_overflows,
        (unsigned long)report_overflows,(unsigned long)log_overflows,
        (unsigned long)debug_queue_drops,(unsigned long)debug_rate_drops);
}
static void analyze_one(unsigned slot,const WifiReport *r) {
    const TrendResult result=wifi_trend_add(&trend[slot],r);
    /* alias=00000000/slot=0 identifies the aggregate, not an AP. Channel remains unavailable.
     * TODO: add channel/ESP boot ID/exact window bounds when supplied by ESP32. */
    log_line("{\"kind\":\"wifi_trend\",\"exam_id\":%lu,\"elapsed_ms\":%lu,\"slot\":%u,\"alias\":\"%08lx\",\"valid\":%s,\"count\":%lu,\"data\":%lu,\"ba\":%lu,\"duration_sum_us\":%lu,\"baseline\":%.2f,\"ready\":%s,\"delta\":%.2f,\"unusual_activity\":%s,\"period_valid\":%s,\"period_ms\":%.1f,\"correlation\":%.3f,\"time_basis\":\"ps_receipt_approx\",\"bytes\":null,\"channel\":null}",
        (unsigned long)r->exam_id,(unsigned long)r->elapsed_ms,slot,(unsigned long)ap_alias[slot],r->valid?"true":"false",
        (unsigned long)r->count,(unsigned long)r->data,(unsigned long)r->ba,(unsigned long)r->duration_sum_us,
        result.baseline,result.baseline_ready?"true":"false",result.delta,result.unusual_activity?"true":"false",
        result.period_valid?"true":"false",result.period_ms,result.correlation);
}
static void analysis_task(void *unused) {
    (void)unused; WifiBatch batch;
    /* This task uses double/sqrt/float printf. Preserve its FPU context across preemption. */
    portTASK_USES_FLOATING_POINT();
    trace_values(1,DBG_TASK,3,2,0,0,0,0);
    for (;;) {
        const ExamState current=state_get();
        if (trend[0].exam_id!=current.id) {
            for(unsigned slot=0;slot<3;++slot){wifi_trend_reset(&trend[slot],current.id);ap_alias[slot]=0;}
        }
        if (xQueueReceive(reports,&batch,pdMS_TO_TICKS(100))==pdPASS) {
            const WifiReport *r=&batch.aggregate;
            if (r->exam_id!=trend[0].exam_id) continue;
            analyze_one(0,r);
            for(unsigned slot=1;slot<=2;++slot) {
                const ApSnapshot *ap=&batch.ap[slot-1];
                if(!ap->present && !ap_alias[slot])continue; /* legacy aggregate-only firmware */
                if(ap->present && ap->learned && ap->alias!=ap_alias[slot]) {
                    if(ap_alias[slot])dump_one_trend(slot); /* preserve prior identity in PC logs */
                    wifi_trend_reset(&trend[slot],r->exam_id); ap_alias[slot]=ap->alias;
                }
                WifiReport single=*r;
                single.valid=r->valid && ap->present && ap->learned;
                single.count=ap->count;single.data=ap->data;single.ba=ap->ba;single.duration_sum_us=ap->duration_sum_us;
                single.dropped=0; /* current ESP reports dropped only for the combined header queue */
                analyze_one(slot,&single);
            }
        }
        /* Dump only after pending samples are processed, without blocking UART reception. */
        if (!uxQueueMessagesWaiting(reports) && ulTaskNotifyTake(pdTRUE,0)) {
            dump_minutes();
            xSemaphoreTake(state_lock,portMAX_DELAY);
            if (!exam.running) exam.ending=false;
            xSemaphoreGive(state_lock);
        }
    }
}
static void command(char c) {
    if(c=='Q' || c=='V' || c=='R'){
        debug_level=c=='Q'?0u:c=='V'?1u:2u;
        log_line("{\"kind\":\"debug_config\",\"level\":%lu,\"debug_bytes_per_second\":%u}",(unsigned long)debug_level,DEBUG_BYTES_PER_SECOND);
        return;
    }
    bool started=false,stopped=false;
    xSemaphoreTake(state_lock,portMAX_DELAY);
    if (c=='S' && !exam.running && !exam.ending) {
        exam.running=true; ++exam.id; exam.start=xTaskGetTickCount(); started=true;
    } else if (c=='E' && exam.running) { exam.running=false; exam.ending=true; stopped=true; }
    const uint32_t id=exam.id; const bool was_running=exam.running,was_ending=exam.ending; xSemaphoreGive(state_lock);
    const char *ignored=NULL;
    if (c=='S' && !started) ignored=was_running?"exam already running; press E first":"previous exam summary still being sent; press S again after the summary";
    else if (c=='E' && !stopped) ignored=was_ending?"exam already ending":"no exam running";
    else if (c=='D' && was_running) ignored="summary is available after E";
    if (ignored) log_line("{\"kind\":\"debug\",\"tag\":\"CMD\",\"command\":\"%c\",\"accepted\":false,\"exam_id\":%lu,\"message\":\"%s\"}",c,(unsigned long)id,ignored);
    if (started) { xEventGroupSetBits(events,RUNNING); log_line("{\"kind\":\"exam\",\"state\":\"running\",\"exam_id\":%lu}",(unsigned long)id); }
    if (stopped) {
        xEventGroupClearBits(events,RUNNING); xTaskNotifyGive(analysis_handle);
        log_line("{\"kind\":\"exam\",\"state\":\"stopped\",\"exam_id\":%lu}",(unsigned long)id);
    }
    if (c=='D' && !state_get().running) xTaskNotifyGive(analysis_handle);
}
static bool pc_try_write(void *unused,uint8_t byte) {
    (void)unused;
    if(XUartPs_IsTransmitFull(PC_UART_BASE))return false;
    XUartPs_WriteReg(PC_UART_BASE,XUARTPS_FIFO_OFFSET,byte);return true;
}
static void console_task(void *unused) {
    (void)unused; LogLine line;DebugEvent event;
    DebugTxFrame tx={0};
    DebugBudget budget;debug_budget_init(&budget,ticks_ms(xTaskGetTickCount()));
    uint32_t last_health=ticks_ms(xTaskGetTickCount());
    portTASK_USES_FLOATING_POINT();
    trace_values(1,DBG_TASK,4,1,0,0,0,0);
    log_line("{\"kind\":\"ready\",\"commands\":\"S=start E=end D=dump V=flow R=raw Q=quiet\"}");
    for (;;) {
        for(unsigned i=0;i<32 && XUartPs_IsReceiveData(PC_UART_BASE);++i)
            command((char)XUartPs_RecvByte(PC_UART_BASE));
        ExamState s=state_get();
        if (s.running && ticks_ms(xTaskGetTickCount()-s.start)>=EXAM_DURATION_MS) command('E');
        const uint32_t now=ticks_ms(xTaskGetTickCount());
        if(!tx.length){
            if(now-last_health>=DEBUG_HEALTH_MS){
                last_health=now;
                const int n=snprintf(line.text,sizeof line.text,
                    "{\"kind\":\"health\",\"ms\":%lu,\"debug_level\":%lu,\"uart_rx_bytes\":%lu,\"uart_errors\":%lu,\"rx_overflows\":%lu,\"rx_pending\":%lu,\"report_drops\":%lu,\"result_log_drops\":%lu,\"debug_queue_drops\":%lu,\"debug_rate_drops\":%lu,\"debug_format_drops\":%lu}",
                    (unsigned long)now,(unsigned long)debug_level,(unsigned long)rx_bytes,
                    (unsigned long)rx_errors,(unsigned long)rx_overflows,(unsigned long)uxQueueMessagesWaiting(esp_rx),
                    (unsigned long)report_overflows,(unsigned long)log_overflows,(unsigned long)debug_queue_drops,
                    (unsigned long)debug_rate_drops,(unsigned long)debug_format_drops);
                if(n>0 && (size_t)n<sizeof line.text)tx.length=(size_t)n;
            } else if(xQueueReceive(logs,&line,0)==pdPASS)tx.length=strlen(line.text);
            else for(unsigned scanned=0;scanned<4 && xQueueReceive(debug_events,&event,0)==pdPASS;++scanned){
                if(!debug_level)continue;
                if(debug_level<2 && event.code==DBG_RAW)continue;
                if(debug_level<2 && event.code==DBG_PL)event.f=0;
                const size_t n=debug_format(&event,line.text,sizeof line.text);
                if(!n){++debug_format_drops;continue;}
                if(!debug_budget_take(&budget,now,n+1)){++debug_rate_drops;continue;}
                tx.length=n;break;
            }
        }
        /* Never spin on the PC UART. Keep each record intact; check commands every tick.
         * Acquisition IRQs/tasks can preempt this lowest-priority task at any time. */
        debug_tx_pump(&tx,line.text,PC_TX_BYTES_PER_TICK,pc_try_write,NULL);
        vTaskDelay(1);
    }
}
int main(void) {
    boot_stage=1;
    static XUartPs pc;
#if defined(SDT)
    XUartPs_Config *cfg=XUartPs_LookupConfig(PC_UART_BASE);
#else
    XUartPs_Config *cfg=XUartPs_LookupConfig(XPAR_XUARTPS_0_DEVICE_ID);
#endif
    if (!cfg || cfg->BaseAddress!=PC_UART_BASE){boot_stage=91;return 1;}
    if(XUartPs_CfgInitialize(&pc,cfg,PC_UART_BASE)!=XST_SUCCESS ||
       XUartPs_SetBaudRate(&pc,115200)!=XST_SUCCESS){boot_stage=92;return 1;}
    boot_stage=2;
    boot_write("{\"kind\":\"debug\",\"tag\":\"BOOT\",\"message\":\"[BOOT] main entered; reported after UART init\"}\n");
    boot_write("{\"kind\":\"debug\",\"tag\":\"INIT\",\"message\":\"[INIT] PC UART ready: 115200 8N1\"}\n");
    boot_stage=3;
    boot_write("{\"kind\":\"debug\",\"tag\":\"INIT\",\"message\":\"[INIT] access FPGA GPIO registers\"}\n");
    Xil_Out32(RADIO_IO_BASE,CSN); Xil_Out32(FILTER_IO_BASE,0);
    logs=xQueueCreate(16,sizeof(LogLine)); reports=xQueueCreate(32,sizeof(WifiBatch));
    debug_events=xQueueCreate(DEBUG_QUEUE_LENGTH,sizeof(DebugEvent));
    esp_rx=xQueueCreate(8192,1); state_lock=xSemaphoreCreateMutex(); events=xEventGroupCreate();
    if (!logs || !reports || !debug_events || !esp_rx || !state_lock || !events) {
        boot_stage=93;boot_write("{\"kind\":\"debug\",\"tag\":\"ERROR\",\"message\":\"queue/buffer allocation failed; check RTOS heap\"}\n");return 1;
    }
    boot_stage=4;
    boot_write("{\"kind\":\"debug\",\"tag\":\"INIT\",\"message\":\"[INIT] queues, stream buffer, mutex and events created\"}\n");
    /* Priorities: receive/parse 5 > sensor acquisition 3 > long analysis 2 > UI/logging 1.
     * CPU-heavy analysis can be preempted; all tasks block while idle. */
    if (xTaskCreate(analysis_task,"WiFi trend",4096,NULL,2,&analysis_handle)!=pdPASS ||
        xTaskCreate(console_task,"Console",1536,NULL,1,NULL)!=pdPASS ||
        xTaskCreate(coil_task,"Coil/metal",2048,NULL,3,NULL)!=pdPASS ||
        xTaskCreate(wifi_task,"ESP receive",2048,NULL,5,NULL)!=pdPASS) {
        boot_stage=94;boot_write("{\"kind\":\"debug\",\"tag\":\"ERROR\",\"message\":\"task creation failed; check RTOS heap\"}\n");return 1;
    }
    boot_stage=5;
    boot_write("{\"kind\":\"debug\",\"tag\":\"INIT\",\"message\":\"[INIT] FreeRTOS tasks created; starting scheduler\"}\n");
    vTaskStartScheduler();
    boot_stage=95;boot_write("{\"kind\":\"debug\",\"tag\":\"ERROR\",\"message\":\"scheduler returned unexpectedly\"}\n");return 1;
}
