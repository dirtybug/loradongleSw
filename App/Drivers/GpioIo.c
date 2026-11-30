#include "GpioIo.h"
#include "main.h"
#include <stddef.h>

/* ============================================================================
 * Defines & local types
 * ========================================================================== */

#define GPIO_PORT_STRIDE  0x400UL
#define GPIO_PORT_IDX(p)  ((uint8_t)(((uintptr_t)(p) - (uintptr_t)GPIOA_BASE) / GPIO_PORT_STRIDE))
#define GPIO_SPEC(p, m)   { GPIO_PORT_IDX(p), (uint16_t)(m) }

typedef struct {
    uint8_t port_idx;
    uint16_t pin;
} gpio_desc_t;

/* ============================================================================
 * Static variables
 * ========================================================================== */

static const gpio_desc_t gpio_map[GPIO_PIN_COUNT] = {
    [GPIO_MCU_LED]     = GPIO_SPEC(MCU_LED_GPIO_Port,     MCU_LED_Pin),
    [GPIO_USB_SUSP]    = GPIO_SPEC(USB_SUSP_GPIO_Port,    USB_SUSP_Pin),
    [GPIO_USB_PWREN_N] = GPIO_SPEC(USB_PWREN_N_GPIO_Port, USB_PWREN_N_Pin),
    [GPIO_433_NSS]     = GPIO_SPEC(A_NSS_GPIO_Port,       A_NSS_Pin),
    [GPIO_433_PWR]     = GPIO_SPEC(RF433_EN_GPIO_Port,    RF433_EN_Pin),
    [GPIO_433_BUSY]    = GPIO_SPEC(A_BUSY_GPIO_Port,      A_BUSY_Pin),
    [GPIO_433_RESET]   = GPIO_SPEC(A_RESET_GPIO_Port,     A_RESET_Pin),
    [GPIO_433_RXEN]    = GPIO_SPEC(A_RXEN_GPIO_Port,      A_RXEN_Pin),
    [GPIO_433_TXEN]    = GPIO_SPEC(A_TXEN_GPIO_Port,      A_TXEN_Pin),
    [GPIO_433_SCK]     = GPIO_SPEC(A_SCK_GPIO_Port,       A_SCK_Pin),
    [GPIO_433_MISO]    = GPIO_SPEC(A_MISO_GPIO_Port,      A_MISO_Pin),
    [GPIO_433_MOSI]    = GPIO_SPEC(A_MOSI_GPIO_Port,      A_MOSI_Pin),
    [GPIO_868_NSS]     = GPIO_SPEC(B_NSS_GPIO_Port,       B_NSS_Pin),
    [GPIO_868_PWR]     = GPIO_SPEC(RF868_EN_GPIO_Port,    RF868_EN_Pin),
    [GPIO_868_BUSY]    = GPIO_SPEC(B_BUSY_GPIO_Port,      B_BUSY_Pin),
    [GPIO_868_RESET]   = GPIO_SPEC(B_RESET_GPIO_Port,     B_RESET_Pin),
    [GPIO_868_RXEN]    = GPIO_SPEC(B_RXEN_GPIO_Port,      B_RXEN_Pin),
    [GPIO_868_TXEN]    = GPIO_SPEC(B_TXEN_GPIO_Port,      B_TXEN_Pin),
    [GPIO_868_SCK]     = GPIO_SPEC(B_SCK_GPIO_Port,       B_SCK_Pin),
    [GPIO_868_MISO]    = GPIO_SPEC(B_MISO_GPIO_Port,      B_MISO_Pin),
    [GPIO_868_MOSI]    = GPIO_SPEC(B_MOSI_GPIO_Port,      B_MOSI_Pin)
};

/* ============================================================================
 * Static function declarations
 * ========================================================================== */

static bool GpioIo_Resolve(gpio_id_t pin, GPIO_TypeDef **port, uint32_t *mask);

/* ============================================================================
 * Static functions
 * ========================================================================== */

static bool GpioIo_Resolve(gpio_id_t pin, GPIO_TypeDef **port, uint32_t *mask)
{
    if ((uint32_t)pin >= (uint32_t)GPIO_PIN_COUNT) {
        return false;
    }
    *port = (GPIO_TypeDef *)(GPIOA_BASE + ((uintptr_t)gpio_map[pin].port_idx * GPIO_PORT_STRIDE));
    *mask = (uint32_t)gpio_map[pin].pin;
    return true;
}

/* ============================================================================
 * Extern functions
 * ========================================================================== */

