/*
 * Copyright (c) 2021 Nanjing Qinheng Microelectronics Co., Ltd.
 *
 * Attention: This software (modified or not) and binary are used for 
 * microcontroller manufactured by Nanjing Qinheng Microelectronics.
 */

/*********************************************************************
 * INCLUDES
 */
#include "CONFIG.h"
#include "devinfoservice.h"
#include "timesyncservice.h"
#include "ancs_client.h"
#include "ancs_client_internal.h"
#include "ancs.h"
#include "EPD_Display.h"
#include "MCU_RTC.h"

/* 由 main.c 提供：当前界面是否应当允许手机连接（断开后据此恢复广播） */
extern uint8_t App_BleAdvertisingWanted(void);
/* 由 main.c 提供：蓝牙时间同步等待页/结果页是否正占据屏幕。
 * 不能用 TimeSync_IsWindowOpen() 代替——窗口现在跟随连接开关，
 * 断开瞬间就已经关闭，会让同步页被时钟页顶掉。 */
extern uint8_t App_TimeSyncUiActive(void);

/*********************************************************************
 * MACROS
 */

// Length of bd addr as a string
#define B_ADDR_STR_LEN                      15

/*********************************************************************
 * CONSTANTS
 */
// What is the advertising interval when device is discoverable (units of 625us, 80=50ms)
#define DEFAULT_ADVERTISING_INTERVAL         80

// Minimum connection interval (units of 1.25ms, 12=15ms)
#define DEFAULT_DESIRED_MIN_CONN_INTERVAL    12

// Maximum connection interval (units of 1.25ms, 100=125ms)
#define DEFAULT_DESIRED_MAX_CONN_INTERVAL    100

// Slave latency to use parameter update
#define DEFAULT_DESIRED_SLAVE_LATENCY        0


// Minimum connection interval (units of 1.25ms)：100ms
#define DEFAULT_UPDATE_MIN_CONN_INTERVAL    80

// Maximum connection interval (units of 1.25ms)：200ms
#define DEFAULT_UPDATE_MAX_CONN_INTERVAL    160

/* Slave latency：允许跳过 4 个连接事件，空闲时实际约 0.5~1s 才醒一次。
 * 监督超时 6s 远大于 (latency+1)×interval，iOS 会接受。
 * 代价：通知到达延迟最多约 1s。 */
#define DEFAULT_UPDATE_SLAVE_LATENCY        4

// Supervision timeout value (units of 10ms)
// Keep this long enough to cover EPD refresh bursts.
#define DEFAULT_UPDATE_CONN_TIMEOUT         600

// Default parameter update delay in 0.625ms
// 必须尽早请求：iOS 给出的初始连接参数监督超时只有 720ms（日志
// "Conn: 1 - params: 24 0 72"），而配对码页、时钟页的局刷都要 0.8-1 秒。
// 把更新推迟到刷屏之后，链路会先在刷屏期间以 Reason:8（监督超时）断开，
// 根本轮不到参数更新生效。0x28（Instant Passed）只是这一次更新失败，
// 链路仍然在，优先级远低于断链。
#define DEFAULT_PARAM_UPDATE_DELAY          160

// Delay the initial security request slightly so the link is fully settled
// before we ask iOS to begin encryption/bonding.
#define DEFAULT_SECURITY_REQ_DELAY_MS       300

// Default phy update delay in 0.625ms
// 同样避开连接初期的整屏刷新，0x28（Instant Passed）就是这里错过的。
#define DEFAULT_PHY_UPDATE_DELAY            6400

// ANCS Service: 7905F431-B5CE-4E99-A40F-4B1E122D00D0
#define ANCS_SVC_UUID 0xD0, 0x00, 0x2D, 0x12, 0x1E, 0x4B, 0x0F, 0xA4, 0x99, 0x4E, 0xCE, 0xB5, 0x31, 0xF4, 0x05, 0x79

// Notification Source: UUID 9FBF120D-6301-42D9-8C58-25E699A21DBD (notifiable)
#define ANCS_NOTIF_SRC_CHAR_UUID        0x1DBD // Last 2 bytes of the 128bit-16bytes UUID

// Control point: UUID 69D1D8F3-45E1-49A8-9821-9BBDFDAAD9D9 (writeable with response)
#define ANCS_CTRL_PT_CHAR_UUID          0xD9D9

// Data Source: UUID 22EAC6E9-24D6-4BB5-BE44-B36ACE7C7BFB (notifiable)
#define ANCS_DATA_SRC_CHAR_UUID         0x7BFB

#define CHAR_DESC_HDL_UUID128_LEN        21  // 5 + 16bytes = 21



/*********************************************************************
 * TYPEDEFS
 */

/*********************************************************************
 * GLOBAL VARIABLES
 */
uint16_t Ancs_handleCache[HDL_CACHE_LEN];

// Task ID for internal task/event processing
uint8_t ancs_taskid;
/*********************************************************************
 * EXTERNAL VARIABLES
 */

/*********************************************************************
 * EXTERNAL FUNCTIONS
 */

/*********************************************************************
 * LOCAL VARIABLES
 */
struct bt_ancs_client ancs_c;

// GAP - SCAN RSP data (max size = 31 bytes)
static uint8_t scanRspData[] = {
    // complete name：长度 0x0E = 1(type) + 13(名字)，后 4 位在运行时由 MAC 覆盖
    0x0E, // length of this data
    GAP_ADTYPE_LOCAL_NAME_COMPLETE,
    'F',
    'J',
    ' ',
    'W',
    'A',
    'T',
    'C',
    'H',
    '-',
    '0',
    '0',
    '0',
    '0',

    // connection interval range
    0x05, // length of this data
    GAP_ADTYPE_SLAVE_CONN_INTERVAL_RANGE,
    LO_UINT16(DEFAULT_DESIRED_MIN_CONN_INTERVAL), // 15ms
    HI_UINT16(DEFAULT_DESIRED_MIN_CONN_INTERVAL),
    LO_UINT16(DEFAULT_DESIRED_MAX_CONN_INTERVAL), // 125ms
    HI_UINT16(DEFAULT_DESIRED_MAX_CONN_INTERVAL),

    // Tx power level
    0x02, // length of this data
    GAP_ADTYPE_POWER_LEVEL,
    0, // 0dBm

    // Accessory classification is also available through active scanning.
    0x03,
    GAP_ADTYPE_APPEARANCE,
    LO_UINT16(GAP_APPEARE_GENERIC_WATCH),
    HI_UINT16(GAP_APPEARE_GENERIC_WATCH),
};

