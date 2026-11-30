#ifndef APP_ASSERT_H
#define APP_ASSERT_H

#include <stddef.h>
#include <stdint.h>

#if defined(LORA_DEBUG)
#if !defined(__FILE_NAME__)
#define __FILE_NAME__ __FILE__
#endif
void DebugUart_AssertFail(const char *file, uint32_t line) __attribute__((noreturn));
#define APP_ASSERT(expr)                                             \
    do {                                                             \
        if (!(expr)) {                                               \
            DebugUart_AssertFail(__FILE_NAME__, (uint32_t)__LINE__); \
        }                                                            \
    } while (0)
#else
#define APP_ASSERT(expr) ((void)sizeof(expr))
#endif

#endif
