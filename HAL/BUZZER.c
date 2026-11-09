/********************************** (C) COPYRIGHT *******************************
 * File Name          : BUZZER.c
 * Author             : WCH
 * Version            : V1.0
 * Date               : 2026/08/20
 * Description        : 无源蜂鸣器驱动（PB4 -> AO3400 -> 蜂鸣器）
 *
 *                      硬件连接：PB4(PWM7) -- AO3400 MOS 栅极 -- 无源蜂鸣器
 *                      原理：PWM7 输出 ~2.7kHz 方波，经 AO3400 放大驱动蜂鸣器发声
 *********************************************************************************/

/******************************************************************************/
/* 头文件包含 */
#include "HAL.h"
#include "BUZZER.h"

/* 蜂鸣器事件：用于 TMOS 定时调度"滴滴"两声 */
#define BUZZER_BEEP_EVENT   0x0001

/* 鸣响时间与间隔（ms） */
#define BUZZER_SHORT_MS     100    /* 每声鸣响时长 */
#define BUZZER_GAP_MS       120    /* 两声之间间隔 */
#define BUZZER_TIMES        2      /* "滴滴"两声 */
#define BUZZER_KEY_MS       30     /* 按键反馈单声时长（阻塞式，按下即响） */

/* 蜂鸣器任务 ID */
static tmosTaskID buzzerTaskID;

/* 剩余鸣响次数 */
static uint8_t buzzerBeepLeft;

/* 当前阶段：0=鸣响，1=静音间隔，2=收尾 */
static uint8_t buzzerStage;

/* 是否有鸣响序列正在进行（含静音间隔）。阻塞式墨水屏刷新会推迟 PWM 关断、
 * 把"滴"声拉长，调用方可据此把刷新推迟到鸣响结束。 */
static volatile uint8_t buzzerActive;

/* 用户开关：关闭后所有提示音静音（设置页「蜂鸣器」项控制） */
static volatile uint8_t buzzerEnabled = 1;

/* 按键提示音：由 GPIO 中断直接启动 PWM，PWM 周期中断数到 30ms 后自动关断。
 * 这样按下瞬间就能响，不必等 TMOS 任务调度；阻塞刷屏也不会把它拉长。 */
#define BUZZER_KEY_CYCLES   83     /* 83 * 362us ≈ 30ms */
static volatile uint8_t buzzerKeyActive;
static volatile uint8_t buzzerKeyCycles;
static volatile uint8_t buzzerReady;

/* 蜂鸣器 TMOS 事件处理 */
static tmosEvents BUZZER_ProcessEvent(tmosTaskID task_id, tmosEvents events);
static void BUZZER_StopAll(void);

/*******************************************************************************
 * @fn      PWMX_IRQHandler
 *
 * @brief   PWM 周期中断：只用于给按键提示音计时，数到 30ms 后关断 PWM。
 *          即使主循环正在阻塞刷屏，这个中断也能按时把声音停掉。
 *******************************************************************************/
__INTERRUPT
void PWMX_IRQHandler(void)
{
    if(R8_PWM_INT_CTRL & RB_PWM_IF_CYC)
    {
        R8_PWM_INT_CTRL |= RB_PWM_IF_CYC; /* 写 1 清标志 */

        if(buzzerKeyActive)
        {
            if(buzzerKeyCycles > 0)
            {
                buzzerKeyCycles--;
            }
            if(buzzerKeyCycles == 0)
            {
                PWM_INTCfg(DISABLE, RB_PWM_IE_CYC);
                PWMX_ACTOUT(BUZZER_PWM_CH, 128, High_Level, DISABLE);
                buzzerKeyActive = 0;
            }
        }
    }
}

/*******************************************************************************
 * @fn      BUZZER_KeyBeepIrq
 *
 * @brief   在 GPIO 按键中断里立即启动按键提示音（非阻塞）。
 *          PWM 周期中断负责在约 30ms 后关断，不占用任务上下文。
 *******************************************************************************/
void BUZZER_KeyBeepIrq(void)
{
    if(!buzzerReady || !buzzerEnabled)
    {
        return;
    }

    /* 打断正在进行的通知音，但不在这里调用 TMOS 接口（中断上下文） */
    buzzerBeepLeft = 0;
    buzzerStage = 0;
    buzzerActive = 0;

    buzzerKeyCycles = BUZZER_KEY_CYCLES;
    buzzerKeyActive = 1;

    R8_PWM_INT_CTRL |= RB_PWM_IF_CYC; /* 清掉可能残留的周期标志 */
    PWMX_ACTOUT(BUZZER_PWM_CH, 128, High_Level, ENABLE);
    PWM_INTCfg(ENABLE, RB_PWM_IE_CYC);
}