// GAP - Advertisement data (max size = 31 bytes, though this is
// best kept short to conserve power while advertising)
static uint8_t advertData[] = {
    // Remain generally discoverable so newer iOS versions do not treat the
    // advertisement as an expired limited-discovery session.
    0x02, // length of this data
    GAP_ADTYPE_FLAGS,
    GAP_ADTYPE_FLAGS_GENERAL | GAP_ADTYPE_FLAGS_BREDR_NOT_SUPPORTED,

    // Solicit the ANCS service hosted by iOS.
    0x11,                  // length of this data
    GAP_ADTYPE_SERVICES_LIST_128BIT,
    ANCS_SVC_UUID,

    // 主广播已满 31 字节：这里只放短名保证 iOS 免 active scan 也能认到设备，
    // 带 MAC 后缀的完整名放在扫描响应里（见 BuildDeviceName）。
    0x09,
    GAP_ADTYPE_LOCAL_NAME_SHORT,
    'F', 'J', ' ', 'W', 'A', 'T', 'C', 'H',
};



// Connection handle of current connection
static peripheralConnItem_t ancs_conn_list = {
        .connHandle = GAP_CONNHANDLE_INIT
};


static uint8_t discoveryState = DISC_ANCS_START;

/* ANCS 服务发现过程中缓存的句柄与临时状态。必须随每条连接复位：
 * Ancs_handleCache 残留旧连接的句柄会让 CCCD 发现被跳过，导致订阅时
 * 写入句柄 0（ATT_ERR_INVALID_HANDLE），并在重试逻辑里死循环。 */
static uint16_t Ancs_svcStartHdl;
static uint16_t Ancs_svcEndHdl;
static uint8_t Ancs_endHdlIdx;
static uint8_t isNotifCCCD = FALSE;

// GAP GATT Attributes
static uint8_t attDeviceName[GAP_DEVICE_NAME_LEN] = "FJ WATCH";
static uint16_t gapAppearance = GAP_APPEARE_GENERIC_WATCH;

const char *Ancs_GetDeviceName(void)
{
    return (const char *)attDeviceName;
}

void Ancs_SetAdvertising(uint8_t enable)
{
    uint8_t advertising_enable = enable ? TRUE : FALSE;

    if(ancs_conn_list.connHandle != GAP_CONNHANDLE_INIT)
    {
        /* 已连接时不动广播状态 */
        return;
    }

    GAPRole_SetParameter(GAPROLE_ADVERT_ENABLED, sizeof(uint8_t), &advertising_enable);
    PRINT("adv %s\n", advertising_enable ? "on" : "off");
}

// 扫描响应里完整名的 MAC 后缀首字节下标：2(长度+类型) + "FJ WATCH-" 的 9 个字符
#define SCAN_RSP_SUFFIX_IDX        11

/*********************************************************************
 * LOCAL FUNCTIONS
 */
uint16_t ANCS_ProcessEvent(uint8_t task_id, uint16_t events);

/* 用芯片 MAC 的低两字节生成唯一后缀，让同固件的多台设备区分得开。
 * 后缀同时写入扫描响应和 GATT 设备名，保证两条路径读到的名字一致。 */
static void BuildDeviceName(void)
{
    static const char hex[] = "0123456789ABCDEF";
    // GetMACAddress 底层读 Flash，要求缓冲区在 RAM 内且 4 字节对齐
    __attribute__((aligned(4))) uint8_t mac[6] = {0};

    if(GetMACAddress(mac) != SUCCESS)
    {
        // 读不到 MAC 时保留占位后缀，避免广播名出现乱码
        PRINT("GetMACAddress failed, keep default suffix\n");
        return;
    }

    // MacAddr 为小端：mac[0]/mac[1] 是 MAC 打印形式的最后两个字节
    scanRspData[SCAN_RSP_SUFFIX_IDX + 0] = (uint8_t)hex[(mac[0] >> 4) & 0x0F];
    scanRspData[SCAN_RSP_SUFFIX_IDX + 1] = (uint8_t)hex[mac[0] & 0x0F];
    scanRspData[SCAN_RSP_SUFFIX_IDX + 2] = (uint8_t)hex[(mac[1] >> 4) & 0x0F];
    scanRspData[SCAN_RSP_SUFFIX_IDX + 3] = (uint8_t)hex[mac[1] & 0x0F];

    memset(attDeviceName, 0, GAP_DEVICE_NAME_LEN);
    memcpy(attDeviceName, "FJ WATCH-", 9);
    attDeviceName[9]  = hex[(mac[0] >> 4) & 0x0F];
    attDeviceName[10] = hex[mac[0] & 0x0F];
    attDeviceName[11] = hex[(mac[1] >> 4) & 0x0F];
    attDeviceName[12] = hex[mac[1] & 0x0F];

    PRINT("Device name: %s (MAC %02X:%02X:%02X:%02X:%02X:%02X)\n",
          (char *)attDeviceName,
          mac[5], mac[4], mac[3], mac[2], mac[1], mac[0]);
}

static void AncsProcessTMOSMsg(tmos_event_hdr_t *pMsg);
static void AncsApp_discoverService(gattMsgEvent_t *pMsg);
static void AncsStateNotificationCB(gapRole_States_t newState, gapRoleEvent_t *pEvent);
static void AncsParamUpdateCB(uint16_t connHandle, uint16_t connInterval,
                                uint16_t connSlaveLatency, uint16_t connTimeout);
static void AncsPasscodeCB(uint8_t *deviceAddr, uint16_t connectionHandle,
                              uint8_t uiInputs, uint8_t uiOutputs);
static void AncsPairStateCB(uint16_t connHandle, uint8_t state, uint8_t status);

/*********************************************************************
 * PROFILE CALLBACKS
 */

// GAP Role Callbacks
static gapRolesCBs_t AncsPeripheralCBs = {
        AncsStateNotificationCB, // Profile State Change Callbacks
        NULL,              // When a valid RSSI is read from controller (not used by application)
        AncsParamUpdateCB
};

// Bond Manager Callbacks
static gapBondCBs_t AncsBondCB = {
        AncsPasscodeCB,
        AncsPairStateCB
};

static struct bt_ancs_subscribe_cb *bt_ancs_subscribe;
static volatile uint32_t pending_passcode;
static volatile uint8_t pending_passcode_valid;
static volatile uint8_t pending_pairing_success_valid;
volatile uint8_t ancs_ble_connected;
volatile uint8_t ancs_pairing_success_refresh_pending;

typedef enum {
    ANCS_WRITE_NONE,
    ANCS_WRITE_DS_CCCD,
    ANCS_WRITE_NS_CCCD,
} ancs_write_pending_t;

/* ATT_WRITE_RSP has no handle, so keep CCCD writes strictly serialized and
 * remember which request owns the next response. */
static ancs_write_pending_t ancs_write_pending;

