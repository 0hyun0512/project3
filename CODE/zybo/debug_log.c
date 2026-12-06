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
        n=snprintf(out,size,"{\"kind\":\"debug\",\"tag\":\"STM_RX\",\"ms\":%lu,\"session\":%u,\"sequence\":%u,\"mode\":%u,\"flags\":%u,\"message\":\"mode 1=metal 2=coil; flags VALID=1 HIT=2\",\"samples\":[",
            (unsigned long)e->ms,r->session,r->sequence,r->mode,r->flags);
        size_t used=finish(n,size);if(!used)return 0;
        const unsigned count=r->mode==COIL?SAMPLE_COUNT:0;
        for(unsigned i=0;i<count;++i){n=snprintf(out+used,size-used,"%s%d",i?",":"",r->samples[i]);size_t added=finish(n,size-used);if(!added)return 0;used+=added;}
        n=snprintf(out+used,size-used,"]}");size_t added=finish(n,size-used);return added?used+added:0;
    }
    case DBG_STM_ERROR:
        n=snprintf(out,size,"{\"kind\":\"debug\",\"tag\":\"STM_ERROR\",\"ms\":%lu,\"reason\":%lu,\"sequence\":%lu,\"mode\":%lu,\"mismatched_replies\":%lu,\"message\":\"1=TX_failed 2=timeout 3=invalid_sensor_result 4=nRF_init_failed\"}",(unsigned long)e->ms,(unsigned long)e->a,(unsigned long)e->b,(unsigned long)e->c,(unsigned long)e->d);break;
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
