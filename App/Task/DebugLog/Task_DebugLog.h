#ifndef TASK_DEBUG_LOG_H
#define TASK_DEBUG_LOG_H

#include "../../Drivers/UartIo.h"

osStatus_t Task_DebugLog_Init(void);
void Task_DebugLog_Task(void *argument);
void Task_DebugLog_Event(io_event_t event);
void Task_DebugLog_UartIrq(void);
io_status_t Task_DebugLog_Enqueue(const void *data, uint16_t length);
io_status_t Task_DebugLog_Transfer(const uint8_t *tx, uint8_t *rx, uint16_t length, uint32_t timeout);
void Task_DebugLog_OnRx(const uart_msg_t *message);

#endif