/* Temporary switch for debugging pairing behavior.
 * 0: do not show the passcode on the EPD.
 * 1: show the passcode on the EPD.
 */
#ifndef ANCS_SHOW_PASSCODE
#define ANCS_SHOW_PASSCODE 1
#endif

void ancs_subscribe_cb_register(struct bt_ancs_subscribe_cb *cb)
{
    bt_ancs_subscribe = cb;
}

/*********************************************************************
 * @fn      peripheral_ancs_client_init
 *
 * @brief   Initialization function for the Central App Task.
 *          This is called during initialization and should contain
 *          any application specific initialization (ie. hardware
 *          initialization/setup, table initialization, power up
 *          notification).
 *
 * @param   task_id - the ID assigned by TMOS.  This ID should be
 *                    used to send messages and set timers.
 *
 * @return  none
 */
void peripheral_ancs_client_init(void)
{
    ancs_taskid = TMOS_ProcessEventRegister(ANCS_ProcessEvent);
    ancs_ble_connected = 0;

    // 广播数据在下面 GAPRole_SetParameter 时就被取走，名字必须在之前生成
    BuildDeviceName();

    // Setup the GAP Peripheral Role Profile
    {
        /* 上电不广播：只有进入「蓝牙时间同步」页面时才开启，
         * 避免开机选择页/设置页/时钟页被手机搜到。 */
        uint8_t  initial_advertising_enable = FALSE;
        uint8_t  advertising_event_type = GAP_ADTYPE_ADV_IND;
        uint16_t desired_min_interval = DEFAULT_DESIRED_MIN_CONN_INTERVAL;
        uint16_t desired_max_interval = DEFAULT_DESIRED_MAX_CONN_INTERVAL;

        // Set the GAP Role Parameters
        GAPRole_SetParameter(GAPROLE_ADV_EVENT_TYPE, sizeof(uint8_t), &advertising_event_type);
        GAPRole_SetParameter(GAPROLE_ADVERT_ENABLED, sizeof(uint8_t), &initial_advertising_enable);
        GAPRole_SetParameter(GAPROLE_SCAN_RSP_DATA, sizeof(scanRspData), scanRspData);
        GAPRole_SetParameter(GAPROLE_ADVERT_DATA, sizeof(advertData), advertData);
        GAPRole_SetParameter(GAPROLE_MIN_CONN_INTERVAL, sizeof(uint16_t), &desired_min_interval);
        GAPRole_SetParameter(GAPROLE_MAX_CONN_INTERVAL, sizeof(uint16_t), &desired_max_interval);
    }

    {
        uint16_t advInt = DEFAULT_ADVERTISING_INTERVAL;

        // Set advertising interval
        GAP_SetParamValue(TGAP_DISC_ADV_INT_MIN, advInt);
        GAP_SetParamValue(TGAP_DISC_ADV_INT_MAX, advInt);

        // Enable scan req notify
        GAP_SetParamValue(TGAP_ADV_SCAN_REQ_NOTIFY, ENABLE);
    }

    // Setup the GAP Bond Manager
    {
        uint32_t passkey = 0; // passkey "000000"
        uint8_t  pairMode = GAPBOND_PAIRING_MODE_WAIT_FOR_REQ;
        uint8_t  mitm = TRUE;
        uint8_t  bonding = TRUE;
        uint8_t  ioCap = GAPBOND_IO_CAP_DISPLAY_ONLY;
        uint8_t  keySize = 16;
        uint8_t  scEnable = TRUE;
        GAPBondMgr_SetParameter(GAPBOND_PERI_DEFAULT_PASSCODE, sizeof(uint32_t), &passkey);
        GAPBondMgr_SetParameter(GAPBOND_PERI_PAIRING_MODE, sizeof(uint8_t), &pairMode);
        GAPBondMgr_SetParameter(GAPBOND_PERI_MITM_PROTECTION, sizeof(uint8_t), &mitm);
        GAPBondMgr_SetParameter(GAPBOND_PERI_IO_CAPABILITIES, sizeof(uint8_t), &ioCap);
        GAPBondMgr_SetParameter(GAPBOND_PERI_BONDING_ENABLED, sizeof(uint8_t), &bonding);
        GAPBondMgr_SetParameter(GAPBOND_KEYSIZE, sizeof(uint8_t), &keySize);
        GAPBondMgr_SetParameter(GAPBOND_PERI_SC_PROTECTION, sizeof(uint8_t), &scEnable);
    }

    // Initialize GATT Client
    GATT_InitClient();
    // Register to receive incoming ATT Indications/Notifications
    GATT_RegisterForInd(ancs_taskid);

    // Initialize GATT attributes
    GGS_AddService(GATT_ALL_SERVICES);           // GAP
    GATTServApp_AddService(GATT_ALL_SERVICES);   // GATT attributes
    DevInfo_AddService();
    {
        bStatus_t ts_err = TimeSync_AddService();
        (void)ts_err;
        PRINT("TimeSync service add: %d\n", ts_err);
    }

    // Set the GAP Characteristics
    GGS_SetParameter(GGS_DEVICE_NAME_ATT, GAP_DEVICE_NAME_LEN, attDeviceName);
    GGS_SetParameter(GGS_APPEARANCE_ATT, sizeof(gapAppearance), &gapAppearance);

    // Setup a delayed profile startup
    tmos_set_event(ancs_taskid, START_DEVICE_EVT);
}

/*********************************************************************
 * @fn      Central_ProcessEvent
 *
 * @brief   Central Application Task event processor.  This function
 *          is called to process all events for the task.  Events
 *          include timers, messages and any other user defined events.
 *
 * @param   task_id  - The TMOS assigned task ID.
 * @param   events - events to process.  This is a bit map and can
 *                   contain more than one event.
 *
 * @return  events not processed
 */
