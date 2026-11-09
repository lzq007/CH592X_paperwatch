/********************************** (C) COPYRIGHT *******************************
 * File Name          : KEY.h
 * Author             : WCH
 * Version            : V1.0
 * Date               : 2016/04/12
 * Description        :
 *********************************************************************************
 * Copyright (c) 2021 Nanjing Qinheng Microelectronics Co., Ltd.
 * Attention: This software (modified or not) and binary are used for 
 * microcontroller manufactured by Nanjing Qinheng Microelectronics.
 *******************************************************************************/

/******************************************************************************/
#ifndef __KEY_H
#define __KEY_H

#ifdef __cplusplus
extern "C" {
#endif

/**************************************************************************************************
 *                                              MACROS
 **************************************************************************************************/
/* 按住期间的轮询周期（ms）。只在有键按下时才轮询，用于识别松手；
 * 空闲时不排期，靠 GPIO 边沿中断重新启动，避免每 10ms 唤醒一次芯片。 */
#define HAL_KEY_POLLING_VALUE    50

/* Switches (keys)：SW_1=上，SW_2=下，SW_3=确定/返回 */
#define HAL_KEY_SW_1             0x01  // key1: 上
#define HAL_KEY_SW_2             0x02  // key2: 下
#define HAL_KEY_SW_3             0x04  // key3: 确定/返回
#define HAL_KEY_SW_4             0x08  // key4

/* 按键引脚定义 */
#define KEY1_PIN_NUM             6
#define KEY2_PIN_NUM             12
#define KEY3_PIN_NUM             13

/* 1 - KEY */
#define KEY1_BV                  BV(KEY1_PIN_NUM)  /* PB6  - 上 */
#define KEY2_BV                  BV(KEY2_PIN_NUM)  /* PB12 - 下 */
#define KEY3_BV                  BV(KEY3_PIN_NUM)  /* PB13 - 确定/返回 */
#define KEY4_BV                  ()

#define KEY1_PU                  (R32_PB_PU &= ~KEY1_BV)  /* 浮空输入：关闭内部上拉（电平由外部按键电路决定） */
#define KEY2_PU                  (R32_PB_PU &= ~KEY2_BV)
#define KEY3_PU                  (R32_PB_PU &= ~KEY3_BV)
#define KEY4_PU                  ()

#define KEY1_DIR                 (R32_PB_DIR &= ~KEY1_BV)
#define KEY2_DIR                 (R32_PB_DIR &= ~KEY2_BV)
#define KEY3_DIR                 (R32_PB_DIR &= ~KEY3_BV)
#define KEY4_DIR                 ()

#define KEY1_IN                  (R32_PB_PIN & KEY1_BV)   /* 按下=高电平 */
#define KEY2_IN                  (R32_PB_PIN & KEY2_BV)
#define KEY3_IN                  (R32_PB_PIN & KEY3_BV)
#define KEY4_IN                  ()

#define HAL_PUSH_BUTTON1()       (KEY1_IN)
#define HAL_PUSH_BUTTON2()       (KEY2_IN)
#define HAL_PUSH_BUTTON3()       (KEY3_IN)
#define HAL_PUSH_BUTTON4()       (0)

/**************************************************************************************************
 * TYPEDEFS
 **************************************************************************************************/
/* keys: 当前电平快照（松开时为 0）；pressed: 本次真正新按下的键。
 * 按下事件来自 GPIO 中断里的小队列，刷屏阻塞期间也不会丢。 */
typedef void (*halKeyCBack_t)(uint8_t keys, uint8_t pressed);

typedef struct
{
    uint8_t keys; // keys
} keyChange_t;

/**************************************************************************************************
 *                                             GLOBAL VARIABLES
 **************************************************************************************************/

/*********************************************************************
 * FUNCTIONS
 */

/**
 * @brief   Initialize the Key Service
 */
void HAL_KeyInit(void);

/**
 * @brief   This is for internal used by hal_driver
 */
void HAL_KeyPoll(void);

/**
 * @brief   处理 GPIO 中断投递的按键事件（读一次当前状态后回调）
 */
void HAL_KeyDispatch(void);

/**
 * @brief   查询是否有中断待处理
 */
uint8_t HAL_KeyIrqPending(void);

/**
 * @brief   在阻塞流程（如墨水屏刷屏）里穿插的按键采样，避免刷屏期间漏采
 */
void HAL_KeyScanHook(void);

/**
 * @brief   Configure the Key serivce
 *
 * @param   cback - pointer to the CallBack function
 */
void HalKeyConfig(const halKeyCBack_t cback);

/**
 * @brief   Read the Key callback
 */
void HalKeyCallback(uint8_t keys);

/**
 * @brief   Read the Key status
 */
uint8_t HalKeyRead(void);

/**************************************************************************************************
**************************************************************************************************/

#ifdef __cplusplus
}
#endif

#endif
