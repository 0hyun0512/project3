#include "debug_log.h"
#include "app_config.h"
#include <stdio.h>
#include <string.h>

void debug_tx_pump(DebugTxFrame *f,const char *text,unsigned max_bytes,DebugTryWrite write,void *context) {
    if(!f->length)return;
    for(unsigned i=0;i<max_bytes && f->position<=f->length;++i){
        const uint8_t byte=f->position<f->length?(uint8_t)text[f->position]:'\n';
        if(!write(context,byte))break;
        ++f->position;
    }
    if(f->position>f->length)f->length=f->position=0;
}

void debug_budget_init(DebugBudget *b,uint32_t now) {
    b->tokens=DEBUG_BYTES_PER_SECOND;b->last_ms=now;b->remainder=0;
}
bool debug_budget_take(DebugBudget *b,uint32_t now,size_t bytes) {
    const uint32_t elapsed=now-b->last_ms;
    const uint64_t credit=(uint64_t)elapsed*DEBUG_BYTES_PER_SECOND+b->remainder;
    const uint64_t available=(uint64_t)b->tokens+credit/1000u;
    b->tokens=available>=DEBUG_BYTES_PER_SECOND?DEBUG_BYTES_PER_SECOND:(uint32_t)available;
    b->remainder=available>=DEBUG_BYTES_PER_SECOND?0:(uint32_t)(credit%1000u);
    b->last_ms=now;
    if(bytes>b->tokens)return false;
    b->tokens-=(uint32_t)bytes;return true;
}
/* RadioTxResult in common/radio.h: 0=ACK_OK 1=ACK_MAX_RT (15 retries, no ACK) 2=ACK_TIMEOUT (no TX_DS/MAX_RT seen) */
static const char *tx_label(uint32_t code) {return code==0u?"ACK_OK":code==1u?"ACK_MAX_RT":"ACK_TIMEOUT";}
static size_t finish(int n,size_t capacity) {return n<0 || (size_t)n>=capacity?0:(size_t)n;}
static size_t escape(const char *s,char *out,size_t cap) {
    static const char hex[]="0123456789abcdef";
    size_t n=0;
    for(size_t i=0;i<DEBUG_RAW_SIZE && s[i];++i) {
        const unsigned char c=(unsigned char)s[i];
        const size_t need=(c<32 || c>=127)?6:(c=='"'||c=='\\'?2:1);
        if(n+need>=cap)return 0;
        if(c<32 || c>=127) {out[n++]='\\';out[n++]='u';out[n++]='0';out[n++]='0';out[n++]=hex[c>>4];out[n++]=hex[c&15];}
        else {if(need==2)out[n++]='\\';out[n++]=(char)c;}
    }
    out[n]=0;return n;
}
size_t debug_format(const DebugEvent *e,char *out,size_t size) {
    int n=-1;
    switch(e->code) {
    case DBG_TASK: {
        const char *names[]={"unknown","ESP receive","Coil/metal","WiFi analysis","Console"};
        const char *name=e->a<5?names[e->a]:names[0];
        n=snprintf(out,size,"{\"kind\":\"debug\",\"tag\":\"TASK\",\"ms\":%lu,\"task\":\"%s\",\"priority\":%lu,\"message\":\"task started\"}",(unsigned long)e->ms,name,(unsigned long)e->b);break;
    }
    case DBG_UART_TX:
        n=snprintf(out,size,"{\"kind\":\"debug\",\"tag\":\"UART_TX\",\"ms\":%lu,\"grant\":%lu,\"exam_id\":%lu,\"message\":\"ESP W+grant request sent\"}",(unsigned long)e->ms,(unsigned long)e->a,(unsigned long)e->b);break;
    case DBG_UART_DONE:
        n=snprintf(out,size,"{\"kind\":\"debug\",\"tag\":\"UART_DONE\",\"ms\":%lu,\"grant\":%lu,\"roundtrip_ms\":%lu,\"count\":%lu,\"data\":%lu,\"esp_reported_dropped\":%lu,\"ap_records\":%lu,\"message\":\"ESP reply decoded; forwarding to PS analysis\"}",(unsigned long)e->ms,(unsigned long)e->a,(unsigned long)e->b,(unsigned long)e->c,(unsigned long)e->d,(unsigned long)e->e,(unsigned long)e->f);break;
    case DBG_UART_ERROR:
        n=snprintf(out,size,"{\"kind\":\"debug\",\"tag\":\"UART_ERROR\",\"ms\":%lu,\"grant\":%lu,\"roundtrip_ms\":%lu,\"reason_flags\":%lu,\"rx_error_delta\":%lu,\"rx_overflow_delta\":%lu,\"message\":\"flags: 1=timeout 2=JSON/line 4=UART 8=ESP_not_ready 16=PS_report_queue_full\"}",(unsigned long)e->ms,(unsigned long)e->a,(unsigned long)e->b,(unsigned long)e->c,(unsigned long)e->d,(unsigned long)e->e);break;
    case DBG_AP:
        n=snprintf(out,size,"{\"kind\":\"debug\",\"tag\":\"ESP_AP\",\"ms\":%lu,\"slot\":%lu,\"alias\":\"%08lx\",\"learned\":%s,\"count\":%lu,\"data\":%lu,\"ba\":%lu,\"duration_sum_us\":%lu,\"message\":\"AP fields decoded; duration is not measured airtime\"}",(unsigned long)e->ms,(unsigned long)e->a,(unsigned long)e->b,e->payload.radio.flags?"true":"false",(unsigned long)e->c,(unsigned long)e->d,(unsigned long)e->e,(unsigned long)e->f);break;
    case DBG_STM_TX:
        n=snprintf(out,size,"{\"kind\":\"debug\",\"tag\":\"STM_TX\",\"ms\":%lu,\"session\":%lu,\"sequence\":%lu,\"mode\":%lu,\"metal_count\":%lu,\"coil_count\":%lu,\"previous_failure\":%lu}",(unsigned long)e->ms,(unsigned long)e->a,(unsigned long)e->b,(unsigned long)e->c,(unsigned long)e->d,(unsigned long)e->e,(unsigned long)e->f);break;
    case DBG_STM_RX: {
        const RadioPacket *r=&e->payload.radio;
        n=snprintf(out,size,"{\"kind\":\"debug\",\"tag\":\"STM_RX\",\"ms\":%lu,\"session\":%u,\"sequence\":%u,\"mode\":%u,\"flags\":%u,\"reply_ms\":%lu,\"polls\":%lu,\"rpd_hits\":%lu,\"tx_ack\":%s,\"tx_result\":\"%s\",\"tx_retries\":%lu,\"message\":\"mode 1=metal 2=coil; flags VALID=1 HIT=2\",\"samples\":[",
            (unsigned long)e->ms,r->session,r->sequence,r->mode,r->flags,(unsigned long)e->a,(unsigned long)e->b,(unsigned long)e->c,e->d==0u?"true":"false",tx_label(e->d),(unsigned long)e->e);
        size_t used=finish(n,size);if(!used)return 0;
        const unsigned count=r->mode==COIL?SAMPLE_COUNT:0;
        for(unsigned i=0;i<count;++i){n=snprintf(out+used,size-used,"%s%d",i?",":"",r->samples[i]);size_t added=finish(n,size-used);if(!added)return 0;used+=added;}
        n=snprintf(out+used,size-used,"]}");size_t added=finish(n,size-used);return added?used+added:0;
    }
    case DBG_STM_ERROR:
        if(e->payload.pl.values[3]) { /* timeout with ACK information */
            n=snprintf(out,size,"{\"kind\":\"debug\",\"tag\":\"STM_ERROR\",\"ms\":%lu,\"reason\":%lu,\"sequence\":%lu,\"mode\":%lu,\"mismatched_replies\":%lu,\"wait_ms\":%lu,\"rpd_hits\":%lu,\"polls\":%lu,\"tx_ack\":%s,\"tx_result\":\"%s\",\"tx_retries\":%lu,\"message\":\"1=TX_failed 2=timeout 3=invalid_sensor_result 4=nRF_init_failed; tx_ack=false means the STM32 never acknowledged the request\"}",(unsigned long)e->ms,(unsigned long)e->a,(unsigned long)e->b,(unsigned long)e->c,(unsigned long)e->d,(unsigned long)e->e,(unsigned long)e->f,(unsigned long)e->payload.pl.values[0],e->payload.pl.values[1]==0u?"true":"false",tx_label(e->payload.pl.values[1]),(unsigned long)e->payload.pl.values[2]);break;
        }
        n=snprintf(out,size,"{\"kind\":\"debug\",\"tag\":\"STM_ERROR\",\"ms\":%lu,\"reason\":%lu,\"sequence\":%lu,\"mode\":%lu,\"mismatched_replies\":%lu,\"wait_ms\":%lu,\"rpd_hits\":%lu,\"polls\":%lu,\"message\":\"1=TX_failed 2=timeout 3=invalid_sensor_result 4=nRF_init_failed\"}",(unsigned long)e->ms,(unsigned long)e->a,(unsigned long)e->b,(unsigned long)e->c,(unsigned long)e->d,(unsigned long)e->e,(unsigned long)e->f,(unsigned long)e->payload.pl.values[0]);break;
    case DBG_NRF_DIAG: {
        /* a=sequence (0 = right after radio_init), b=CONFIG, c=RF_CH, d=STATUS, e=FIFO_STATUS, f=consecutive timeouts;
         * values: 0=RF_SETUP 1=RX_PW_P0 2=EN_AA 3=EN_RXADDR 4=RX_ADDR_P0 is EXAM3 5=SETUP_RETR 6=OBSERVE_TX */
        const uint32_t *v=e->payload.pl.values;
        const bool ok=e->c==76u && v[1]==sizeof(RadioPacket) && v[4] && (e->b&0x0au)==0x0au && v[2]==1u && (v[5]&0x0fu)==0x0fu;
        n=snprintf(out,size,"{\"kind\":\"debug\",\"tag\":\"NRF_DIAG\",\"ms\":%lu,\"sequence\":%lu,\"config_ok\":%s,\"config\":%lu,\"rf_ch\":%lu,\"rf_setup\":%lu,\"status\":%lu,\"fifo_status\":%lu,\"payload_width\":%lu,\"en_aa\":%lu,\"en_rxaddr\":%lu,\"address_ok\":%s,\"setup_retr\":%lu,\"observe_tx\":%lu,\"consecutive_timeouts\":%lu,\"message\":\"Zybo-side nRF registers; config_ok=false means this module lost its settings (reset or brown-out)\"}",
            (unsigned long)e->ms,(unsigned long)e->a,ok?"true":"false",(unsigned long)e->b,(unsigned long)e->c,(unsigned long)v[0],(unsigned long)e->d,(unsigned long)e->e,(unsigned long)v[1],(unsigned long)v[2],(unsigned long)v[3],v[4]?"true":"false",(unsigned long)v[5],(unsigned long)v[6],(unsigned long)e->f);break;
    }
    case DBG_STM_STATS: {
        /* a=requests b=replies c=timeouts d=invalid e=avg reply ms f=max reply ms;
         * values: 0=requests not ACKed 1=RPD % of polls 2=current timeout streak 3=longest streak 4=exam requests 5=exam replies 6=retransmissions */
        const uint32_t *v=e->payload.pl.values;
        n=snprintf(out,size,"{\"kind\":\"debug\",\"tag\":\"STM_STATS\",\"ms\":%lu,\"requests\":%lu,\"replies\":%lu,\"timeouts\":%lu,\"invalid\":%lu,\"tx_no_ack\":%lu,\"avg_reply_ms\":%lu,\"max_reply_ms\":%lu,\"rpd_percent\":%lu,\"consecutive_timeouts\":%lu,\"longest_timeout_streak\":%lu,\"exam_requests\":%lu,\"exam_replies\":%lu,\"tx_retries\":%lu,\"message\":\"STM32 radio link over the last requests; rpd = channel 76 power above -64 dBm while listening\"}",
            (unsigned long)e->ms,(unsigned long)e->a,(unsigned long)e->b,(unsigned long)e->c,(unsigned long)e->d,(unsigned long)v[0],(unsigned long)e->e,(unsigned long)e->f,(unsigned long)v[1],(unsigned long)v[2],(unsigned long)v[3],(unsigned long)v[4],(unsigned long)v[5],(unsigned long)v[6]);break;
    }
    case DBG_PL: {
        n=snprintf(out,size,"{\"kind\":\"debug\",\"tag\":\"PL_RESULT\",\"ms\":%lu,\"valid\":%s,\"mean_energy\":%lu,\"threshold\":%lu,\"retained_samples\":%lu,\"processing_ms\":%lu,\"message\":\"FIR history reset; skip first 4; uint64 accumulation\",\"raw_energies\":[",
            (unsigned long)e->ms,e->a?"true":"false",(unsigned long)e->b,(unsigned long)e->c,(unsigned long)e->d,(unsigned long)e->e);
        size_t used=finish(n,size);if(!used)return 0;
        for(unsigned i=0;i<e->f && i<SAMPLE_COUNT;++i){n=snprintf(out+used,size-used,"%s%lu",i?",":"",(unsigned long)e->payload.pl.values[i]);size_t added=finish(n,size-used);if(!added)return 0;used+=added;}
        n=snprintf(out+used,size-used,"]}");size_t added=finish(n,size-used);return added?used+added:0;
    }
    case DBG_RAW: {
        char escaped[DEBUG_RAW_SIZE*6+1]; /* Preserve arbitrary UART bytes as valid ASCII JSON. */
        if(!escape(e->payload.raw,escaped,sizeof escaped) && e->payload.raw[0])return 0;
        n=snprintf(out,size,"{\"kind\":\"debug\",\"tag\":\"ESP_RAW\",\"ms\":%lu,\"grant\":%lu,\"truncated\":%s,\"raw_encoding\":\"bytes-as-U00xx\",\"line\":\"%s\"}",(unsigned long)e->ms,(unsigned long)e->a,e->b?"true":"false",escaped);break;
    }
    default:return 0;
    }
    return finish(n,size);
}
