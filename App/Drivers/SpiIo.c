#include "SpiIo.h"
#include "AppAssert.h"
#include "GpioIo.h"

/* ============================================================================
 * Defines & local types
 * ========================================================================== */

#define SPI_IO_POWER_SETTLE_MS      10U
#define SPI_IO_PIN_RESTORE_MS       2U
#define SPI_IO_READY_TIMEOUT_MS     100U
#define SPI_IO_BUSY_SETTLE_NOPS     64U
#define SPI_IO_RX_DRAIN_MAX         4U

typedef struct {
    SPI_TypeDef *spi;
    gpio_id_t select_pin;
    gpio_id_t power_pin;
    gpio_id_t busy_pin;
    gpio_id_t reset_pin;
    gpio_id_t rxen_pin;
    gpio_id_t txen_pin;
    gpio_id_t sck_pin;
    gpio_id_t miso_pin;
    gpio_id_t mosi_pin;
    uint32_t spi_af;
    dma_channel_t rx;
    dma_channel_t tx;
} spi_radio_hw_t;

typedef struct {
    void (*on_event)(io_event_t event);
    volatile bool active;
} spi_radio_state_t;

/* ============================================================================
 * Static variables
 * ========================================================================== */

static const spi_radio_hw_t spi_hw[SPI_RADIO_COUNT] = {
    [SPI_RADIO_433] = {
        .spi        = SPI1,
        .select_pin = GPIO_433_NSS,
        .power_pin  = GPIO_433_PWR,
        .busy_pin   = GPIO_433_BUSY,
        .reset_pin  = GPIO_433_RESET,
        .rxen_pin   = GPIO_433_RXEN,
        .txen_pin   = GPIO_433_TXEN,
        .sck_pin    = GPIO_433_SCK,
        .miso_pin   = GPIO_433_MISO,
        .mosi_pin   = GPIO_433_MOSI,
        .spi_af     = LL_GPIO_AF_0,
        .rx         = { DMA1, 1 },
        .tx         = { DMA1, 2 }
    },
    [SPI_RADIO_868] = {
        .spi        = SPI2,
        .select_pin = GPIO_868_NSS,
        .power_pin  = GPIO_868_PWR,
        .busy_pin   = GPIO_868_BUSY,
        .reset_pin  = GPIO_868_RESET,
        .rxen_pin   = GPIO_868_RXEN,
        .txen_pin   = GPIO_868_TXEN,
        .sck_pin    = GPIO_868_SCK,
        .miso_pin   = GPIO_868_MISO,
        .mosi_pin   = GPIO_868_MOSI,
        .spi_af     = LL_GPIO_AF_1,
        .rx         = { DMA1, 3 },
        .tx         = { DMA1, 4 }
    }
};

static spi_radio_state_t spi_state[SPI_RADIO_COUNT];

/* ============================================================================
 * Static function declarations
 * ========================================================================== */

static void SpiIo_IsolatePins(spi_radio_id_t radio);
static void SpiIo_RestorePins(spi_radio_id_t radio);
static io_status_t SpiIo_WaitRadioReady(spi_radio_id_t radio, uint32_t start, uint32_t timeout);

/* ============================================================================
 * Static functions
 * ========================================================================== */

static void SpiIo_IsolatePins(spi_radio_id_t radio)
{
    const spi_radio_hw_t *hw = &spi_hw[radio];
    const gpio_id_t out_pins[4] = { hw->reset_pin, hw->select_pin, hw->rxen_pin, hw->txen_pin };
    const gpio_id_t spi_pins[3] = { hw->sck_pin, hw->miso_pin, hw->mosi_pin };
    LL_SPI_Disable(hw->spi);
    for (uint32_t i = 0U; i < 4U; ++i) {
        GpioIo_Write(out_pins[i], false);
        GpioIo_SetAnalog(out_pins[i]);
    }
    for (uint32_t i = 0U; i < 3U; ++i) {
        GpioIo_SetAnalog(spi_pins[i]);
    }
}

static void SpiIo_RestorePins(spi_radio_id_t radio)
{
    const spi_radio_hw_t *hw = &spi_hw[radio];
    const gpio_id_t out_pins[4] = { hw->select_pin, hw->reset_pin, hw->rxen_pin, hw->txen_pin };
    const gpio_id_t spi_pins[3] = { hw->sck_pin, hw->miso_pin, hw->mosi_pin };
    for (uint32_t i = 0U; i < 4U; ++i) {
        GpioIo_Write(out_pins[i], i == 0U);
        GpioIo_SetOutput(out_pins[i], i == 0U);
    }
    for (uint32_t i = 0U; i < 3U; ++i) {
        GpioIo_SetAltFunc(spi_pins[i], hw->spi_af);
    }
}

