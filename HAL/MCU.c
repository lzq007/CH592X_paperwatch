/********************************** (C) COPYRIGHT *******************************
 * File Name          : MCU.c
 * Author             : WCH
 * Version            : V1.2
 * Date               : 2022/01/18
 * Description        : Ӳ��������������BLE��Ӳ����ʼ��
 *********************************************************************************
 * Copyright (c) 2021 Nanjing Qinheng Microelectronics Co., Ltd.
 * Attention: This software (modified or not) and binary are used for 
 * microcontroller manufactured by Nanjing Qinheng Microelectronics.
 *******************************************************************************/

/******************************************************************************/
/* ͷ�ļ����� */
#include "HAL.h"

tmosTaskID halTaskID;
uint32_t g_LLE_IRQLibHandlerLocation;
/*******************************************************************************
 * @fn      Lib_Calibration_LSI
 *
 * @brief   �ڲ�32kУ׼
 *
 * @param   None.
 *
 * @return  None.
 */
void Lib_Calibration_LSI(void)
{
    Calibration_LSI(Level_64);
}

#if(defined(BLE_SNV)) && (BLE_SNV == TRUE)
/*******************************************************************************
 * @fn      Lib_Read_Flash
 *
 * @brief   Callback function used for BLE lib.
 *
 * @param   addr - Read start address
 * @param   num - Number of units to read (unit: 4 bytes)
 * @param   pBuf - Buffer to store read data
 *
 * @return  None.
 */
uint32_t Lib_Read_Flash(uint32_t addr, uint32_t num, uint32_t *pBuf)
{
    EEPROM_READ(addr, pBuf, num * 4);
    return 0;
}
/*******************************************************************************
 * @fn      Lib_Write_Flash_592A
 *
 * @brief   Callback function used for BLE lib.
 *
 * @param   addr - Write start address
 * @param   num - Number of units to write (unit: 4 bytes)
 * @param   pBuf - Buffer with data to be written
 *
 * @return  None.
 */
void Lib_Write_Flash_592A(uint32_t addr, uint32_t num, uint32_t *pBuf)
{
    __attribute__((aligned(4))) uint32_t FLASH_BUF[(BLE_SNV_BLOCK*BLE_SNV_NUM) / 4];
    EEPROM_READ(addr&0xFFFFF000, FLASH_BUF, BLE_SNV_BLOCK*BLE_SNV_NUM);
    tmos_memcpy(&FLASH_BUF[addr&0xFFF], pBuf, num * 4);
    EEPROM_ERASE(addr&0xFFFFF000, ((BLE_SNV_BLOCK*BLE_SNV_NUM+EEPROM_BLOCK_SIZE-1)/EEPROM_BLOCK_SIZE)*EEPROM_BLOCK_SIZE);
    EEPROM_WRITE(addr&0xFFFFF000, FLASH_BUF, BLE_SNV_BLOCK*BLE_SNV_NUM);
}

/*******************************************************************************
 * @fn      Lib_Write_Flash
 *
 * @brief   Callback function used for BLE lib.
 *
 * @param   addr - Write start address
 * @param   num - Number of units to write (unit: 4 bytes)
 * @param   pBuf - Buffer with data to be written
 *
 * @return  None.
 */
uint32_t Lib_Write_Flash(uint32_t addr, uint32_t num, uint32_t *pBuf)
{
    if(((*(uint32_t*)ROM_CFG_VERISON)&0xFF) == DEF_CHIP_ID_CH592A)
    {
        Lib_Write_Flash_592A(addr, num, pBuf);
    }
    else
    {
        EEPROM_ERASE(addr, num * 4);
        EEPROM_WRITE(addr, pBuf, num * 4);
    }
    return 0;
}
#endif

/*******************************************************************************
 * @fn      CH59x_BLEInit
 *
 * @brief   BLE ���ʼ��
 *
 * @param   None.
 *
 * @return  None.
 */
