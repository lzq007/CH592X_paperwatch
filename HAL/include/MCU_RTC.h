#ifndef __MCU_RTC_H__
#define __MCU_RTC_H__

#ifdef __cplusplus
extern "C" {
#endif

#include "CH59x_common.h"

/* MCU 片内 RTC（32.768kHz LSE 计数）。
 * 没有后备电池，掉电即丢失时间：上电从固定时间开始走，需要准确时间时
 * 用「手动设定时间」或蓝牙同步写入。
 * 校时只调整软件偏移，不改写 RTC 计数器——它同时是 TMOS 的运行时基。 */

typedef struct
{
    uint16_t year;
    uint8_t month;
    uint8_t day;
    uint8_t hour;
    uint8_t minute;
    uint8_t second;
    uint8_t weekday; /* 0 = Sunday, 6 = Saturday */
} MCU_RTC_Time;

void MCU_RTC_Init(void);
uint8_t MCU_RTC_Begin(MCU_RTC_Time *time);
uint8_t MCU_RTC_ReadTime(MCU_RTC_Time *time);
uint8_t MCU_RTC_SetTime(const MCU_RTC_Time *time);

#ifdef __cplusplus
}
#endif

#endif /* __MCU_RTC_H__ */