static io_status_t SpiIo_WaitRadioReady(spi_radio_id_t radio, uint32_t start, uint32_t timeout)
{
    const spi_radio_hw_t *hw = &spi_hw[radio];
    (void)osThreadFlagsClear(IO_EVENT_RADIO_READY);
    for (;;) {
        uint32_t elapsed = osKernelGetTickCount() - start;
        if (elapsed >= timeout) {
            return IO_TIMEOUT;
        }
        bool busy = GpioIo_Read(hw->busy_pin);
        if (!busy) {
            return IO_OK;
        }
        uint32_t flags = osThreadFlagsWait(IO_EVENT_RADIO_READY, osFlagsWaitAny,
                                           timeout - elapsed);
        if (flags == osFlagsErrorTimeout || flags == osFlagsErrorResource) {
            return IO_TIMEOUT;
        }
        if ((flags & osFlagsError) != 0U) {
            return IO_HARDWARE_ERROR;
        }
    }
}

/* ============================================================================
 * Extern functions
 * ========================================================================== */

void SpiIo_Init(spi_radio_id_t radio, void (*on_event)(io_event_t event))
{
    if (radio >= SPI_RADIO_COUNT) {
        return;
    }
    spi_state[radio].on_event = on_event;
    spi_state[radio].active = false;
    SpiIo_IsolatePins(radio);
    GpioIo_Write(spi_hw[radio].power_pin, false);
    GpioIo_EnableFallingIrq(spi_hw[radio].busy_pin);
}

void SpiIo_BusyIrq(spi_radio_id_t radio)
{
    if (radio >= SPI_RADIO_COUNT) {
        return;
    }
    bool cleared = GpioIo_ClearFallingIrq(spi_hw[radio].busy_pin);
    if (cleared && (spi_state[radio].on_event != NULL)) {
        spi_state[radio].on_event(IO_EVENT_RADIO_READY);
    }
}

void SpiIo_DmaIrq(spi_radio_id_t radio)
{
    if (radio >= SPI_RADIO_COUNT) {
        return;
    }
    DmaIo_SpiIrq(spi_hw[radio].rx, spi_hw[radio].tx,
                  &spi_state[radio].active, spi_state[radio].on_event);
}

void SpiIo_Start(spi_radio_id_t radio, const uint8_t *tx, uint8_t *rx, uint16_t length)
{
    APP_ASSERT((radio < SPI_RADIO_COUNT) && (length > 0U) && (tx != NULL) && (rx != NULL));
    const spi_radio_hw_t *hw = &spi_hw[radio];
    SPI_TypeDef *spi = hw->spi;
    spi_state[radio].active = true;
    LL_SPI_SetRxFIFOThreshold(spi, LL_SPI_RX_FIFO_TH_QUARTER);
    GpioIo_Write(hw->select_pin, false);
    DmaIo_Start(hw->rx, (uintptr_t)&spi->DR, rx, length);
    DmaIo_Start(hw->tx, (uintptr_t)&spi->DR, tx, length);
    SET_BIT(spi->CR2, SPI_CR2_RXDMAEN | SPI_CR2_TXDMAEN);
    LL_SPI_Enable(spi);
}

void SpiIo_Stop(spi_radio_id_t radio)
{
    if (radio >= SPI_RADIO_COUNT) {
        return;
    }
    const spi_radio_hw_t *hw = &spi_hw[radio];
    SPI_TypeDef *spi = hw->spi;
    spi_state[radio].active = false;
    CLEAR_BIT(spi->CR2, SPI_CR2_RXDMAEN | SPI_CR2_TXDMAEN);
    LL_SPI_Disable(spi);
    DmaIo_Stop(hw->rx);
    DmaIo_Stop(hw->tx);
    bool powered = SpiIo_IsPowered(radio);
    if (powered) {
        GpioIo_Write(hw->select_pin, true);
    }
    for (uint32_t i = 0U; i < SPI_IO_RX_DRAIN_MAX && LL_SPI_IsActiveFlag_RXNE(spi) != 0U; ++i) {
        (void)LL_SPI_ReceiveData8(spi);
    }
    LL_SPI_ClearFlag_OVR(spi);
}