uint16_t ANCS_ProcessEvent(uint8_t task_id, uint16_t events)
{
    if(events & SYS_EVENT_MSG)
    {
        uint8_t *pMsg;

        if((pMsg = tmos_msg_receive(ancs_taskid)) != NULL)
        {
            AncsProcessTMOSMsg((tmos_event_hdr_t *)pMsg);
            // Release the TMOS message
            tmos_msg_deallocate(pMsg);
        }
        // return unprocessed events
        return (events ^ SYS_EVENT_MSG);
    }

    if(events & START_DEVICE_EVT)
    {
        // Start the Device
        GAPRole_PeripheralStartDevice(ancs_taskid, &AncsBondCB, &AncsPeripheralCBs);
        return (events ^ START_DEVICE_EVT);
    }

    if(events & START_SUBSCRIPE_NOTIDATA_EVT)
    {
        int err ;

        if(ancs_write_pending != ANCS_WRITE_NONE)
        {
            tmos_start_task(ancs_taskid, START_SUBSCRIPE_NOTIDATA_EVT,
                            MS1_TO_SYSTEM_TIME(100));
            return (events ^ START_SUBSCRIPE_NOTIDATA_EVT);
        }

        PRINT("  [ANCSC] sub DS ccc=0x%X\n", ancs_c.handle_ds_ccc);
        ancs_write_pending = ANCS_WRITE_DS_CCCD;
        if((err = bt_ancs_subscribe_data_source(&ancs_c,
                bt_ancs_subscribe->data_source)) != SUCCESS){
            ancs_write_pending = ANCS_WRITE_NONE;
            PRINT("  [ANCSC] sub DS failed err=%d\n", err);
            if(err != -EALREADY)
                tmos_start_task(ancs_taskid, START_SUBSCRIPE_NOTIDATA_EVT, MS1_TO_SYSTEM_TIME(100));
            else
                tmos_set_event(ancs_taskid, START_SUBSCRIPE_NOTISRC_EVT);
        }
        return (events ^ START_SUBSCRIPE_NOTIDATA_EVT);
    }

    if(events & START_SUBSCRIPE_NOTISRC_EVT)
    {
        int err ;

        if(ancs_write_pending != ANCS_WRITE_NONE)
        {
            tmos_start_task(ancs_taskid, START_SUBSCRIPE_NOTISRC_EVT,
                            MS1_TO_SYSTEM_TIME(100));
            return (events ^ START_SUBSCRIPE_NOTISRC_EVT);
        }

        PRINT("  [ANCSC] sub NS ccc=0x%X\n", ancs_c.handle_ns_ccc);
        ancs_write_pending = ANCS_WRITE_NS_CCCD;
        if((err = bt_ancs_subscribe_notification_source(&ancs_c,
                bt_ancs_subscribe->notification_source)) != SUCCESS){
            ancs_write_pending = ANCS_WRITE_NONE;
            PRINT("  [ANCSC] sub NS failed err=%d\n", err);
            if(err != -EALREADY)
                tmos_start_task(ancs_taskid, START_SUBSCRIPE_NOTISRC_EVT, MS1_TO_SYSTEM_TIME(100));
        }
        return (events ^ START_SUBSCRIPE_NOTISRC_EVT);
    }


    if(events & START_DISCOVER_EVT)
    {
        AncsApp_discoverService(NULL);
        return (events ^ START_DISCOVER_EVT);
    }



    if(events & START_PARAM_UPDATE_EVT)
    {
        // start connect parameter update
        GAPRole_PeripheralConnParamUpdateReq(ancs_conn_list.connHandle,
                           DEFAULT_UPDATE_MIN_CONN_INTERVAL,
                           DEFAULT_UPDATE_MAX_CONN_INTERVAL,
                           DEFAULT_UPDATE_SLAVE_LATENCY,
                           DEFAULT_UPDATE_CONN_TIMEOUT,
                           ancs_taskid);
        return (events ^ START_PARAM_UPDATE_EVT);
    }

    if(events & PAIRING_TRIGGER_EVT)
    {
        if(ancs_conn_list.connHandle != GAP_CONNHANDLE_INIT)
        {
            bStatus_t secReq = GAPBondMgr_PeriSecurityReq(ancs_conn_list.connHandle);
            (void)secReq;
            PRINT("Security request:%02X\n", secReq);
        }
        return (events ^ PAIRING_TRIGGER_EVT);
    }

    if(events & START_PHY_UPDATE_EVT)
    {
        // start phy update
        bStatus_t phyStatus = GAPRole_UpdatePHY(ancs_conn_list.connHandle, 0,
                    GAP_PHY_BIT_LE_2M, GAP_PHY_BIT_LE_2M, 0);
        (void)phyStatus;
        PRINT("PHY Update %x...\n", phyStatus);

        return (events ^ START_PHY_UPDATE_EVT);
    }

    /* Keep the passcode callback short. EPD refresh is blocking and must run
     * after the BLE stack has received the passcode response. */
#if ANCS_SHOW_PASSCODE
    if(events & PASSCODE_DISPLAY_EVT)
    {
        if(pending_passcode_valid)
        {
            pending_passcode_valid = 0;
            EPD_SetOverlayLock(1);
            EPD_Show_Passcode(pending_passcode);
        }
        return (events ^ PASSCODE_DISPLAY_EVT);
    }
#endif

    if(events & ADV_RESTORE_EVT)
    {
        /* 断开事件里直接设置广播可能被 GAPRole 的状态切换吞掉，
         * 稍后补一次：此时链路已彻底释放，参数才会真正生效。 */
        if(!ancs_ble_connected && App_BleAdvertisingWanted())
        {
            Ancs_SetAdvertising(1);
        }
        return (events ^ ADV_RESTORE_EVT);
    }

    if(events & PAIRING_SUCCESS_DISPLAY_EVT)
    {
        if(pending_pairing_success_valid)
        {
            pending_pairing_success_valid = 0;
            EPD_Show_BluetoothConnected();
            /* 同步等待页还没结束时不要把屏幕交还给时钟页 */
            if(App_TimeSyncUiActive())
            {
                EPD_SetOverlayLock(1);
            }
            else
            {
                EPD_SetOverlayLock(0);
            }
            tmos_start_task(ancs_taskid, PAIRING_SUCCESS_RESTORE_EVT,
                            MS1_TO_SYSTEM_TIME(800));
        }
        return (events ^ PAIRING_SUCCESS_DISPLAY_EVT);
    }

    if(events & PAIRING_SUCCESS_RESTORE_EVT)
    {
        ancs_pairing_success_refresh_pending = 1;
        return (events ^ PAIRING_SUCCESS_RESTORE_EVT);
    }

    // Discard unknown events
    return 0;
}


/*********************************************************************
 * @fn      centralProcessGATTMsg
 *
 * @brief   Process GATT messages
 *
 * @return  none
 */