void CH59x_BLEInit(void)
{
    uint8_t     i;
    bleConfig_t cfg;
    if(tmos_memcmp(VER_LIB, VER_FILE, strlen(VER_FILE)) == FALSE)
    {
        PRINT("head file error...\n");
        while(1);
    }

    SysTick_Config(SysTick_LOAD_RELOAD_Msk);// ����SysTick�����ж�
    PFIC_DisableIRQ(SysTick_IRQn);

    g_LLE_IRQLibHandlerLocation = (uint32_t)LLE_IRQLibHandler;
    PFIC_SetPriority(BLEL_IRQn, 0xF0);
    tmos_memset(&cfg, 0, sizeof(bleConfig_t));
    cfg.MEMAddr = (uint32_t)MEM_BUF;
    cfg.MEMLen = (uint32_t)BLE_MEMHEAP_SIZE;
    cfg.BufMaxLen = (uint32_t)BLE_BUFF_MAX_LEN;
    cfg.BufNumber = (uint32_t)BLE_BUFF_NUM;
    cfg.TxNumEvent = (uint32_t)BLE_TX_NUM_EVENT;
    cfg.TxPower = (uint32_t)BLE_TX_POWER;
#if(defined(BLE_SNV)) && (BLE_SNV == TRUE)
    if((BLE_SNV_ADDR + BLE_SNV_BLOCK * BLE_SNV_NUM) > (0x78000 - FLASH_ROM_MAX_SIZE))
    {
        PRINT("SNV config error...\n");
        while(1);
    }
    cfg.SNVAddr = (uint32_t)BLE_SNV_ADDR;
    cfg.SNVBlock = (uint32_t)BLE_SNV_BLOCK;
    cfg.SNVNum = (uint32_t)BLE_SNV_NUM;
    cfg.readFlashCB = Lib_Read_Flash;
    cfg.writeFlashCB = Lib_Write_Flash;
#endif
    cfg.ConnectNumber = (PERIPHERAL_MAX_CONNECTION & 3) | (CENTRAL_MAX_CONNECTION << 2);
    cfg.srandCB = SYS_GetSysTickCnt;
#if(defined TEM_SAMPLE) && (TEM_SAMPLE == TRUE)
    cfg.tsCB = HAL_GetInterTempValue; // �����¶ȱ仯У׼RF���ڲ�RC( ����7���϶� )
  #if(CLK_OSC32K)
    cfg.rcCB = Lib_Calibration_LSI; // �ڲ�32Kʱ��У׼
  #endif
#endif
#if(defined(HAL_SLEEP)) && (HAL_SLEEP == TRUE)
    cfg.idleCB = CH59x_LowPower; // ����˯��
#endif
#if(defined(BLE_MAC)) && (BLE_MAC == TRUE)
    for(i = 0; i < 6; i++)
    {
        cfg.MacAddr[i] = MacAddr[5 - i];
    }
#else
    {
        uint8_t MacAddr[6];
        GetMACAddress(MacAddr);
        for(i = 0; i < 6; i++)
        {
            cfg.MacAddr[i] = MacAddr[i]; // ʹ��оƬmac��ַ
        }
    }
#endif
    if(!cfg.MEMAddr || cfg.MEMLen < 4 * 1024)
    {
        while(1);
    }
    if(cfg.TxPower & (1<<7))
    {
        sys_safe_access_enable();
        *( PUINT32V)(0x40001048) |= (6<<6);
        *( PUINT32V)(0x40001020) |= (2<<19);
        sys_safe_access_disable();

    }
    i = BLE_LibInit(&cfg);
    if(i)
    {
        PRINT("LIB init error code: %x ...\n", i);
        while(1);
    }
}

/*******************************************************************************
 * @fn      HAL_ProcessEvent
 *
 * @brief   Ӳ����������
 *
 * @param   task_id - The TMOS assigned task ID.
 * @param   events  - events to process.  This is a bit map and can
 *                      contain more than one event.
 *
 * @return  events.
 */
