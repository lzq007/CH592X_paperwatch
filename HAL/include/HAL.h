/********************************** (C) COPYRIGHT *******************************
 * File Name          : HAL.h
 * Author             : WCH
 * Version            : V1.0
 * Date               : 2016/05/05
 * Description        :
 *********************************************************************************
 * Copyright (c) 2021 Nanjing Qinheng Microelectronics Co., Ltd.
 * Attention: This software (modified or not) and binary are used for 
 * microcontroller manufactured by Nanjing Qinheng Microelectronics.
 *******************************************************************************/

/******************************************************************************/
#ifndef __HAL_H
#define __HAL_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CONFIG.h"
#include "RTC.h"
#include "SLEEP.h"
#include "LED.h"
#include "KEY.h"
#include "BUZZER.h"

/* hal task Event */
#define LED_BLINK_EVENT       0x0001
#define HAL_KEY_EVENT         0x0002
#define HAL_KEY_IRQ_EVENT     0x0004
#define HAL_REG_INIT_EVENT    0x2000
#define HAL_TEST_EVENT        0x4000

/*********************************************************************
 * GLOBAL VARIABLES
 */
extern tmosTaskID halTaskID;

/*********************************************************************
 * GLOBAL FUNCTIONS
 */

/**
 * @brief   Ó²ï¿½ï¿½ï¿½ï¿½Ê¼ï¿½ï¿½
 */
extern void HAL_Init(void);

/**
 * @brief   Ó²ï¿½ï¿½ï¿½ï¿½ï¿½ï¿½ï¿½ï¿½ï¿½ï¿½
 *
 * @param   task_id - The TMOS assigned task ID.
 * @param   events - events to process.  This is a bit map and can
 *                   contain more than one event.
 */
extern tmosEvents HAL_ProcessEvent(tmosTaskID task_id, tmosEvents events);

/**
 * @brief   BLE ï¿½ï¿½ï¿½Ê¼ï¿½ï¿½
 */
extern void CH59x_BLEInit(void);

/**
 * @brief   ï¿½ï¿½È¡ï¿½Ú²ï¿½ï¿½Â¸Ð²ï¿½ï¿½ï¿½Öµï¿½ï¿½ï¿½ï¿½ï¿½Ê¹ï¿½ï¿½ï¿½ï¿½ADCï¿½Ð¶Ï²ï¿½ï¿½ï¿½ï¿½ï¿½ï¿½ï¿½ï¿½Ú´Ëºï¿½ï¿½ï¿½ï¿½ï¿½ï¿½ï¿½Ê±ï¿½ï¿½ï¿½ï¿½ï¿½Ð¶ï¿½.
 *
 * @return  ï¿½Ú²ï¿½ï¿½Â¸Ð²ï¿½ï¿½ï¿½Öµ.
 */
extern uint16_t HAL_GetInterTempValue(void);

/**
 * @brief   ¶ÁÈ¡µç³ØµçÑ¹£¨ºÁ·ü£©
 *
 * @return  µçÑ¹Öµ mV£»¶ÁÊýÒì³£Ê±·µ»Ø 0
 */
extern uint16_t HAL_GetBatteryMillivolts(void);

/**
 * @brief   ¶ÁÈ¡µç³ØÍ¨µÀµÄÔ­Ê¼ ADC ¼ÆÊý
 */
extern uint16_t HAL_GetBatteryRaw(void);

/**
 * @brief   ÉèÖÃÂúµç£¨4.2V£©¶ÔÓ¦µÄÔ­Ê¼¼ÆÊý£¬ÓÃÓÚµç³ØÐ£×¼£»0 ±íÊ¾È¡ÏûÐ£×¼
 */
extern void HAL_SetBatteryCalibration(uint16_t adc_full);


/**
 * @brief   ï¿½Ú²ï¿½32kÐ£×¼
 */
extern void Lib_Calibration_LSI(void);

/*********************************************************************
*********************************************************************/

#ifdef __cplusplus
}
#endif

#endif
