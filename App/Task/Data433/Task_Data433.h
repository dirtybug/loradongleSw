#ifndef TASK_DATA_433_H
#define TASK_DATA_433_H

#include "../../Drivers/UartIo.h"
#include "../../Protocol/Sx126x/Sx126x.h"

osStatus_t Task_Data433_Init(void);
void Task_Data433_Task(void *argument);
void Task_Data433_Event(io_event_t event);
void Task_Data433_UartIrq(void);
void Task_Data433_DmaIrq(void);
void Task_Data433_SetMode(sx126x_data_mode_t mode);
bool Task_Data433_Step(void);
io_status_t Task_Data433_Enqueue(const void *data, uint16_t length);
io_status_t Task_Data433_RunTx(io_request_t *request);
io_status_t Task_Data433_Transfer(const uint8_t *tx, uint8_t *rx, uint16_t length, uint32_t timeout);
void Task_Data433_OnRx(const uart_msg_t *message);

#endif
