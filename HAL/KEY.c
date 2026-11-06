/********************************** (C) COPYRIGHT *******************************
 * File Name          : KEY.c
 * Author             : WCH
 * Version            : V1.2
 * Date               : 2022/01/18
 * Description        :
 *********************************************************************************
 * Copyright (c) 2021 Nanjing Qinheng Microelectronics Co., Ltd.
 * Attention: This software (modified or not) and binary are used for 
 * microcontroller manufactured by Nanjing Qinheng Microelectronics.
 *******************************************************************************/

/******************************************************************************/
/* ͷ�ļ����� */
#include "HAL.h"

/**************************************************************************************************
 *                                        GLOBAL VARIABLES
 **************************************************************************************************/

static uint8_t halKeySavedKeys; /* 上一次采样到的按键状态，用于查询是否有键值变化 */

/* 中断里只置标志，实际处理仍在 TMOS 任务上下文执行：
 * 按键回调包含 30ms 阻塞鸣响和墨水屏刷屏，绝不能放在中断里。 */
static volatile uint8_t halKeyIrqPending;

/* 上一次中断里采样到的按键电平（按 HAL_KEY_SW_x 的位）。
 * 与本次采样比较得到边沿，而不是拿触发瞬间的电平直接判按下：
 * 机械抖动时中断常常读到已经回落的低电平，那会让整次按下被丢弃。 */
static volatile uint8_t keyLastLevel;

/* 按住锁：该键一旦按下，直到真正读到低电平（松开）前不再产生新事件。
 * 长按连发时刷屏会占用大量时间，若只靠电平比较，一次误判就会多跳一项。 */
static volatile uint8_t keyHeld;

/* 按键事件队列：GPIO 中断里把“按下了哪个键”入队，TMOS 任务里再依次
 * 回调。这样即使正在阻塞刷屏，连续按下的键也不会丢。 */
#define KEY_EVT_QUEUE_LEN          8
/* PB23 在中断标志寄存器里是移位后的 bit9（GPIO_Pin_23 >> 14） */
#define KEY_RST_IF_BIT             ((uint32_t)(GPIO_Pin_23 >> 14))
static volatile uint8_t keyEvtQueue[KEY_EVT_QUEUE_LEN];
static volatile uint8_t keyEvtHead;
static volatile uint8_t keyEvtTail;
/* 按键为“按下拉高”（上升沿有效）。同一键两次上升沿间隔小于 20ms 视为
 * 机械抖动；20ms 之后的新上升沿都算一次独立短按，不再依赖松开沿。 */
#define KEY_PRESS_DEBOUNCE_MS      20
#define KEY_PRESS_DEBOUNCE_TICKS   ((uint32_t)(KEY_PRESS_DEBOUNCE_MS * 32)) /* 32kHz RTC：约 20ms */
static uint32_t keyLastPressTick[3];

/**************************************************************************************************
 *                                        FUNCTIONS - Local
 **************************************************************************************************/
static halKeyCBack_t pHalKeyProcessFunction; /* callback function */

/**************************************************************************************************
 * @fn      HAL_KeyInit
 *
 * @brief   Initilize Key Service
 *
 * @param   none
 *
 * @return  None
 **************************************************************************************************/
void HAL_KeyInit(void)
{
    /* Initialize previous key to 0 */
    halKeySavedKeys = 0;
    halKeyIrqPending = 0;
    keyEvtHead = 0;
    keyEvtTail = 0;
    keyLastPressTick[0] = 0;
    keyLastPressTick[1] = 0;
    keyLastPressTick[2] = 0;
    keyHeld = 0;
    /* Initialize callback function */
    pHalKeyProcessFunction = NULL;

    /* 按键是“按下拉高”：内部下拉保证空闲为低，按下产生上升沿。
     * KEY1/上 = PB6，KEY2/下 = PB12，KEY3/确定返回 = PB13 */
    GPIOB_ModeCfg(KEY1_BV, GPIO_ModeIN_PD);  /* KEY1: PB6  - 上 */
    GPIOB_ModeCfg(KEY2_BV, GPIO_ModeIN_PD);  /* KEY2: PB12 - 下 */
    GPIOB_ModeCfg(KEY3_BV, GPIO_ModeIN_PD);  /* KEY3: PB13 - 确定/返回 */
    GPIOB_PinCfg(KEY1_BV | KEY2_BV | KEY3_BV, ENABLE);

    /* PB23/RST：芯片出厂时 CFG_RESET_EN=0，PB23 默认只是普通 GPIO，
     * 直接拉低不会复位。这里把它当普通按键输入（内部上拉），用下降沿
     * 中断执行软件复位；这样不用改 option byte，也不会关掉 SWD。
     * 需要“固件跑飞也能硬复位”时，仍要把 CFG_RESET_EN 配成 1。 */
    GPIOB_ModeCfg(GPIO_Pin_23, GPIO_ModeIN_PU);
    GPIOB_PinCfg(GPIO_Pin_23, ENABLE);
    GPIOB_ITModeCfg(GPIO_Pin_23, GPIO_ITMode_FallEdge);
    GPIOB_ClearITFlagBit(KEY_RST_IF_BIT);

    /* 上升沿判按下，下降沿判松开。必须保留双边沿（EDGE_TYPE=ENABLE）：
     * 中断里靠“与上一次采样比较”得到边沿，缺了下降沿这次采样，下一次
     * 按下就会因为上次记录仍是高电平而被判成没有边沿。 */
    GPIOB_ITModeCfg(KEY1_BV | KEY2_BV | KEY3_BV,
                    GPIO_ITMode_RiseEdge);
    GPIOB_ITEdgeTypeCfg(KEY1_BV | KEY2_BV | KEY3_BV, ENABLE);
    GPIOB_ClearITFlagBit(KEY1_BV | KEY2_BV | KEY3_BV);
    keyLastLevel = HalKeyRead();
    PFIC_EnableIRQ(GPIO_B_IRQn);

    PRINT("key cfg: MODE=%04x EDGE=%04x EN=%04x\n",
          (unsigned int)R16_PB_INT_MODE,
          (unsigned int)R16_PB_INT_EDGE_TYPE,
          (unsigned int)R16_PB_INT_EN);
}

