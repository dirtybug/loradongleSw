#ifndef GPIO_IO_H
#define GPIO_IO_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    GPIO_MCU_LED = 0,
    GPIO_USB_SUSP,
    GPIO_USB_PWREN_N,
    GPIO_433_NSS,
    GPIO_433_PWR,
    GPIO_433_BUSY,
    GPIO_433_RESET,
    GPIO_433_RXEN,
    GPIO_433_TXEN,
    GPIO_433_SCK,
    GPIO_433_MISO,
    GPIO_433_MOSI,
    GPIO_868_NSS,
    GPIO_868_PWR,
    GPIO_868_BUSY,
    GPIO_868_RESET,
    GPIO_868_RXEN,
    GPIO_868_TXEN,
    GPIO_868_SCK,
    GPIO_868_MISO,
    GPIO_868_MOSI,
    GPIO_PIN_COUNT
} gpio_id_t;

/* GPIO & EXTI hardware abstraction layer (implemented with STM32 LL; stubbed in SIL). */
void GpioIo_Write(gpio_id_t pin, bool high);
bool GpioIo_Read(gpio_id_t pin);
bool GpioIo_ReadOutput(gpio_id_t pin);
void GpioIo_SetAnalog(gpio_id_t pin);
void GpioIo_SetOutput(gpio_id_t pin, bool high_speed);
void GpioIo_SetAltFunc(gpio_id_t pin, uint32_t af);
void GpioIo_EnableFallingIrq(gpio_id_t pin);
bool GpioIo_ClearFallingIrq(gpio_id_t pin);

#endif