void GpioIo_Write(gpio_id_t pin, bool high)
{
    GPIO_TypeDef *port;
    uint32_t mask;
    bool valid = GpioIo_Resolve(pin, &port, &mask);
    if (!valid) {
        return;
    }
    if (high) {
        LL_GPIO_SetOutputPin(port, mask);
    } else {
        LL_GPIO_ResetOutputPin(port, mask);
    }
}

bool GpioIo_Read(gpio_id_t pin)
{
    GPIO_TypeDef *port;
    uint32_t mask;
    bool valid = GpioIo_Resolve(pin, &port, &mask);
    if (!valid) {
        return false;
    }
    return LL_GPIO_IsInputPinSet(port, mask) != 0U;
}

bool GpioIo_ReadOutput(gpio_id_t pin)
{
    GPIO_TypeDef *port;
    uint32_t mask;
    bool valid = GpioIo_Resolve(pin, &port, &mask);
    if (!valid) {
        return false;
    }
    return LL_GPIO_IsOutputPinSet(port, mask) != 0U;
}

void GpioIo_SetAnalog(gpio_id_t pin)
{
    GPIO_TypeDef *port;
    uint32_t mask;
    bool valid = GpioIo_Resolve(pin, &port, &mask);
    if (valid) {
        LL_GPIO_SetPinPull(port, mask, LL_GPIO_PULL_NO);
        LL_GPIO_SetPinMode(port, mask, LL_GPIO_MODE_ANALOG);
    }
}

void GpioIo_SetOutput(gpio_id_t pin, bool high_speed)
{
    GPIO_TypeDef *port;
    uint32_t mask;
    bool valid = GpioIo_Resolve(pin, &port, &mask);
    if (valid) {
        uint32_t speed = LL_GPIO_SPEED_FREQ_LOW;
        if (high_speed) {
            speed = LL_GPIO_SPEED_FREQ_HIGH;
        }
        LL_GPIO_SetPinOutputType(port, mask, LL_GPIO_OUTPUT_PUSHPULL);
        LL_GPIO_SetPinSpeed(port, mask, speed);
        LL_GPIO_SetPinPull(port, mask, LL_GPIO_PULL_NO);
        LL_GPIO_SetPinMode(port, mask, LL_GPIO_MODE_OUTPUT);
    }
}

void GpioIo_SetAltFunc(gpio_id_t pin, uint32_t af)
{
    GPIO_TypeDef *port;
    uint32_t mask;
    bool valid = GpioIo_Resolve(pin, &port, &mask);
    if (valid) {
        LL_GPIO_SetPinOutputType(port, mask, LL_GPIO_OUTPUT_PUSHPULL);
        LL_GPIO_SetPinSpeed(port, mask, LL_GPIO_SPEED_FREQ_HIGH);
        LL_GPIO_SetPinPull(port, mask, LL_GPIO_PULL_NO);
        if (mask <= LL_GPIO_PIN_7) {
            LL_GPIO_SetAFPin_0_7(port, mask, af);
        } else {
            LL_GPIO_SetAFPin_8_15(port, mask, af);
        }
        LL_GPIO_SetPinMode(port, mask, LL_GPIO_MODE_ALTERNATE);
    }
}

void GpioIo_EnableFallingIrq(gpio_id_t pin)
{
    GPIO_TypeDef *port;
    uint32_t mask;
    bool valid = GpioIo_Resolve(pin, &port, &mask);
    if (!valid) {
        return;
    }
    if (pin == GPIO_433_BUSY) {
        LL_EXTI_SetEXTISource(LL_EXTI_CONFIG_PORTC, LL_EXTI_CONFIG_LINE4);
    } else if (pin == GPIO_868_BUSY) {
        LL_EXTI_SetEXTISource(LL_EXTI_CONFIG_PORTD, LL_EXTI_CONFIG_LINE8);
    } else {
        return;
    }
    LL_EXTI_ClearFallingFlag_0_31(mask);
    LL_EXTI_EnableFallingTrig_0_31(mask);
    LL_EXTI_EnableIT_0_31(mask);
}

bool GpioIo_ClearFallingIrq(gpio_id_t pin)
{
    GPIO_TypeDef *port;
    uint32_t mask;
    bool valid = GpioIo_Resolve(pin, &port, &mask);
    if (!valid) {
        return false;
    }
    uint32_t active = LL_EXTI_IsActiveFallingFlag_0_31(mask);
    if (active != 0U) {
        LL_EXTI_ClearFallingFlag_0_31(mask);
        return true;
    }
    return false;
}
