#ifndef DMA_IO_H
#define DMA_IO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "cmsis_os2.h"
#include "GpioIo.h"
#include "main.h"

typedef enum {
    IO_OK = 0,
    IO_INVALID,
    IO_NOT_READY,
    IO_TIMEOUT,
    IO_HARDWARE_ERROR,
    IO_QUEUE_FULL,
    IO_BUSY
} io_status_t;

typedef enum {
    IO_EVENT_RX_END       = 1U << 0,
    IO_EVENT_TX_END       = 1U << 1,
    IO_EVENT_ERROR        = 1U << 2,
    IO_EVENT_QUEUE_READY  = 1U << 3,
    IO_EVENT_RX_AVAILABLE = 1U << 4,
    IO_EVENT_RADIO_READY  = 1U << 5,
    IO_EVENT_RADIO_IRQ    = 1U << 6,
    IO_EVENT_IO_DONE      = 1U << 9
} io_event_t;

typedef enum {
    RF_SWITCH_OFF = 0,
    RF_SWITCH_RX,
    RF_SWITCH_TX
} rf_switch_mode_t;

#define IO_UART_MAX_MESSAGE 128U

typedef struct io_request_t io_request_t;
typedef struct uart_rx_stream_t uart_rx_stream_t;

typedef enum {
    IO_OP_TRANSFER = 0,
    IO_OP_SET_POWER,
    IO_OP_RF_SWITCH
} io_operation_t;

struct io_request_t {
    io_operation_t operation;
    const uint8_t *tx;
    uint8_t *rx;
    uint16_t length;
    uint32_t timeout;
    bool power_enable;
    rf_switch_mode_t rf_switch;
    osThreadId_t waiter;
    io_status_t result;
};

typedef struct {
    DMA_TypeDef *unit;
    uint8_t channel;
} dma_channel_t;

typedef struct {
    void (*event)(io_event_t event);
    uart_rx_stream_t *rx_stream;
    USART_TypeDef *uart;
    dma_channel_t rx;
    dma_channel_t tx;
    osMessageQueueId_t queue;
    osThreadId_t thread;
    io_request_t *volatile active;
    uint16_t rx_pos;
    uint16_t tx_pos;
} io_port_t;

void DmaIo_Start(dma_channel_t dma, uintptr_t peripheral, const void *buffer, uint16_t size);
void DmaIo_Stop(dma_channel_t dma);
uint32_t DmaIo_RxPosition(dma_channel_t dma, uint32_t wraps, uint16_t capacity);
void DmaIo_Irq(io_port_t *port);
void DmaIo_SpiIrq(dma_channel_t rx, dma_channel_t tx, volatile bool *active,
                   void (*on_event)(io_event_t event));

#endif
