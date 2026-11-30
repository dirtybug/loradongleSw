#include "DmaIo.h"
#include "UartIo.h"

/* ============================================================================
 * Defines & local types
 * ========================================================================== */

#define DMA_CHANNEL_REG_OFFSET  8U
#define DMA_CHANNEL_REG_STRIDE  20U

/* ============================================================================
 * Static variables
 * ========================================================================== */

/* None */

/* ============================================================================
 * Static function declarations
 * ========================================================================== */

static uint32_t DmaIo_Shift(dma_channel_t dma);
static DMA_Channel_TypeDef *DmaIo_Regs(dma_channel_t dma);
static void DmaIo_Event(io_port_t *port, dma_channel_t dma, io_event_t event);
static void DmaIo_SpiChannelIrq(dma_channel_t dma, io_event_t event,
                                   volatile bool *active,
                                   void (*on_event)(io_event_t event));

/* ============================================================================
 * Static functions
 * ========================================================================== */

static uint32_t DmaIo_Shift(dma_channel_t dma)
{
    return 4U * (dma.channel - 1U);
}

static DMA_Channel_TypeDef *DmaIo_Regs(dma_channel_t dma)
{
    return (DMA_Channel_TypeDef *)((uintptr_t)dma.unit + DMA_CHANNEL_REG_OFFSET +
                                   DMA_CHANNEL_REG_STRIDE * (dma.channel - 1U));
}

static void DmaIo_Event(io_port_t *port, dma_channel_t dma, io_event_t event)
{
    if (dma.unit == NULL) {
        return;
    }

    uint32_t flags = dma.unit->ISR >> DmaIo_Shift(dma);
    if (port->rx_stream != NULL && event == IO_EVENT_RX_END) {
        if ((flags & DMA_ISR_TEIF1) != 0U) {
            DmaIo_Stop(dma);
            UartIo_RxDmaError(port);
        } else if ((flags & (DMA_ISR_HTIF1 | DMA_ISR_TCIF1)) != 0U) {
            uint32_t clear = flags & (DMA_ISR_HTIF1 | DMA_ISR_TCIF1);
            UartIo_RxDmaProgress(port);
            dma.unit->IFCR = clear << DmaIo_Shift(dma);
            if ((flags & DMA_ISR_TCIF1) != 0U) {
                ++port->rx_stream->wraps;
            }
        }
        return;
    }
    if ((flags & (DMA_ISR_TCIF1 | DMA_ISR_TEIF1)) == 0U) {
        return;
    }
    DmaIo_Stop(dma);

    if (port->active == NULL) {
        return;
    }
    if ((flags & DMA_ISR_TEIF1) != 0U) {
        port->event(IO_EVENT_ERROR);
        return;
    }
    UartIo_DmaComplete(port, event);
}

static void DmaIo_SpiChannelIrq(dma_channel_t dma, io_event_t event,
                                   volatile bool *active,
                                   void (*on_event)(io_event_t event))
{
    if (dma.unit == NULL) {
        return;
    }
    uint32_t flags = dma.unit->ISR >> DmaIo_Shift(dma);
    if ((flags & (DMA_ISR_TCIF1 | DMA_ISR_TEIF1)) == 0U) {
        return;
    }
    DmaIo_Stop(dma);
    if (active == NULL || !(*active) || on_event == NULL) {
        return;
    }
    if ((flags & DMA_ISR_TEIF1) != 0U) {
        on_event(IO_EVENT_ERROR);
    } else {
        on_event(event);
    }
}

/* ============================================================================
 * Extern functions
 * ========================================================================== */

void DmaIo_Stop(dma_channel_t dma)
{
    if (dma.unit != NULL) {
        CLEAR_BIT(DmaIo_Regs(dma)->CCR, DMA_CCR_EN);
        dma.unit->IFCR = DMA_IFCR_CGIF1 << DmaIo_Shift(dma);
    }
}

void DmaIo_Start(dma_channel_t dma, uintptr_t peripheral,
                  const void *buffer, uint16_t size)
{
    DMA_Channel_TypeDef *regs = DmaIo_Regs(dma);
    DmaIo_Stop(dma);
    regs->CPAR = peripheral;
    regs->CMAR = (uintptr_t)buffer;
    regs->CNDTR = size;
    uint32_t interrupts = DMA_CCR_TCIE | DMA_CCR_TEIE;
    if ((regs->CCR & DMA_CCR_CIRC) != 0U) {
        interrupts |= DMA_CCR_HTIE;
    }
    SET_BIT(regs->CCR, interrupts | DMA_CCR_EN);
}

uint32_t DmaIo_RxPosition(dma_channel_t dma, uint32_t wraps, uint16_t capacity)
{
    uint32_t tc = DMA_ISR_TCIF1 << DmaIo_Shift(dma);
    uint32_t before;
    uint32_t after;
    uint32_t remaining;
    do {
        before = dma.unit->ISR & tc;
        remaining = DmaIo_Regs(dma)->CNDTR;
        after = dma.unit->ISR & tc;
    } while (before != after);
    if (remaining == 0U) {
        return (wraps + 1U) * capacity;
    }
    uint32_t extra = 0U;
    if (after != 0U) {
        extra = 1U;
    }
    return (wraps + extra) * capacity + capacity - remaining;
}

void DmaIo_Irq(io_port_t *port)
{
    DmaIo_Event(port, port->rx, IO_EVENT_RX_END);
    DmaIo_Event(port, port->tx, IO_EVENT_TX_END);
}

void DmaIo_SpiIrq(dma_channel_t rx, dma_channel_t tx, volatile bool *active,
                   void (*on_event)(io_event_t event))
{
    DmaIo_SpiChannelIrq(rx, IO_EVENT_RX_END, active, on_event);
    DmaIo_SpiChannelIrq(tx, IO_EVENT_TX_END, active, on_event);
}