/**************************************************************************************************
 * @fn      HalKeyConfig
 *
 * @brief   Configure the Key serivce
 *
 * @param   cback - pointer to the CallBack function
 *
 * @return  None
 **************************************************************************************************/
void HalKeyConfig(halKeyCBack_t cback)
{
    /* Register the callback fucntion */
    pHalKeyProcessFunction = cback;

    /* 松开检测仍需周期任务：边沿中断只能告诉我们"按下了"，
     * 知道"已松开"要靠采样。tmos 的 tick 是 625us，周期要用
     * MS1_TO_SYSTEM_TIME 转换，直接传毫秒值会变成约 19ms。 */
    tmos_start_task(halTaskID, HAL_KEY_EVENT, MS1_TO_SYSTEM_TIME(HAL_KEY_POLLING_VALUE));
}

/**************************************************************************************************
 * 中断里把按键事件放入小队列（单生产者/单消费者，8 位索引天然原子）
 **************************************************************************************************/
static uint8_t keyEvtPush(uint8_t key)
{
    uint8_t next = (uint8_t)((keyEvtHead + 1) & (KEY_EVT_QUEUE_LEN - 1));

    if(next == keyEvtTail)
    {
        return 0; /* 队列满：丢弃最晚的事件，避免覆盖未处理的按键 */
    }
    keyEvtQueue[keyEvtHead] = key;
    keyEvtHead = next;
    return 1;
}

/**************************************************************************************************
 * 上升沿去抖：同一键 20ms 内的重复上升沿视为机械抖动
 **************************************************************************************************/
static uint8_t keyPressEdge(uint8_t idx, uint8_t sw, uint32_t now)
{
    if((uint32_t)(now - keyLastPressTick[idx]) < KEY_PRESS_DEBOUNCE_TICKS)
    {
        return 0;
    }
    keyLastPressTick[idx] = now;
    return keyEvtPush(sw);
}

/**************************************************************************************************
 * 采样一次按键电平并产生按下事件；GPIO 中断和 HAL_KeyPoll 都调用它。
 *
 * 与上一次采样比较得到上升沿，而不是用触发瞬间的电平判断“是否按下”：
 * 机械抖动时中断读到的电平常常已经回落成低，按电平判断会把整次按下丢掉。
 * 按住期间电平一直是高，不会再出现上升沿，所以同一次按压只产生一个事件。
 * 轮询这一路是中断的兜底：万一某次边沿没被中断采样到（中断被推迟等），
 * 轮询采到低电平会把基准修正回来，下一次按下仍能识别。
 *
 * @return 1 表示产生了至少一个按键事件
 **************************************************************************************************/
static uint8_t keyScan(void)
{
    static const uint8_t keySwBit[3] = { HAL_KEY_SW_1, HAL_KEY_SW_2, HAL_KEY_SW_3 };
    uint8_t levels = HalKeyRead();
    uint8_t changed = (uint8_t)(levels ^ keyLastLevel);
    uint8_t rise;
    uint32_t now;
    uint8_t queued = 0;
    uint8_t i;

    /* 读到低电平说明该键已松开，解除按住锁；按住期间的重采样不会再触发 */
    keyHeld = (uint8_t)(keyHeld & levels);
    rise = (uint8_t)(changed & levels & (uint8_t)~keyHeld);
    keyLastLevel = levels;
    if(!rise)
    {
        return 0;
    }

    now = R32_RTC_CNT_32K;
    for(i = 0; i < 3; i++)
    {
        if(rise & keySwBit[i])
        {
            keyHeld |= keySwBit[i];
            queued |= keyPressEdge(i, keySwBit[i], now);
        }
    }
    return queued;
}

/**************************************************************************************************
 * 把一次按下通知出去：响提示音 + 投递 TMOS 事件
 **************************************************************************************************/
static void keyNotify(void)
{
    /* 声音在中断里立刻起来，不经过 TMOS 任务，刷屏时也不会延迟 */
    BUZZER_KeyBeepIrq();
    halKeyIrqPending = 1;
    /* 只投递 TMOS 事件，由任务上下文执行按键回调 */
    tmos_set_event(halTaskID, HAL_KEY_IRQ_EVENT);
}