bool SpiIo_IsPowered(spi_radio_id_t radio)
{
    return (radio < SPI_RADIO_COUNT) && GpioIo_ReadOutput(spi_hw[radio].power_pin);
}

io_status_t SpiIo_SetRfSwitch(spi_radio_id_t radio, rf_switch_mode_t mode)
{
    if (radio >= SPI_RADIO_COUNT) {
        return IO_INVALID;
    }
    bool powered = SpiIo_IsPowered(radio);
    if (!powered) {
        return IO_NOT_READY;
    }
    const spi_radio_hw_t *hw = &spi_hw[radio];
    switch (mode) {
    case RF_SWITCH_RX:
        GpioIo_Write(hw->txen_pin, false);
        GpioIo_Write(hw->rxen_pin, true);
        break;
    case RF_SWITCH_TX:
        GpioIo_Write(hw->rxen_pin, false);
        GpioIo_Write(hw->txen_pin, true);
        break;
    case RF_SWITCH_OFF:
    default:
        GpioIo_Write(hw->rxen_pin, false);
        GpioIo_Write(hw->txen_pin, false);
        break;
    }
    return IO_OK;
}

io_status_t SpiIo_SetPower(spi_radio_id_t radio, spi_power_state_t state)
{
    if (radio >= SPI_RADIO_COUNT) {
        return IO_INVALID;
    }
    const spi_radio_hw_t *hw = &spi_hw[radio];
    if (state == SPI_POWER_OFF) {
        SpiIo_IsolatePins(radio);
        GpioIo_Write(hw->power_pin, false);
        return IO_OK;
    }

    SpiIo_IsolatePins(radio);
    GpioIo_Write(hw->power_pin, true);
    (void)osDelay(SPI_IO_POWER_SETTLE_MS);
    SpiIo_RestorePins(radio);
    (void)osDelay(SPI_IO_PIN_RESTORE_MS);
    GpioIo_Write(hw->reset_pin, true);
    (void)osDelay(SPI_IO_POWER_SETTLE_MS);
    io_status_t result = SpiIo_WaitRadioReady(radio, osKernelGetTickCount(), SPI_IO_READY_TIMEOUT_MS);
    if (result != IO_OK) {
        SpiIo_IsolatePins(radio);
        GpioIo_Write(hw->power_pin, false);
    }
    return result;
}

io_status_t SpiIo_Prepare(spi_radio_id_t radio, uint32_t start, uint32_t timeout)
{
    if (radio >= SPI_RADIO_COUNT) {
        return IO_INVALID;
    }
    bool powered = SpiIo_IsPowered(radio);
    if (!powered) {
        return IO_NOT_READY;
    }
    return SpiIo_WaitRadioReady(radio, start, timeout);
}

io_status_t SpiIo_WaitReadyAfterFrame(spi_radio_id_t radio, uint32_t start, uint32_t timeout)
{
    if (radio >= SPI_RADIO_COUNT) {
        return IO_INVALID;
    }
    for (uint32_t i = 0U; i < SPI_IO_BUSY_SETTLE_NOPS; ++i) {
        __NOP();
    }
    return SpiIo_WaitRadioReady(radio, start, timeout);
}

io_status_t SpiIo_Submit(osMessageQueueId_t queue, osThreadId_t thread,
                          const void *message, io_request_t *request)
{
    APP_ASSERT((queue != NULL) && (thread != NULL) && (message != NULL) && (request != NULL));
    uint32_t ipsr = __get_IPSR();
    uint32_t primask = __get_PRIMASK();
    osKernelState_t state = osKernelGetState();
    if ((ipsr != 0U) || (primask != 0U) || (state != osKernelRunning)) {
        return IO_NOT_READY;
    }
    request->waiter = osThreadGetId();
    APP_ASSERT(request->waiter != NULL);
    (void)osThreadFlagsClear(IO_EVENT_IO_DONE);
    io_status_t result = IO_NOT_READY;
    osStatus_t put_st = osMessageQueuePut(queue, message, 0U, 0U);
    if (put_st == osOK) {
        (void)osThreadFlagsSet(thread, IO_EVENT_QUEUE_READY);
        uint32_t wait_ms = 1000U;
        if (request->timeout > 0U) {
            wait_ms = request->timeout + 200U;
        }
        uint32_t flags = osThreadFlagsWait(IO_EVENT_IO_DONE, osFlagsWaitAny, wait_ms);
        if ((flags & osFlagsError) == 0U) {
            result = request->result;
        } else {
            result = IO_TIMEOUT;
        }
    }
    return result;
}