static void AncsProcessGATTMsg(gattMsgEvent_t *pMsg)
{
    if(!atomic_test_bit(&ancs_c.state, ANCS_BT_CONNECTED)){
        // In case a GATT message came after a connection has dropped,
        // ignore the message
        GATT_bm_free(&pMsg->msg, pMsg->method);
        return;
    }

    if(!atomic_test_bit(&ancs_c.state, ANCS_BT_DISCOVERY_COMPLETE)){
        AncsApp_discoverService(pMsg);
    } else if (pMsg->method == ATT_HANDLE_VALUE_NOTI ||
         pMsg->method == ATT_HANDLE_VALUE_IND) {
      // Now in ancs_client.c
      Ancs_handleNotification(pMsg);
    } else if ((pMsg->method == ATT_READ_RSP) ||
            ((pMsg->method == ATT_ERROR_RSP) &&
             (pMsg->msg.errorRsp.reqOpcode == ATT_READ_REQ))){

    } else if (pMsg->method == ATT_WRITE_RSP) {
        /* ATT Write Response has no handle. The serialized CCCD state tells
         * us whether this response belongs to a subscription or Control Point. */
        if(ancs_write_pending == ANCS_WRITE_DS_CCCD)
        {
            ancs_write_pending = ANCS_WRITE_NONE;
            PRINT("  [ANCSC] DS subscribed confirmed ccc=0x%X\n",
                  ancs_c.handle_ds_ccc);
            tmos_set_event(ancs_taskid, START_SUBSCRIPE_NOTISRC_EVT);
        }
        else if(ancs_write_pending == ANCS_WRITE_NS_CCCD)
        {
            ancs_write_pending = ANCS_WRITE_NONE;
            PRINT("  [ANCSC] NS subscribed confirmed ccc=0x%X\n",
                  ancs_c.handle_ns_ccc);
        }
        else if(atomic_test_bit(&ancs_c.state, ANCS_CP_WRITE_PENDING))
        {
            bt_ancs_write_cb write_cb = ancs_c.cp_write_cb;

            atomic_clear_bit(&ancs_c.state, ANCS_CP_WRITE_PENDING);
            if (write_cb) {
                write_cb(&ancs_c, 0);
            }
        }
        else
        {
            PRINT("  [ANCSC] unexpected write response\n");
        }
    } else if ((pMsg->method == ATT_ERROR_RSP) &&
             (pMsg->msg.errorRsp.reqOpcode == ATT_WRITE_REQ)){
        uint16_t handle = pMsg->msg.errorRsp.handle;
        uint8_t err = pMsg->msg.errorRsp.errCode;

        if(ancs_write_pending == ANCS_WRITE_DS_CCCD ||
           handle == ancs_c.handle_ds_ccc)
        {
            ancs_write_pending = ANCS_WRITE_NONE;
            atomic_clear_bit(&ancs_c.state, ANCS_DS_NOTIF_ENABLED);
            PRINT("  [ANCSC] DS subscribe error: ccc=0x%X err=0x%02X\n",
                  handle, err);
            tmos_start_task(ancs_taskid, START_SUBSCRIPE_NOTIDATA_EVT,
                            MS1_TO_SYSTEM_TIME(500));
        }
        else if(ancs_write_pending == ANCS_WRITE_NS_CCCD ||
                handle == ancs_c.handle_ns_ccc)
        {
            ancs_write_pending = ANCS_WRITE_NONE;
            atomic_clear_bit(&ancs_c.state, ANCS_NS_NOTIF_ENABLED);
            PRINT("  [ANCSC] NS subscribe error: ccc=0x%X err=0x%02X\n",
                  handle, err);
            tmos_start_task(ancs_taskid, START_SUBSCRIPE_NOTISRC_EVT,
                            MS1_TO_SYSTEM_TIME(500));
        }
        else if(handle == ancs_c.handle_cp &&
                atomic_test_bit(&ancs_c.state, ANCS_CP_WRITE_PENDING))
        {
            bt_ancs_write_cb write_cb = ancs_c.cp_write_cb;

            atomic_clear_bit(&ancs_c.state, ANCS_CP_WRITE_PENDING);
            if (write_cb) {
                write_cb(&ancs_c, err);
            }
        }
        else
        {
            PRINT("  [ANCSC] write error: handle=0x%X err=0x%02X\n",
                  handle, err);
        }
    } else if(pMsg->method == ATT_ERROR_RSP){
        PRINT("response %#x error: %#x\n", pMsg->msg.errorRsp.reqOpcode,
                pMsg->msg.errorRsp.errCode);
    }

    GATT_bm_free(&pMsg->msg, pMsg->method);
}

/*********************************************************************
 * @fn      central_ProcessTMOSMsg
 *
 * @brief   Process an incoming task message.
 *
 * @param   pMsg - message to process
 *
 * @return  none
 */
static void AncsProcessTMOSMsg(tmos_event_hdr_t *pMsg)
{
    switch(pMsg->event)
    {
        case GATT_MSG_EVENT:
            AncsProcessGATTMsg((gattMsgEvent_t *)pMsg);
            break;
    }
}

/*********************************************************************
 * @fn      Peripheral_LinkEstablished
 *
 * @brief   Process link established.
 *
 * @param   pEvent - event to process
 *
 * @return  none
 */
static void Peripheral_LinkEstablished(gapRoleEvent_t *pEvent)
{
    gapEstLinkReqEvent_t *event = (gapEstLinkReqEvent_t *)pEvent;

    // See if already connected
    if(ancs_conn_list.connHandle != GAP_CONNHANDLE_INIT)
    {
        GAPRole_TerminateLink(pEvent->linkCmpl.connectionHandle);
        PRINT("Connection max...\n");
    }
    else
    {
        ancs_conn_list.connHandle = event->connectionHandle;
        ancs_conn_list.connInterval = event->connInterval;
        ancs_conn_list.connSlaveLatency = event->connLatency;
        ancs_conn_list.connTimeout = event->connTimeout;

        ancs_c.conn = ancs_conn_list.connHandle;
        ancs_write_pending = ANCS_WRITE_NONE;
        atomic_set_bit(&ancs_c.state, ANCS_BT_CONNECTED);
        ancs_ble_connected = 1;
        /* 连接期间允许写入时间：小程序可能在时钟页直接连接后同步，
         * 不一定先进入设备的「蓝牙时间同步」页。窗口在断开时关闭。 */
        TimeSync_SetWindowOpen(1);
        EPD_UpdateClockBluetoothIcon(1);

        // Ask the phone to move into an authenticated/bonded session early.
        tmos_start_task(ancs_taskid, PAIRING_TRIGGER_EVT,
                        MS1_TO_SYSTEM_TIME(DEFAULT_SECURITY_REQ_DELAY_MS));

        // Set timer for param update event
        tmos_start_task(ancs_taskid, START_PARAM_UPDATE_EVT, DEFAULT_PARAM_UPDATE_DELAY);


        discoveryState = DISC_ANCS_START;
        PRINT("Conn: %d - params: %d %d %d\n", event->connectionHandle,
                event->connInterval, event->connLatency, event->connTimeout);
    }
}

/*********************************************************************
 * @fn      Peripheral_LinkTerminated
 *
 * @brief   Process link terminated.
 *
 * @param   pEvent - event to process
 *
 * @return  none
 */