tmosEvents HAL_ProcessEvent(tmosTaskID task_id, tmosEvents events)
{
    uint8_t *msgPtr;

    if(events & SYS_EVENT_MSG)
    { // ����HAL����Ϣ������tmos_msg_receive��ȡ��Ϣ��������ɺ�ɾ����Ϣ��
        msgPtr = tmos_msg_receive(task_id);
        if(msgPtr)
        {
            /* De-allocate */
            tmos_msg_deallocate(msgPtr);
        }
        return events ^ SYS_EVENT_MSG;
    }
    if(events & LED_BLINK_EVENT)
    {
#if(defined HAL_LED) && (HAL_LED == TRUE)
        HalLedUpdate();
#endif // HAL_LED
        return events ^ LED_BLINK_EVENT;
    }
    if(events & HAL_KEY_EVENT)
    {
#if(defined HAL_KEY) && (HAL_KEY == TRUE)
        HAL_KeyPoll(); /* 采样一次，主要用于识别"已松开" */
        /* 只有还按着才继续轮询：全部松开后不再排期，空闲时就没有周期性唤醒。
         * 下一次按下由 GPIO 边沿中断重新投递本事件。 */
        if(HalKeyRead() != 0)
        {
            tmos_start_task(halTaskID, HAL_KEY_EVENT, MS1_TO_SYSTEM_TIME(HAL_KEY_POLLING_VALUE));
        }
#endif
        return events ^ HAL_KEY_EVENT;
    }
    if(events & HAL_KEY_IRQ_EVENT)
    {
#if(defined HAL_KEY) && (HAL_KEY == TRUE)
        /* 由 GPIO 中断投递：按键刚按下，立即分发一次 */
        events ^= HAL_KEY_IRQ_EVENT;
        HAL_KeyDispatch();
        if(HAL_KeyIrqPending())
        {
            events |= HAL_KEY_IRQ_EVENT;
        }
        return events;
#else
        return events ^ HAL_KEY_IRQ_EVENT;
#endif
    }
    if(events & HAL_REG_INIT_EVENT)
    {
        uint8_t x32Kpw;
#if(defined BLE_CALIBRATION_ENABLE) && (BLE_CALIBRATION_ENABLE == TRUE) // У׼���񣬵���У׼��ʱС��10ms
        BLE_RegInit();                                                  // У׼RF
#if(CLK_OSC32K)
        Lib_Calibration_LSI(); // У׼�ڲ�RC
#else
        x32Kpw = (R8_XT32K_TUNE & 0xfc) | 0x01;
        sys_safe_access_enable();
        R8_XT32K_TUNE = x32Kpw; // LSE�����������͵������
        sys_safe_access_disable();
#endif
        tmos_start_task(halTaskID, HAL_REG_INIT_EVENT, MS1_TO_SYSTEM_TIME(BLE_CALIBRATION_PERIOD));
        return events ^ HAL_REG_INIT_EVENT;
#endif
    }
    if(events & HAL_TEST_EVENT)
    {
        PRINT("* \n");
        tmos_start_task(halTaskID, HAL_TEST_EVENT, MS1_TO_SYSTEM_TIME(1000));
        return events ^ HAL_TEST_EVENT;
    }
    return 0;
}

/*******************************************************************************
 * @fn      HAL_Init
 *
 * @brief   Ӳ����ʼ��
 *
 * @param   None.
 *
 * @return  None.
 */
void HAL_Init()
{
    halTaskID = TMOS_ProcessEventRegister(HAL_ProcessEvent);
    HAL_TimeInit();
#if(defined HAL_SLEEP) && (HAL_SLEEP == TRUE)
    HAL_SleepInit();
#endif
#if(defined HAL_LED) && (HAL_LED == TRUE)
    HAL_LedInit();
#endif
#if(defined HAL_KEY) && (HAL_KEY == TRUE)
    HAL_KeyInit();
#endif
    /* 初始化消息提醒蜂鸣器（PB4 -> AO3400 -> 无源蜂鸣器） */
    BUZZER_Init();
#if(defined BLE_CALIBRATION_ENABLE) && (BLE_CALIBRATION_ENABLE == TRUE)
    tmos_start_task(halTaskID, HAL_REG_INIT_EVENT, 800); // ����У׼����500ms����������У׼��ʱС��10ms
#endif
//    tmos_start_task( halTaskID, HAL_TEST_EVENT, 1600 );    // ����һ����������
}

/*******************************************************************************
 * @fn      HAL_GetInterTempValue
 *
 * @brief   ��ȡ�ڲ��¸в���ֵ�����ʹ����ADC�жϲ��������ڴ˺�������ʱ�����ж�.
 *
 * @return  �ڲ��¸в���ֵ.
 */
