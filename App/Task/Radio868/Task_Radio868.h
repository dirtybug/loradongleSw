#ifndef TASK_RADIO_868_H
#define TASK_RADIO_868_H

#include "../../Drivers/DmaIo.h"
#include "../../Protocol/Sx126x/Sx126x.h"

osStatus_t Task_Radio868_Init(void);
void Task_Radio868_Task(void *argument);
void Task_Radio868_Event(io_event_t event);
void Task_Radio868_BusyIrq(void);
void Task_Radio868_DioIrq(void);
void Task_Radio868_DmaIrq(void);
bool Task_Radio868_PostCommand(const sx126x_cmd_t *cmd);
bool Task_Radio868_Step(void);
io_status_t Task_Radio868_RunTransfer(io_request_t *request);
io_status_t Task_Radio868_Transfer(const uint8_t *tx, uint8_t *rx, uint16_t length, uint32_t timeout);
io_status_t Task_Radio868_SetPower(bool enable);
io_status_t Task_Radio868_SetRfSwitch(rf_switch_mode_t mode);
bool Task_Radio868_IsPowered(void);

#endif
