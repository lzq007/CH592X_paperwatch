/********************************** (C) COPYRIGHT *******************************
 * File Name          : EPD_Display.h
 * Author             : WCH
 * Version            : V1.0
 * Date               : 2026/08/20
 * Description        : 1.22 inch EPD display helpers
 *********************************************************************************/

#ifndef __EPD_DISPLAY_H
#define __EPD_DISPLAY_H

#ifdef __cplusplus
extern "C" {
#endif

#include "MCU_RTC.h"

#define EPD_MSG_LINE_LEN  40

/* 手动设定时间的可编辑字段，顺序即按键切换顺序：
 *   年 -> 月 -> 日 -> 时 -> 分 -> 返回 -> 保存
 * 「返回」在左下、「保存」在右下：从「分」按下一项先到左下角的「返回」，
 * 再往右到「保存」，与屏幕上的位置一致；「保存」放最后，按完即写入。 */
typedef enum
{
    EPD_TS_YEAR = 0,
    EPD_TS_MONTH,
    EPD_TS_DAY,
    EPD_TS_HOUR,
    EPD_TS_MINUTE,
    EPD_TS_BACK,        /* 底部「返回」按钮 */
    EPD_TS_SAVE,        /* 底部「保存」按钮 */
    EPD_TS_COUNT,
} epd_timeset_field_t;

/* 设置页选项顺序 */
typedef enum
{
    EPD_SET_TIME = 0,
    EPD_SET_BUZZER,
    EPD_SET_REFRESH,   /* 全刷间隔 */
    EPD_SET_BATCAL,    /* 电池校准：把当前电压当作满电 */
    EPD_SET_RETURN,
    EPD_SET_COUNT,
} epd_set_item_t;

void EPD_Show_Init(void);
void EPD_Show_Notification(const char *app_name, const char *title, const char *message);
void EPD_Show_NotificationSilent(const char *app_name, const char *title, const char *message);
void EPD_Show_Clock(const MCU_RTC_Time *time, uint8_t has_message);
void EPD_Show_ClockPartial(const MCU_RTC_Time *time, uint8_t has_message);
void EPD_Show_TimeSyncWaiting(void);
void EPD_Show_TimeSyncSyncing(void);
void EPD_Show_TimeSyncSuccess(void);
void EPD_Show_TimeSyncFail(void);
void EPD_Show_TimeSyncTimeout(void);
void EPD_RequestFullRefreshOnce(void);
void EPD_UpdateClockMessageIcon(uint8_t show);
void EPD_UpdateClockBluetoothIcon(uint8_t show);
uint8_t EPD_IsBluetoothIconDirty(void);
void EPD_Show_Passcode(uint32_t passcode);
void EPD_Show_BluetoothConnected(void);
void EPD_Show_BootMenu(uint8_t bt_highlight, uint8_t force_redraw);
/* field: epd_timeset_field_t；editing=1 表示正在编辑该字段（显示横杠），
 * editing=0 表示导航态（选中项反显高亮）。 */
void EPD_Show_TimeSet(const MCU_RTC_Time *time, uint8_t field, uint8_t editing);
void EPD_Show_TimeSetFail(void);
void EPD_TimeSet_Invalidate(void);
void EPD_Show_SetMenu(uint8_t selection, uint8_t buzzer_on, uint8_t force_redraw);
/* 设置页「全刷间隔」项显示的分钟数，由 main 在设置变化时同步过来 */
void EPD_SetMenu_SetRefreshMinutes(uint8_t minutes);
/* 电池校准确认框：yes_selected=1 时默认高亮「是」 */
void EPD_Show_ConfirmBatCal(uint8_t yes_selected);
void EPD_SetMenu_Invalidate(void);
void EPD_SetOverlayLock(uint8_t locked);
uint8_t EPD_IsOverlayLocked(void);

#ifdef __cplusplus
}
#endif

#endif /* __EPD_DISPLAY_H */