/*******************************************************************************
 * @fn      BUZZER_ProcessEvent
 *
 * @brief   蜂鸣器 TMOS 事件处理：交替"鸣响"与"静音间隔"，完成"滴滴"两声
 *
 *          序列：鸣(100ms) → 停(120ms) → 鸣(100ms) → 停(120ms) → 结束
 *          用 buzzerBeepLeft 记录剩余鸣响次数，>0 时鸣响，==0 时静音间隔；
 *          静音间隔后若还有剩余轮次则继续，否则彻底停止。
 *
 * @param   task_id - TMOS task ID
 * @param   events  - events bitmap
 *
 * @return  events not processed
 *******************************************************************************/
static tmosEvents BUZZER_ProcessEvent(tmosTaskID task_id, tmosEvents events)
{
    if(events & BUZZER_BEEP_EVENT)
    {
        /* 按键中断音已经把状态清零，之前挂起的通知音事件到此为止 */
        if(!buzzerActive)
        {
            return (events ^ BUZZER_BEEP_EVENT);
        }

        if(buzzerStage == 0)
        {
            /* 鸣响阶段：打开 PWM 发声 */
            PWMX_ACTOUT(BUZZER_PWM_CH, 128, High_Level, ENABLE);
            if(buzzerBeepLeft > 0)
            {
                buzzerBeepLeft--;
            }
            if(buzzerBeepLeft > 0)
            {
                /* 还有下一声，先静音间隔 */
                buzzerStage = 1;
                tmos_start_task(buzzerTaskID, BUZZER_BEEP_EVENT, MS1_TO_SYSTEM_TIME(BUZZER_SHORT_MS));
            }
            else
            {
                /* 全部鸣响完毕，最后再静音收尾 */
                buzzerStage = 2;
                tmos_start_task(buzzerTaskID, BUZZER_BEEP_EVENT, MS1_TO_SYSTEM_TIME(BUZZER_SHORT_MS));
            }
        }
        else if(buzzerStage == 1)
        {
            /* 静音间隔阶段：关闭 PWM，切回鸣响 */
            PWMX_ACTOUT(BUZZER_PWM_CH, 128, High_Level, DISABLE);
            buzzerStage = 0;
            tmos_start_task(buzzerTaskID, BUZZER_BEEP_EVENT, MS1_TO_SYSTEM_TIME(BUZZER_GAP_MS));
        }
        else
        {
            /* 收尾：关闭 PWM，彻底结束 */
            PWMX_ACTOUT(BUZZER_PWM_CH, 128, High_Level, DISABLE);
            buzzerStage = 0;
            buzzerActive = 0;
        }
        return (events ^ BUZZER_BEEP_EVENT);
    }
    return 0;
}

/*******************************************************************************
 * @fn      BUZZER_Init
 *
 * @brief   初始化蜂鸣器：配置 PWM7 时钟与占空比，注册 TMOS 任务
 *
 * @param   None.
 *
 * @return  None.
 *******************************************************************************/
void BUZZER_Init(void)
{
    /* 注册 TMOS 任务，用于"滴滴"两声的定时调度 */
    buzzerTaskID = TMOS_ProcessEventRegister(BUZZER_ProcessEvent);
    buzzerBeepLeft = 0;
    buzzerStage = 0;
    buzzerActive = 0;
    buzzerKeyActive = 0;
    buzzerKeyCycles = 0;

    /* 配置 PWM7 输出：频率 ~2.7kHz
     * 系统时钟 60MHz，PWM 基准时钟 = d * Tsys = 85 * (1/60MHz)
     * PWM 周期 = 256 * 85 * (1/60MHz) ≈ 362us  => 频率 ≈ 2758Hz
     */
    PWMX_CLKCfg(85);
    PWMX_CycleCfg(PWMX_Cycle_256);

    /* PB4 配置为 PWM7 推挽输出 */
    GPIOB_ModeCfg(GPIO_Pin_4, GPIO_ModeOut_PP_5mA);

    /* 默认静音 */
    PWMX_ACTOUT(BUZZER_PWM_CH, 128, High_Level, DISABLE);

    /* 按键提示音计时用的 PWM 周期中断（默认关闭，按键时临时打开） */
    PWM_INTCfg(DISABLE, RB_PWM_IE_CYC);
    R8_PWM_INT_CTRL |= RB_PWM_IF_CYC;
    PFIC_EnableIRQ(PWMX_IRQn);
    buzzerReady = 1;
}

