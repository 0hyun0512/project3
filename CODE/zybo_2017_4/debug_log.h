#ifndef DEBUG_LOG_H
#define DEBUG_LOG_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../common/protocol.h"
enum { DEBUG_RAW_SIZE=256, DEBUG_LINE_SIZE=768 };
typedef enum {
    DBG_TASK, DBG_UART_TX, DBG_UART_DONE, DBG_UART_ERROR, DBG_AP,
    DBG_STM_TX, DBG_STM_RX, DBG_STM_ERROR, DBG_PL, DBG_RAW,
    DBG_NRF_DIAG, DBG_STM_STATS /* local 2017.4 additions: nRF register snapshot, STM32 link statistics */
} DebugCode;
typedef struct {
    uint32_t ms;
    DebugCode code;
    uint32_t a,b,c,d,e,f;
    union {
        char raw[DEBUG_RAW_SIZE];
        RadioPacket radio;
        struct { uint32_t values[SAMPLE_COUNT]; } pl;
    } payload;
} DebugEvent;
typedef struct { uint32_t tokens,last_ms,remainder; } DebugBudget;
typedef struct { size_t length,position; } DebugTxFrame;
typedef bool (*DebugTryWrite)(void *context,uint8_t byte);
/* A full UART leaves the frame unchanged; at most max_bytes are attempted per call. */
void debug_tx_pump(DebugTxFrame *frame,const char *text,unsigned max_bytes,DebugTryWrite write,void *context);
void debug_budget_init(DebugBudget *b,uint32_t now);
bool debug_budget_take(DebugBudget *b,uint32_t now,size_t bytes);
/* Called only by the low-priority console; 0 means truncated/unsupported event. */
size_t debug_format(const DebugEvent *e,char *out,size_t size);
#endif