uint16_t HAL_GetInterTempValue(void)
{
    uint8_t  sensor, channel, config, tkey_cfg;
    uint16_t adc_data;

    tkey_cfg = R8_TKEY_CFG;
    sensor = R8_TEM_SENSOR;
    channel = R8_ADC_CHANNEL;
    config = R8_ADC_CFG;
    ADC_InterTSSampInit();
    R8_ADC_CONVERT |= RB_ADC_START;
    while(R8_ADC_CONVERT & RB_ADC_START);
    adc_data = R16_ADC_DATA;
    R8_TEM_SENSOR = sensor;
    R8_ADC_CHANNEL = channel;
    R8_ADC_CFG = config;
    R8_TKEY_CFG = tkey_cfg;
    return (adc_data);
}

/*******************************************************************************
 * @fn      HAL_GetBatteryRaw
 *
 * @brief   Read the raw ADC count of the internal VBAT channel.
 *
 * @return  ADC counts; the previous ADC configuration is restored afterwards
 *******************************************************************************/
uint16_t HAL_GetBatteryRaw(void)
{
    uint8_t  channel = R8_ADC_CHANNEL;
    uint8_t  config = R8_ADC_CFG;
    uint8_t  tkey_cfg = R8_TKEY_CFG;
    uint32_t sum = 0;
    uint8_t  i;

    ADC_InterBATSampInit();
    /* 这条内部通道噪声不小，单次采样误差可达十几 counts，连采 8 次取平均 */
    for(i = 0; i < 8; i++)
    {
        ADC_StartUp();
        while(R8_ADC_CONVERT & RB_ADC_START);
        sum += R16_ADC_DATA;
    }

    R8_ADC_CHANNEL = channel;
    R8_ADC_CFG = config;
    R8_TKEY_CFG = tkey_cfg;

    return (uint16_t)(sum / 8);
}

/* VBAT 通道有较大的零点偏置，且斜率在中段会变（三点实测）：
 *   4.2V → 3389，3.5V → 3093，3.0V → 2845
 * 所以用分段线性，比单条直线准确得多。 */
#define VBAT_RAW_FULL    3389   /* 4.2V */
#define VBAT_RAW_MID     3093   /* 3.5V */
#define VBAT_RAW_EMPTY   2845   /* 3.0V */

static uint16_t bat_raw_full  = VBAT_RAW_FULL;
static uint16_t bat_raw_mid   = VBAT_RAW_MID;
static uint16_t bat_raw_empty = VBAT_RAW_EMPTY;

/*******************************************************************************
 * @fn      HAL_SetBatteryCalibration
 *
 * @brief   Set the raw count that represents 4.2V (full battery). 校准点变化时
 *          整条曲线按同样的偏移平移，保持实测出来的分段斜率不变。
 *
 * @param   adc_full - raw ADC count to treat as 4.2V; out-of-range values are ignored
 *******************************************************************************/
void HAL_SetBatteryCalibration(uint16_t adc_full)
{
    if(adc_full >= 1000 && adc_full < 4096)
    {
        int32_t delta = (int32_t)adc_full - (int32_t)VBAT_RAW_FULL;

        bat_raw_full  = adc_full;
        bat_raw_mid   = (uint16_t)((int32_t)VBAT_RAW_MID + delta);
        bat_raw_empty = (uint16_t)((int32_t)VBAT_RAW_EMPTY + delta);
    }
}

/*******************************************************************************
 * @fn      HAL_GetBatteryMillivolts
 *
 * @brief   Read the battery voltage in millivolts via the ADC internal VBAT channel.
 *
 * @return  Battery voltage in mV
 *******************************************************************************/
uint16_t HAL_GetBatteryMillivolts(void)
{
    uint16_t adc_data = HAL_GetBatteryRaw();
    int32_t mv;

    if(adc_data >= bat_raw_mid)
    {
        /* 3.5V ~ 4.2V：296 计数对应 700mV */
        mv = 3500 + ((int32_t)adc_data - (int32_t)bat_raw_mid) * 700 / 296;
    }
    else
    {
        /* 3.0V ~ 3.5V：248 计数对应 500mV */
        mv = 3000 + ((int32_t)adc_data - (int32_t)bat_raw_empty) * 500 / 248;
    }

    if(mv < 0)
    {
        mv = 0;
    }
    if(mv > 5000)
    {
        mv = 5000;
    }

    return (uint16_t)mv;
}

/******************************** endfile @ mcu ******************************/
