#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "debug_log.h"
#include "app_config.h"
typedef struct { char out[32768];size_t n,space; } MockUart;
static bool put(void *context,uint8_t b){
    MockUart *u=context;if(!u->space)return false;
    assert(u->n<sizeof u->out);u->out[u->n++]=(char)b;--u->space;return true;
}
int main(void){
    DebugBudget b;debug_budget_init(&b,100);
    assert(debug_budget_take(&b,100,DEBUG_BYTES_PER_SECOND));
    assert(!debug_budget_take(&b,100,1));
    assert(debug_budget_take(&b,1100,DEBUG_BYTES_PER_SECOND));
    assert(!debug_budget_take(&b,1100,1));
    assert(!debug_budget_take(&b,1100,DEBUG_BYTES_PER_SECOND+1));
    debug_budget_init(&b,UINT32_MAX-10);
    assert(debug_budget_take(&b,UINT32_MAX-10,DEBUG_BYTES_PER_SECOND));
    assert(debug_budget_take(&b,9,81));assert(!debug_budget_take(&b,9,1));
    debug_budget_init(&b,0);uint64_t admitted=0;
    for(uint32_t ms=0;ms<10000;++ms){
        if(debug_budget_take(&b,ms,500))admitted+=500;
        assert(admitted <= DEBUG_BYTES_PER_SECOND+(uint64_t)ms*DEBUG_BYTES_PER_SECOND/1000u);
    }

    /* A chunk boundary exactly at the final text byte must retain its pending newline. */
    MockUart u={0};u.space=16;DebugTxFrame f={16,0};
    debug_tx_pump(&f,"0123456789abcdef",16,put,&u);
    assert(f.length==16 && f.position==16 && u.n==16);
    debug_tx_pump(&f,"0123456789abcdef",16,put,&u); /* full UART: bounded return, no progress */
    assert(f.position==16 && u.n==16);
    u.space=1;debug_tx_pump(&f,"0123456789abcdef",16,put,&u);
    assert(!f.length && !f.position && u.n==17 && u.out[16]=='\n');
    for(unsigned length=1;length<DEBUG_LINE_SIZE;++length){
        char text[DEBUG_LINE_SIZE];memset(text,'x',length);text[length]=0;
        memset(&u,0,sizeof u);f.length=length;f.position=0;
        unsigned attempts=0;
        while(f.length){
            u.space=(attempts++%3)?7:0;
            const size_t before=u.n;
            debug_tx_pump(&f,text,16,put,&u);
            assert(u.n-before<=16 && attempts<1000);
        }
        assert(u.n==length+1 && u.out[length]=='\n' && !memcmp(u.out,text,length));
    }
    char line[DEBUG_LINE_SIZE];DebugEvent e={0};
    for(int code=DBG_TASK;code<=DBG_RAW;++code){
        memset(&e,0,sizeof e);e.code=(DebugCode)code;e.ms=1234;
        e.a=e.b=e.c=e.d=e.e=e.f=UINT32_MAX;
        if(code==DBG_STM_RX){
            e.payload.radio.mode=COIL;e.payload.radio.flags=VALID;
            for(unsigned i=0;i<SAMPLE_COUNT;++i)e.payload.radio.samples[i]=(i%2)?2047:-2048;
        }else if(code==DBG_PL){for(unsigned i=0;i<SAMPLE_COUNT;++i)e.payload.pl.values[i]=UINT32_MAX;}
        else if(code==DBG_RAW){const char raw[]="{\"kind\":\"packet\",\"path\":\"a\\b\"}\t\r\n";memcpy(e.payload.raw,raw,sizeof raw);}
        const size_t n=debug_format(&e,line,sizeof line);assert(n && n<sizeof line);
        assert(line[n]==0 && !strchr(line,'\n') && !strchr(line,'\r'));
        puts(line); /* parsed independently by check_debug_json.py */
        char tiny[8];assert(!debug_format(&e,tiny,sizeof tiny));
    }
    memset(&e,0,sizeof e);e.code=DBG_RAW;e.ms=1234;
    {const unsigned char invalid=255;memcpy(e.payload.raw,&invalid,1);}e.payload.raw[1]=0;
    assert(debug_format(&e,line,sizeof line) && strstr(line,"\\u00ff"));puts(line);
    e.code=(DebugCode)999;assert(!debug_format(&e,line,sizeof line));
    fprintf(stderr,"PASS: rate limit, wraparound, full FIFO, all frame sizes, newline preservation, typed JSON formatting\n");
    return 0;
}
