#ifndef UART_IO_H
#define UART_IO_H

#include "DmaIo.h"

#define UART_RX_MAX           128U
#define UART_RX_DMA_CAPACITY  256U
#define UART_RX_QUEUE_DEPTH   4U
#define UART_QUEUE_DEPTH      8U

typedef enum {
    UART_DEV_AT_CONTROL = 0,
    UART_DEV_DATA_433,
    UART_DEV_DATA_868,
    UART_DEV_MESH,
    UART_DEV_DEBUG_LOG,
    UART_DEV_COUNT
} uart_dev_t;

typedef enum {
    UART_CMD_RX = 0,
    UART_CMD_TX,
    UART_CMD_TX_SYNC,
    UART_CMD_SET_MODE
} uart_cmd_t;

typedef struct {
    uart_cmd_t cmd;
    bool damaged;
    uint8_t mode;
    uint16_t length;
    io_request_t *sync;
    uint8_t data[UART_RX_MAX];
} uart_msg_t;

typedef bool (*uart_rx_publish_fn_t)(const uart_msg_t *message);

struct uart_rx_stream_t {
    osMessageQueueId_t queue;
    uart_rx_publish_fn_t publish;
    uint8_t *dma_buffer;
    uint32_t wraps;
    uint32_t cursor;
    uint16_t timeout_bits;
    bool damaged;
    bool overrun;
    uart_msg_t message;
};

/* UART + DMA hardware driver indexed by uart_dev_t enum. */
void UartIo_Init(uart_dev_t dev, osMessageQueueId_t queue,
                  osThreadId_t thread, void (*on_event)(io_event_t event));
void UartIo_SetRxPublish(uart_dev_t dev, uart_rx_publish_fn_t publish);
void UartIo_Start(uart_dev_t dev, const io_request_t *request);
void UartIo_Stop(uart_dev_t dev);
void UartIo_Irq(uart_dev_t dev);
void UartIo_DmaIrq(uart_dev_t dev);
void UartIo_StartStream(uart_dev_t dev);
io_status_t UartIo_RunTx(uart_dev_t dev, io_request_t *request);
void UartIo_HandleTxMsg(uart_dev_t dev, const uart_msg_t *msg, uint32_t timeout);
io_status_t UartIo_Enqueue(uart_dev_t dev, const void *data, uint16_t length);
io_status_t UartIo_Transfer(uart_dev_t dev, const uint8_t *tx, uint8_t *rx_buf,
                             uint16_t length, uint32_t timeout);
void UartIo_WriteBlocking(uart_dev_t dev, const void *data, uint16_t length);

/* Internal DMA-to-UART callbacks (used by DmaIo.c). */
void UartIo_RxDmaProgress(io_port_t *port);
void UartIo_RxDmaError(io_port_t *port);
void UartIo_DmaComplete(io_port_t *port, io_event_t event);

#endif