static void Peripheral_LinkTerminated(gapRoleEvent_t *pEvent)
{
    gapTerminateLinkEvent_t *event = (gapTerminateLinkEvent_t *)pEvent;

    if(event->connectionHandle == ancs_conn_list.connHandle)
    {
        pending_passcode_valid = 0;
        ancs_ble_connected = 0;
        TimeSync_SetWindowOpen(0);
        EPD_UpdateClockBluetoothIcon(0);
        ancs_write_pending = ANCS_WRITE_NONE;
        tmos_stop_task(ancs_taskid, PAIRING_TRIGGER_EVT);
        tmos_stop_task(ancs_taskid, START_SUBSCRIPE_NOTIDATA_EVT);
        tmos_stop_task(ancs_taskid, START_SUBSCRIPE_NOTISRC_EVT);
        ancs_conn_list.connHandle = GAP_CONNHANDLE_INIT;
        ancs_conn_list.connInterval = 0;
        ancs_conn_list.connSlaveLatency = 0;
        ancs_conn_list.connTimeout = 0;

        /* 不在这里自动重开广播：是否广播由应用层（蓝牙同步页面）决定，
         * 否则断开连接后设备会重新变得可被搜索。 */

        ancs_reinit(&ancs_c);
    }
    else
    {
        PRINT("ERR..\n");
    }
}

static void AncsParamUpdateCB(uint16_t connHandle, uint16_t connInterval,
        uint16_t connSlaveLatency, uint16_t connTimeout)
{
    if(connHandle == ancs_conn_list.connHandle)
    {
        ancs_conn_list.connInterval = connInterval;
        ancs_conn_list.connSlaveLatency = connSlaveLatency;
        ancs_conn_list.connTimeout = connTimeout;

        PRINT("update: %d - params: %d %d %d\n", connHandle,
                        connInterval, connSlaveLatency, connTimeout);
    }
    else
    {
        PRINT("ERR..\n");
    }
}

static void AncsStateNotificationCB(gapRole_States_t newState, gapRoleEvent_t *pEvent)
{
    switch(newState & GAPROLE_STATE_ADV_MASK)
    {
        case GAPROLE_STARTED:
        {
            uint8_t ownAddr[6];
            GAPRole_GetParameter(GAPROLE_BD_ADDR, ownAddr);
            GAP_ConfigDeviceAddr(ADDRTYPE_STATIC, ownAddr);
            PRINT("Initialized..\n");
            break;
        }

        case GAPROLE_ADVERTISING:
            if(pEvent->gap.opcode == GAP_LINK_TERMINATED_EVENT)
            {
                Peripheral_LinkTerminated(pEvent);
                pending_passcode_valid = 0;
                tmos_stop_task(ancs_taskid, PASSCODE_DISPLAY_EVT);
                ancs_ble_connected = 0;
                EPD_UpdateClockBluetoothIcon(0);
                /* 仍在蓝牙同步等待页时保持覆盖层：一旦解锁，下一次时钟 tick
                 * 会把等待页刷成时钟主页，看起来像"连接失败直接跳回主页"。 */
                if(App_TimeSyncUiActive())
                {
                    EPD_SetOverlayLock(1);
                }
                else
                {
                    EPD_SetOverlayLock(0);
                }
                /* 时钟页（含同步等待页）必须恢复广播：同步成功或被断开后
                 * 若不再广播，设备就再也搜不到、无法重连。 */
                if(App_BleAdvertisingWanted())
                {
                    Ancs_SetAdvertising(1);
                    tmos_start_task(ancs_taskid, ADV_RESTORE_EVT,
                                    MS1_TO_SYSTEM_TIME(100));
                }
                PRINT("Disconnected.. Reason:%x\n", pEvent->linkTerminate.reason);
                PRINT("Advertising..\n");
            }
            else if(pEvent->gap.opcode == GAP_MAKE_DISCOVERABLE_DONE_EVENT)
            {
                PRINT("Advertising..\n");
            }
            break;

        case GAPROLE_CONNECTED:
            if(pEvent->gap.opcode == GAP_LINK_ESTABLISHED_EVENT)
            {
                Peripheral_LinkEstablished(pEvent);
                PRINT("Connected..\n");
            }
            break;

        case GAPROLE_CONNECTED_ADV:
            if(pEvent->gap.opcode == GAP_MAKE_DISCOVERABLE_DONE_EVENT)
            {
                PRINT("Connected Advertising..\n");
            }
            break;

        case GAPROLE_WAITING:
            if(pEvent->gap.opcode == GAP_END_DISCOVERABLE_DONE_EVENT)
            {
                PRINT("Waiting for advertising..\n");
            }
            else if(pEvent->gap.opcode == GAP_LINK_TERMINATED_EVENT)
            {
                Peripheral_LinkTerminated(pEvent);
                pending_passcode_valid = 0;
                tmos_stop_task(ancs_taskid, PASSCODE_DISPLAY_EVT);
                ancs_ble_connected = 0;
                EPD_UpdateClockBluetoothIcon(0);
                /* 同 GAPROLE_ADVERTISING 分支：同步等待页保持屏幕，时钟页恢复广播 */
                if(App_TimeSyncUiActive())
                {
                    EPD_SetOverlayLock(1);
                }
                else
                {
                    EPD_SetOverlayLock(0);
                }
                if(App_BleAdvertisingWanted())
                {
                    Ancs_SetAdvertising(1);
                    tmos_start_task(ancs_taskid, ADV_RESTORE_EVT,
                                    MS1_TO_SYSTEM_TIME(100));
                }
                PRINT("Disconnected.. Reason:%x\n", pEvent->linkTerminate.reason);
            }
            else if(pEvent->gap.opcode == GAP_LINK_ESTABLISHED_EVENT)
            {
                if(pEvent->gap.hdr.status != SUCCESS)
                {
                    PRINT("Waiting for advertising..\n");
                }
                else
                {
                    PRINT("Error..\n");
                }
            }
            else
            {
                PRINT("Error..%x\n", pEvent->gap.opcode);
            }
            break;

        case GAPROLE_ERROR:
            PRINT("Error..\n");
            break;

        default:
            break;
    }
}

/*********************************************************************
 * @fn      pairStateCB
 *
 * @brief   Pairing state callback.
 *
 * @return  none
 */
