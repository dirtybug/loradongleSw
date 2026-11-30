#include "DebugUart.h"
#include "AppAssert.h"
#if defined(LORA_DEBUG) && defined(__ARMCC_VERSION)
#include "cmsis_compiler.h"
#endif
#include <stdio.h>

/* ============================================================================
 * Defines & local types
 * ========================================================================== */

typedef struct {
    debug_uart_sink_t sink;
#if defined(LORA_DEBUG)
    debug_uart_sink_t panic_sink;
#endif
} debug_uart_ctx_t;

/* ============================================================================
 * Static variables
 * ========================================================================== */

static debug_uart_ctx_t s_debug_uart;

/* ============================================================================
 * Static function declarations
 * ========================================================================== */

#if defined(__MICROLIB)
extern int DebugUart_MicroVsnprintf(char *buffer, size_t capacity,
                                    const char *format, va_list args) __asm__("__2vsnprintf$5");
#endif

/* ============================================================================
 * Static functions
 * ========================================================================== */

/* None */

/* ============================================================================
 * Extern functions
 * ========================================================================== */

void DebugUart_SetSink(debug_uart_sink_t sink)
{
    s_debug_uart.sink = sink;
}

#if defined(LORA_DEBUG)
void DebugUart_SetPanicSink(debug_uart_sink_t sink)
{
    s_debug_uart.panic_sink = sink;
}

void DebugUart_AssertFail(const char *file, uint32_t line)
{
    char buffer[DEBUG_UART_MAX_LINE + 1U];
    int count = DebugUart_Format(buffer, (uint16_t)sizeof(buffer),
                                 "ASSERT %s:%lu\r\n", file, (unsigned long)line);
    if (count > 0) {
        uint16_t length = (uint16_t)count;
        if ((uint32_t)count > DEBUG_UART_MAX_LINE) {
            length = DEBUG_UART_MAX_LINE;
        }
        if (s_debug_uart.panic_sink != NULL) {
            (void)s_debug_uart.panic_sink(buffer, length);
        } else if (s_debug_uart.sink != NULL) {
            (void)s_debug_uart.sink(buffer, length);
        }
    }
#if defined(__ARMCC_VERSION)
    __BKPT(0);
#endif
    for (;;) {
    }
}
#endif

int DebugUart_VFormat(char *buffer, uint16_t capacity, const char *format, va_list args)
{
    APP_ASSERT((buffer != NULL) && (format != NULL) && (capacity > 0U));
    if ((buffer == NULL) || (format == NULL) || (capacity == 0U)) {
        return -1;
    }
#if defined(__MICROLIB)
    return DebugUart_MicroVsnprintf(buffer, (size_t)capacity, format, args);
#elif defined(__ARMCC_VERSION)
    return _vsnprintf(buffer, (size_t)capacity, format, args);
#else
    return vsnprintf(buffer, (size_t)capacity, format, args);
#endif
}

int DebugUart_Format(char *buffer, uint16_t capacity, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int result = DebugUart_VFormat(buffer, capacity, format, args);
    va_end(args);
    return result;
}

int DebugUart_VPrintf(const char *format, va_list args)
{
    APP_ASSERT(format != NULL);
    if ((format == NULL) || (s_debug_uart.sink == NULL)) {
        return -1;
    }

    char buffer[DEBUG_UART_MAX_LINE + 1U];
    int count = DebugUart_VFormat(buffer, (uint16_t)sizeof(buffer), format, args);
    if (count <= 0) {
        return count;
    }

    uint16_t length = (uint16_t)count;
    if ((uint32_t)count > DEBUG_UART_MAX_LINE) {
        length = DEBUG_UART_MAX_LINE;
    }
    bool sent = s_debug_uart.sink(buffer, length);
    if (!sent) {
        return -1;
    }
    return count;
}

int DebugUart_Printf(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int result = DebugUart_VPrintf(format, args);
    va_end(args);
    return result;
}
