#ifndef DEBUG_UART_H
#define DEBUG_UART_H

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>

#define DEBUG_UART_MAX_LINE 128U

typedef bool (*debug_uart_sink_t)(const char *data, uint16_t length);

/* Peripheral-independent formatting protocol. Register a sink (e.g. from debug_log). */
void DebugUart_SetSink(debug_uart_sink_t sink);
#if defined(LORA_DEBUG)
void DebugUart_SetPanicSink(debug_uart_sink_t sink);
void DebugUart_AssertFail(const char *file, uint32_t line) __attribute__((noreturn));
#endif
int DebugUart_VFormat(char *buffer, uint16_t capacity, const char *format, va_list args);
int DebugUart_Format(char *buffer, uint16_t capacity, const char *format, ...)
    __attribute__((format(printf, 3, 4)));
int DebugUart_VPrintf(const char *format, va_list args);
int DebugUart_Printf(const char *format, ...) __attribute__((format(printf, 1, 2)));

#endif