static void AncsPairStateCB(uint16_t connHandle, uint8_t state, uint8_t status)
{
    if(state == GAPBOND_PAIRING_STATE_STARTED)
    {
        ancs_pairing_success_refresh_pending = 0;
        tmos_stop_task(ancs_taskid, PAIRING_SUCCESS_RESTORE_EVT);
        pending_pairing_success_valid = 0;
        tmos_stop_task(ancs_taskid, PAIRING_TRIGGER_EVT);
        PRINT("Pairing started:%d\n", status);
    }
    else if(state == GAPBOND_PAIRING_STATE_COMPLETE)
    {
        if(status == SUCCESS)
        {
            pending_passcode_valid = 0;
            tmos_stop_task(ancs_taskid, PASSCODE_DISPLAY_EVT);
            tmos_stop_task(ancs_taskid, PAIRING_SUCCESS_RESTORE_EVT);
            tmos_stop_task(ancs_taskid, PAIRING_TRIGGER_EVT);
            pending_pairing_success_valid = 1;
            tmos_set_event(ancs_taskid, PAIRING_SUCCESS_DISPLAY_EVT);
            PRINT("Pairing success\n");
        }
        else
        {
            pending_passcode_valid = 0;
            tmos_stop_task(ancs_taskid, PASSCODE_DISPLAY_EVT);
            tmos_stop_task(ancs_taskid, PAIRING_SUCCESS_RESTORE_EVT);
            tmos_stop_task(ancs_taskid, PAIRING_TRIGGER_EVT);
            pending_pairing_success_valid = 0;
            ancs_pairing_success_refresh_pending = 0;
            /* 同步等待页仍占屏时不解锁，避免配对失败后立刻跳回时钟主页 */
            if(App_TimeSyncUiActive())
            {
                EPD_SetOverlayLock(1);
            }
            else
            {
                EPD_SetOverlayLock(0);
            }
            PRINT("Pairing fail, status:%02X\n", status);
        }
    }
    else if(state == GAPBOND_PAIRING_STATE_BONDED)
    {
        if(status == SUCCESS)
        {
            if(App_TimeSyncUiActive())
            {
                EPD_SetOverlayLock(1);
            }
            else
            {
                EPD_SetOverlayLock(0);
            }
            PRINT("Bonding success\n");
            tmos_set_event(ancs_taskid, START_DISCOVER_EVT);
        }
    }
    else if(state == GAPBOND_PAIRING_STATE_BOND_SAVED)
    {
        if(status == SUCCESS)
        {
            if(App_TimeSyncUiActive())
            {
                EPD_SetOverlayLock(1);
            }
            else
            {
                EPD_SetOverlayLock(0);
            }
            PRINT("Bond save success\n");

            tmos_set_event(ancs_taskid, START_DISCOVER_EVT);
        }
        else
        {
            PRINT("Bond save failed: %d\n", status);
        }
    }
}

/*********************************************************************
 * @fn      centralPasscodeCB
 *
 * @brief   Passcode callback.
 *
 * @return  none
 */
static void AncsPasscodeCB(uint8_t *deviceAddr, uint16_t connectionHandle,
                              uint8_t uiInputs, uint8_t uiOutputs)
{
    uint32_t passcode;

    // Create random passcode
    passcode = tmos_rand();
    passcode %= 1000000;
    // Display passcode to user
    if(uiOutputs != 0)
    {
        PRINT("Passcode:%06d\n", (int)passcode);
#if ANCS_SHOW_PASSCODE
        /* 在墨水屏上显示配对码 */
        pending_passcode = passcode;
        pending_passcode_valid = 1;
#endif
    }
    // Send passcode response
    {
        bStatus_t rspStatus = GAPBondMgr_PasscodeRsp(connectionHandle, SUCCESS, passcode);
        (void)rspStatus;
        PRINT("Passcode response:%d\n", rspStatus);
    }

    /* Let the SMP exchange finish before starting the blocking EPD refresh. */
    if(uiOutputs != 0)
    {
#if ANCS_SHOW_PASSCODE
        tmos_start_task(ancs_taskid, PASSCODE_DISPLAY_EVT,
                        MS1_TO_SYSTEM_TIME(800));
#endif
    }
}



/*********************************************************************
 * @fn      centralGATTDiscoveryEvent
 *
 * @brief   Process GATT discovery event
 *
 * @return  none
 */