/**************************************************************************************************
 * GPIOB 中断：按键边沿（按下拉高，上升沿=按下，下降沿=松开）
 **************************************************************************************************/
__INTERRUPT
void GPIOB_IRQHandler(void)
{
    uint32_t flags = GPIOB_ReadITFlagBit(KEY1_BV | KEY2_BV | KEY3_BV | GPIO_Pin_23);

    if(!flags)
    {
        return;
    }

    GPIOB_ClearITFlagBit(flags);

    /* PB23/RST 按下（下降沿）：直接软件复位。放在最前面，
     * 不参与按键队列，也不受多键串扰判断影响。 */
    if(flags & KEY_RST_IF_BIT)
    {
        SYS_ResetExecute();
        return;
    }

    if(keyScan())
    {
        keyNotify();
    }
}

/**************************************************************************************************
 * @fn      HalKeyRead
 *
 * @brief   Read the current value of a key
 *
 * @param   None
 *
 * @return  keys - current keys status
 **************************************************************************************************/
uint8_t HalKeyRead(void)
{
    uint8_t keys = 0;

    if(R32_PB_PIN & KEY1_BV) keys |= HAL_KEY_SW_1;
    if(R32_PB_PIN & KEY2_BV) keys |= HAL_KEY_SW_2;
    if(R32_PB_PIN & KEY3_BV) keys |= HAL_KEY_SW_3;
    return keys;
}

/**************************************************************************************************
 * @fn      HAL_KeyPoll
 *
 * @brief   Called by hal_driver to poll the keys
 *
 * @param   None
 *
 * @return  None
 **************************************************************************************************/
/**************************************************************************************************
 * 处理中断投递的按键事件：按入队顺序逐个回调。
 * 回调里可能有阻塞刷屏，但队列里的后续按键不会丢，刷完会继续处理。
 **************************************************************************************************/
void HAL_KeyDispatch(void)
{
    uint8_t key;

    halKeyIrqPending = 0;

    while(keyEvtTail != keyEvtHead)
    {
        key = keyEvtQueue[keyEvtTail];
        keyEvtTail = (uint8_t)((keyEvtTail + 1) & (KEY_EVT_QUEUE_LEN - 1));

        if(pHalKeyProcessFunction)
        {
            (pHalKeyProcessFunction)(key, key);
        }
    }
}

/**************************************************************************************************
 * 采样一次并投递事件；供键盘外的阻塞流程（墨水屏刷屏）穿插调用。
 * 刷屏期间 TMOS 停止调度，轮询和中断里的采样可能错过松手后的低电平，
 * 连续快按就会丢键，所以在刷屏循环里主动调它。
 **************************************************************************************************/
void HAL_KeyScanHook(void)
{
    unsigned long irq_status;
    uint8_t queued;

    /* 这里的采样跑在主循环，会和 GPIO 中断里的采样并发改 keyLastLevel：
     * 不关中断时，主循环可能把中断刚写入的“按下”覆盖回低电平，之后
     * 再采到高电平就凭空多出一个按下事件，长按连发会一次跳好几项。 */
    SYS_DisableAllIrq(&irq_status);
    queued = keyScan();
    SYS_RecoverIrq(irq_status);

    if(queued)
    {
        keyNotify();
    }
}

uint8_t HAL_KeyIrqPending(void)
{
    return halKeyIrqPending;
}

void HAL_KeyPoll(void)
{
    unsigned long irq_status;
    uint8_t keys;
    uint8_t queued;

    /* 中断之外的第二次采样：边沿中断若被推迟/漏采，这里补上事件并把
     * 电平基准修正回来，下一次按下不会被误判成“没有边沿”。
     * 采样与中断共用 keyLastLevel，关中断把这段读改写保护起来。 */
    SYS_DisableAllIrq(&irq_status);
    queued = keyScan();
    SYS_RecoverIrq(irq_status);

    if(queued)
    {
        keyNotify();
    }

    keys = HalKeyRead();

    if(keys == 0)
    {
        /* 全松时校正边沿基准：万一漏掉松开沿，下一次按下仍能识别出来。
         * 只在读到全松时写，避免和中断里刚记录的高电平互相覆盖。 */
        /* 关中断写，避免覆盖中断里刚记录的按下状态 */
        SYS_DisableAllIrq(&irq_status);
        keyLastLevel = 0;
        keyHeld = 0;
        SYS_RecoverIrq(irq_status);

        if(halKeySavedKeys == 0)
        {
            return;
        }
        halKeySavedKeys = 0;

        /* 按下由边沿中断队列负责；轮询只用来通知“已松开”，
         * 让上层清理长按状态并在松手后统一刷屏。 */
        if(pHalKeyProcessFunction)
        {
            (pHalKeyProcessFunction)(0, 0);
        }
        return;
    }

    if(keys == halKeySavedKeys)
    { /* Exit - since no keys have changed */
        return;
    }
    halKeySavedKeys = keys; /* Store the current keys for comparation next time */
}

/******************************** endfile @ key ******************************/
