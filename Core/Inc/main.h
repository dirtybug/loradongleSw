/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.h
  * @brief          : Header for main.c file.
  *                   This file contains the common defines of the application.
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */

/* Define to prevent recursive inclusion -------------------------------------*/
#ifndef __MAIN_H
#define __MAIN_H

#ifdef __cplusplus
extern "C" {
#endif

/* Includes ------------------------------------------------------------------*/

#include "stm32g0xx_ll_dma.h"
#include "stm32g0xx_ll_lpuart.h"
#include "stm32g0xx_ll_rcc.h"
#include "stm32g0xx_ll_bus.h"
#include "stm32g0xx_ll_crs.h"
#include "stm32g0xx_ll_system.h"
#include "stm32g0xx_ll_exti.h"
#include "stm32g0xx_ll_cortex.h"
#include "stm32g0xx_ll_utils.h"
#include "stm32g0xx_ll_pwr.h"
#include "stm32g0xx_ll_spi.h"
#include "stm32g0xx_ll_usart.h"
#include "stm32g0xx_ll_gpio.h"

#if defined(USE_FULL_ASSERT)
#include "stm32_assert.h"
#endif /* USE_FULL_ASSERT */

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */

/* USER CODE END Includes */

/* Exported types ------------------------------------------------------------*/
/* USER CODE BEGIN ET */

/* USER CODE END ET */

/* Exported constants --------------------------------------------------------*/
/* USER CODE BEGIN EC */

/* USER CODE END EC */

/* Exported macro ------------------------------------------------------------*/
/* USER CODE BEGIN EM */

/* USER CODE END EM */

/* Exported functions prototypes ---------------------------------------------*/
void Error_Handler(void);

/* USER CODE BEGIN EFP */

/* USER CODE END EFP */

/* Private defines -----------------------------------------------------------*/
#define USB_SUSP_Pin LL_GPIO_PIN_13
#define USB_SUSP_GPIO_Port GPIOC
#define USB_PWREN_N_Pin LL_GPIO_PIN_1
#define USB_PWREN_N_GPIO_Port GPIOC
#define B_MISO_Pin LL_GPIO_PIN_2
#define B_MISO_GPIO_Port GPIOC
#define B_MOSI_Pin LL_GPIO_PIN_3
#define B_MOSI_GPIO_Port GPIOC
#define DATA433_CTS_Pin LL_GPIO_PIN_0
#define DATA433_CTS_GPIO_Port GPIOA
#define DATA433_RTS_Pin LL_GPIO_PIN_1
#define DATA433_RTS_GPIO_Port GPIOA
#define DATA433_TX_Pin LL_GPIO_PIN_2
#define DATA433_TX_GPIO_Port GPIOA
#define DATA433_RX_Pin LL_GPIO_PIN_3
#define DATA433_RX_GPIO_Port GPIOA
#define A_NSS_Pin LL_GPIO_PIN_4
#define A_NSS_GPIO_Port GPIOA
#define A_SCK_Pin LL_GPIO_PIN_5
#define A_SCK_GPIO_Port GPIOA
#define A_MISO_Pin LL_GPIO_PIN_6
#define A_MISO_GPIO_Port GPIOA
#define A_MOSI_Pin LL_GPIO_PIN_7
#define A_MOSI_GPIO_Port GPIOA
#define A_BUSY_Pin LL_GPIO_PIN_4
#define A_BUSY_GPIO_Port GPIOC
#define A_IRQ_Pin LL_GPIO_PIN_5
#define A_IRQ_GPIO_Port GPIOC
#define A_RESET_Pin LL_GPIO_PIN_0
#define A_RESET_GPIO_Port GPIOB
#define A_RXEN_Pin LL_GPIO_PIN_1
#define A_RXEN_GPIO_Port GPIOB
#define A_TXEN_Pin LL_GPIO_PIN_2
#define A_TXEN_GPIO_Port GPIOB
#define DATA868_TX_Pin LL_GPIO_PIN_10
#define DATA868_TX_GPIO_Port GPIOB
#define DATA868_RX_Pin LL_GPIO_PIN_11
#define DATA868_RX_GPIO_Port GPIOB
#define RF433_EN_Pin LL_GPIO_PIN_12
#define RF433_EN_GPIO_Port GPIOB
#define DATA868_CTS_Pin LL_GPIO_PIN_13
#define DATA868_CTS_GPIO_Port GPIOB
#define DATA868_RTS_Pin LL_GPIO_PIN_14
#define DATA868_RTS_GPIO_Port GPIOB
#define RF868_EN_Pin LL_GPIO_PIN_15
#define RF868_EN_GPIO_Port GPIOB
#define LOG_TX_Pin LL_GPIO_PIN_6
#define LOG_TX_GPIO_Port GPIOC
#define LOG_RX_Pin LL_GPIO_PIN_7
#define LOG_RX_GPIO_Port GPIOC
#define B_BUSY_Pin LL_GPIO_PIN_8
#define B_BUSY_GPIO_Port GPIOD
#define B_IRQ_Pin LL_GPIO_PIN_9
#define B_IRQ_GPIO_Port GPIOD
#define B_RESET_Pin LL_GPIO_PIN_8
#define B_RESET_GPIO_Port GPIOC
#define B_RXEN_Pin LL_GPIO_PIN_9
#define B_RXEN_GPIO_Port GPIOC
#define B_NSS_Pin LL_GPIO_PIN_0
#define B_NSS_GPIO_Port GPIOD
#define B_SCK_Pin LL_GPIO_PIN_1
#define B_SCK_GPIO_Port GPIOD
#define MESH_RX_Pin LL_GPIO_PIN_2
#define MESH_RX_GPIO_Port GPIOD
#define MESH_TX_Pin LL_GPIO_PIN_3
#define MESH_TX_GPIO_Port GPIOD
#define MESH_RTS_Pin LL_GPIO_PIN_4
#define MESH_RTS_GPIO_Port GPIOD
#define MESH_CTS_Pin LL_GPIO_PIN_5
#define MESH_CTS_GPIO_Port GPIOD
#define CTRL_RTS_Pin LL_GPIO_PIN_3
#define CTRL_RTS_GPIO_Port GPIOB
#define CTRL_CTS_Pin LL_GPIO_PIN_4
#define CTRL_CTS_GPIO_Port GPIOB
#define CTRL_TX_Pin LL_GPIO_PIN_6
#define CTRL_TX_GPIO_Port GPIOB
#define CTRL_RX_Pin LL_GPIO_PIN_7
#define CTRL_RX_GPIO_Port GPIOB
#define MCU_LED_Pin LL_GPIO_PIN_8
#define MCU_LED_GPIO_Port GPIOB
#define B_TXEN_Pin LL_GPIO_PIN_10
#define B_TXEN_GPIO_Port GPIOC

/* USER CODE BEGIN Private defines */

/* USER CODE END Private defines */

#ifdef __cplusplus
}
#endif

#endif /* __MAIN_H */