static void AncsApp_discoverService(gattMsgEvent_t *pMsg)
{

    switch (discoveryState)
    {
      case DISC_ANCS_START:
        {
          uint8_t uuid[ATT_UUID_SIZE] = {ANCS_SVC_UUID};

          /* 每次连接都从干净状态开始发现。句柄缓存必须清空：残留上一次连接的
           * 句柄会让 CCCD 发现被跳过（判断条件是 cache == 0），订阅于是写入
           * 句柄 0 得到 ATT_ERR_INVALID_HANDLE，并在重试里死循环。 */
          tmos_memset(Ancs_handleCache, 0, sizeof(Ancs_handleCache));
          Ancs_svcStartHdl = Ancs_svcEndHdl = 0;
          Ancs_endHdlIdx = 0;
          isNotifCCCD = FALSE;

          // Discover ANCS service by UUID
          GATT_DiscPrimaryServiceByUUID(ancs_c.conn, uuid,
                                        ATT_UUID_SIZE, ancs_taskid);

          discoveryState = DISC_ANCS_SVC;
        }
        break;

      case DISC_ANCS_SVC:
        // Service found, store handles
        if (pMsg->method == ATT_FIND_BY_TYPE_VALUE_RSP &&
            pMsg->msg.findByTypeValueRsp.numInfo > 0)
        {
          Ancs_svcStartHdl =
            ATT_ATTR_HANDLE(pMsg->msg.findByTypeValueRsp.pHandlesInfo, 0);
          Ancs_svcEndHdl =
            ATT_GRP_END_HANDLE(pMsg->msg.findByTypeValueRsp.pHandlesInfo, 0);
        }

        // If procedure complete
        if ((pMsg->method == ATT_FIND_BY_TYPE_VALUE_RSP  &&
             pMsg->hdr.status == bleProcedureComplete) ||
            (pMsg->method == ATT_ERROR_RSP))
        {
          // If service found
          if (Ancs_svcStartHdl != 0)
          {
            // Discover all characteristics
            GATT_DiscAllChars(pMsg->connHandle, Ancs_svcStartHdl,
                              Ancs_svcEndHdl, ancs_taskid);

            discoveryState = DISC_ANCS_CHAR;
          }
          else
          {
            // Service not found
            discoveryState = DISC_FAILED;
            PRINT("ANCS SVC not present\n");
          }
        }
        break;

      case DISC_ANCS_CHAR:
        {
          // Characteristics found, chache them
          uint8_t   *pHandleValuePairList;
          uint16_t  handle = 0;
          uint16_t  uuid;
          if (pMsg->method == ATT_READ_BY_TYPE_RSP &&
              pMsg->msg.readByTypeRsp.numPairs > 0 &&
              pMsg->msg.readByTypeRsp.len == CHAR_DESC_HDL_UUID128_LEN)
          {
            pHandleValuePairList = pMsg->msg.readByTypeRsp.pDataList;
            uint8_t i;
            // For each handle value pair in the list of chars in ANCS service
            for (i = pMsg->msg.readByTypeRsp.numPairs; i > 0; i--)
            {
              // Parse characteristic declaration
              handle = BUILD_UINT16(pHandleValuePairList[3],
                                    pHandleValuePairList[4]);
              uuid = BUILD_UINT16(pHandleValuePairList[5],
                                  pHandleValuePairList[6]);

              // If looking for end handle
              if (Ancs_endHdlIdx != 0)
              {
                // End handle is characteristic declaration handle - 1
                  Ancs_handleCache[Ancs_endHdlIdx] =
                          BUILD_UINT16(pHandleValuePairList[0],
                                      pHandleValuePairList[1]) - 1;

                  Ancs_endHdlIdx = 0;
              }

              // If UUID is of interest, cache handle
              switch (uuid)
              {
                case ANCS_NOTIF_SRC_CHAR_UUID:
                    ancs_c.handle_ns = handle;
                    Ancs_handleCache[HDL_ANCS_NTF_NOTIF_START] = handle;
                    Ancs_endHdlIdx = HDL_ANCS_NTF_NOTIF_END;
                    break;

                case ANCS_CTRL_PT_CHAR_UUID:
                    ancs_c.handle_cp = handle;
                    Ancs_handleCache[HDL_ANCS_CTRL_PT_START] = handle;
                    Ancs_endHdlIdx = HDL_ANCS_CTRL_PT_END;
                    break;

                case ANCS_DATA_SRC_CHAR_UUID:
                    ancs_c.handle_ds = handle;
                    Ancs_handleCache[HDL_ANCS_DATA_SRC_START] = handle;
                    Ancs_endHdlIdx = HDL_ANCS_DATA_SRC_END;
                    break;

                default:
                    break;
              }

              pHandleValuePairList += CHAR_DESC_HDL_UUID128_LEN;
            }
          }

          // If procedure complete
          if ((pMsg->method == ATT_READ_BY_TYPE_RSP  &&
               pMsg->hdr.status == bleProcedureComplete) ||
              (pMsg->method == ATT_ERROR_RSP))
          {
            // Special case of end handle at end of service
            if (Ancs_endHdlIdx != 0)
            {
              Ancs_handleCache[Ancs_endHdlIdx] = Ancs_svcEndHdl;
              Ancs_endHdlIdx = 0;
            }

            // If notification source char is missing, there is something wrong
            if (Ancs_handleCache[HDL_ANCS_NTF_NOTIF_START] == 0)
            {
              PRINT("Notif src not found\n");
              discoveryState = DISC_FAILED;
            }
            else if (Ancs_handleCache[HDL_ANCS_NTF_NOTIF_START] <
                     Ancs_handleCache[HDL_ANCS_NTF_NOTIF_END])
            {
              // Discover ANCS Notification Source CCCD
              GATT_DiscAllCharDescs(pMsg->connHandle,
                                    Ancs_handleCache[HDL_ANCS_NTF_NOTIF_START] + 1,
                                    Ancs_handleCache[HDL_ANCS_NTF_NOTIF_END],
                                    ancs_taskid);
              isNotifCCCD = TRUE;
              discoveryState = DISC_ANCS_CCCD;
            }
            else
            {
              PRINT("CCCD missing\n");
              // Missing required characteristic descriptor
              Ancs_handleCache[HDL_ANCS_NTF_NOTIF_START] = 0;
              discoveryState = DISC_FAILED;
            }
          }
          // Discover all characteristics of ANCS service until end handle
          else
          {
            GATT_DiscAllChars(pMsg->connHandle, handle+1,
                              Ancs_svcEndHdl, ancs_taskid);

          }

        }
        break;

      case DISC_ANCS_CCCD:
        {
          // Characteristic descriptors found
          if (pMsg->method == ATT_FIND_INFO_RSP &&
              pMsg->msg.findInfoRsp.numInfo > 0 &&
              pMsg->msg.findInfoRsp.format == 0x01)
          {
            uint8_t i;
            // For each handle/uuid pair
            for (i = 0; i < pMsg->msg.findInfoRsp.numInfo; i++)
            {
              // Look for CCCD
              if (ATT_BT_PAIR_UUID(pMsg->msg.findInfoRsp.pInfo, i) ==
                  GATT_CLIENT_CHAR_CFG_UUID)
              {
                // CCCD found
                // if it is Notification Source CCCD
                if (isNotifCCCD == TRUE)
                {
                    ancs_c.handle_ns_ccc =
                            ATT_BT_PAIR_HANDLE(pMsg->msg.findInfoRsp.pInfo, i);
                    Ancs_handleCache[HDL_ANCS_NTF_CCCD] =
                            ATT_BT_PAIR_HANDLE(pMsg->msg.findInfoRsp.pInfo, i);
                }
                // else it is Data Source CCCD
                else
                {
                    ancs_c.handle_ds_ccc =
                            ATT_BT_PAIR_HANDLE(pMsg->msg.findInfoRsp.pInfo, i);
                    Ancs_handleCache[HDL_ANCS_DATA_SRC_CCCD] =
                            ATT_BT_PAIR_HANDLE(pMsg->msg.findInfoRsp.pInfo, i);
                }
                break;
              }
            }
          }

          // If procedure complete
          if ((pMsg->method == ATT_FIND_INFO_RSP  &&
               pMsg->hdr.status == bleProcedureComplete) ||
              (pMsg->method == ATT_ERROR_RSP))
          {
            // Discover ANCS Data Source characteristic descriptors
            if (isNotifCCCD == TRUE &&
                Ancs_handleCache[HDL_ANCS_DATA_SRC_CCCD] == 0)
            {
              GATT_DiscAllCharDescs(pMsg->connHandle,
                                    Ancs_handleCache[HDL_ANCS_DATA_SRC_START] + 1,
                                    Ancs_handleCache[HDL_ANCS_DATA_SRC_END],
                                    ancs_taskid);

              isNotifCCCD = FALSE;

            }
            else
            {
              discoveryState = DISC_IDLE;
              atomic_set_bit(&ancs_c.state, ANCS_BT_DISCOVERY_COMPLETE);
              PRINT("discover complete\n");
              PRINT("  [ANCSC] handles: cp=0x%X ns=0x%X ns_ccc=0x%X ds=0x%X ds_ccc=0x%X\n",
                  ancs_c.handle_cp, ancs_c.handle_ns, ancs_c.handle_ns_ccc,
                  ancs_c.handle_ds, ancs_c.handle_ds_ccc);
              tmos_set_event(ancs_taskid, START_SUBSCRIPE_NOTIDATA_EVT);

            }
          }
        }
        break;

      default:
        break;
    }
}


/************************ endfile @ central **************************/
