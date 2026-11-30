#ifndef TASK_AT_CONTROL_H
#define TASK_AT_CONTROL_H

#include "../../Drivers/DmaIo.h"
#include "../../Drivers/UartIo.h"
#include "../../Protocol/At/At.h"
#include "../../Protocol/Sx126x/Sx126x.h"

osStatus_t Task_AtControl_Init(void);
void Task_AtControl_Task(void *argument);
void Task_AtControl_Event(io_event_t event);
void Task_AtControl_UartIrq(void);
void Task_AtControl_DmaIrq(void);

/* System control pins via GpioIo abstraction */
void Task_AtControl_SetLed(bool on);
bool Task_AtControl_GetLed(void);
bool Task_AtControl_IsUsbSuspended(void);
bool Task_AtControl_IsUsbPowerEnabled(void);

/* Async radio command dispatch (called by At protocol) and reply callback (called by Radio tasks). */
bool Task_AtControl_SendRadioCmd(at_target_t target, at_reply_src_t source,
                                 const sx126x_cmd_t *cmd);
void Task_AtControl_PostRadioReply(const sx126x_reply_t *reply);

/* Executes a single AT command line through CTRL (thread context / PIL). */
const char *Task_AtControl_Execute(const char *command);
bool Task_AtControl_Step(void);
const char *Task_AtControl_LastReply(void);

/* Handles AT commands arriving on a band's data UART in AT mode (Task_Data433 / Task_Data868). */
void Task_AtControl_HandleDataAt(sx126x_id_t radio, uart_dev_t dev, const uart_msg_t *message);

#endif