/*******************************************************************************
 * @fn      BUZZER_On
 *
 * @brief   蜂鸣器持续鸣响
 *
 * @param   ms - 鸣响时长(ms)，0 表示持续鸣响直到调用 BUZZER_Off
 *
 * @return  None.
 *******************************************************************************/
void BUZZER_On(uint16_t ms)
{
    if(!buzzerEnabled)
    {
        return;
    }

    PWMX_ACTOUT(BUZZER_PWM_CH, 128, High_Level, ENABLE);
    if(ms)
    {
        buzzerActive = 1;
        tmos_start_task(buzzerTaskID, BUZZER_BEEP_EVENT, MS1_TO_SYSTEM_TIME(ms));
    }
}

/*******************************************************************************
 * @fn      BUZZER_Off
 *
 * @brief   蜂鸣器静音
 *
 * @param   None.
 *
 * @return  None.
 *******************************************************************************/
void BUZZER_Off(void)
{
    PWMX_ACTOUT(BUZZER_PWM_CH, 128, High_Level, DISABLE);
}

/*******************************************************************************
 * @fn      BUZZER_Stop
 *
 * @brief   彻底停止蜂鸣器：关闭 PWM 并复位"滴滴"状态机，取消挂起的事件
 *          （用于屏幕刷新等阻塞操作前，避免 PWM 冻结在开启状态）
 *
 * @param   None.
 *
 * @return  None.
 *******************************************************************************/
void BUZZER_Stop(void)
{
    /* 按键提示音由 PWM 周期中断自己停，不让刷屏开头的 Stop 把它截断 */
    if(buzzerKeyActive)
    {
        return;
    }
    BUZZER_StopAll();
}

static void BUZZER_StopAll(void)
{
    buzzerKeyActive = 0;
    PWM_INTCfg(DISABLE, RB_PWM_IE_CYC);
    R8_PWM_INT_CTRL |= RB_PWM_IF_CYC;
    PWMX_ACTOUT(BUZZER_PWM_CH, 128, High_Level, DISABLE);
    buzzerBeepLeft = 0;
    buzzerStage = 0;
    buzzerActive = 0;
    tmos_stop_task(buzzerTaskID, BUZZER_BEEP_EVENT);
}

/*******************************************************************************
 * @fn      BUZZER_NotifyBeep
 *
 * @brief   消息通知提醒：发出"滴滴"两声短促提示
 *
 * @param   None.
 *
 * @return  None.
 *******************************************************************************/
void BUZZER_NotifyBeep(void)
{
    if(!buzzerEnabled)
    {
        return;
    }

    /* 两声：鸣-停-鸣-停 */
    BUZZER_StopAll();
    buzzerBeepLeft = BUZZER_TIMES;
    buzzerStage = 0;
    buzzerActive = 1;
    tmos_start_task(buzzerTaskID, BUZZER_BEEP_EVENT, 0);
}

uint8_t BUZZER_IsBeeping(void)
{
    return buzzerActive;
}

/* 通知音与按键音都要靠 60MHz 下的 PWM 发声。睡眠会停掉 PLL/PCLK，
 * PWM 随之停摆并让音调变成断续的咔哒声，所以发声期间必须阻止睡眠。 */
uint8_t BUZZER_IsActive(void)
{
    return (uint8_t)((buzzerActive || buzzerKeyActive) ? 1 : 0);
}

void BUZZER_SetEnabled(uint8_t enabled)
{
    buzzerEnabled = enabled ? 1 : 0;
    if(!buzzerEnabled)
    {
        BUZZER_StopAll();
    }
}

uint8_t BUZZER_IsEnabled(void)
{
    return buzzerEnabled;
}

/*******************************************************************************
 * @fn      BUZZER_KeyBeep
 *
 * @brief   按键反馈：按下瞬间立即短鸣一声（阻塞约 30ms，不占用 TMOS 事件）
 *
 *          完成后主动关断 PWM，因此不会被随后 EPD 刷新开头的 BUZZER_Stop 截断，
 *          也不会把 PWM 冻结在开启状态。30ms 远小于 100ms 的按键采样周期，
 *          不会导致漏采按键。
 *
 * @param   None.
 *
 * @return  None.
 *******************************************************************************/
void BUZZER_KeyBeep(void)
{
    /* 实际发声由 GPIO 中断里的 BUZZER_KeyBeepIrq() 立即启动，
     * 这里保留空实现，避免任务上下文再触发一次或阻塞 30ms。 */
}

/******************************** endfile @ BUZZER ******************************/
