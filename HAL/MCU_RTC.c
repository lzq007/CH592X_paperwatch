#include "MCU_RTC.h"
#include "RTC.h"

/* ==================== MCU 片内 RTC ==================== */

/* 上电后从固定时间开始走时（没有后备电池，掉电即丢）。
 * 需要准确时间时用「手动设定时间」或蓝牙同步写入。 */
#define MCU_RTC_START_YEAR   2026
#define MCU_RTC_START_MONTH  1
#define MCU_RTC_START_DAY    1
#define MCU_RTC_START_HOUR   0
#define MCU_RTC_START_MINUTE 0
#define MCU_RTC_START_SECOND 0

static uint8_t mcu_rtc_begin_done = 0;

/* 校时偏移。R32_RTC_CNT_32K 同时是 TMOS 的时基，RTC_InitTime() 会重写它，
 * 把已经排期的定时器全部打乱（CLOCK_TICK 停摆、蓝牙应用层事件滞后，
 * 表现为屏幕卡住且断开后不恢复广播）。所以校时只记录偏移，读时间时在
 * 硬件读数上叠加，绝不回写 RTC 计数器。 */
static int32_t mcu_rtc_offset_sec;

/* 公历日期 <-> 自 1970-01-01 的秒数（Howard Hinnant 算法） */
static int32_t mcu_days_from_civil(int y, int m, int d)
{
    int era, yoe, doy, doe;

    y -= (m <= 2);
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = y - era * 400;
    doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static void mcu_civil_from_days(int32_t z, int *y, int *m, int *d)
{
    int era, yoe, doy, mp, yy, doe;

    z += 719468;
    era = (z >= 0 ? z : z - 146096) / 146097;
    doe = z - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    yy = yoe + era * 400;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp + (mp < 10 ? 3 : -9);
    *y = yy + (*m <= 2);
}

static int32_t mcu_time_to_sec(const MCU_RTC_Time *t)
{
    return mcu_days_from_civil(t->year, t->month, t->day) * 86400 +
           (int32_t)t->hour * 3600 + (int32_t)t->minute * 60 + (int32_t)t->second;
}

static void mcu_sec_to_time(int32_t sec, MCU_RTC_Time *t)
{
    int32_t days = sec / 86400;
    int32_t rem = sec % 86400;
    int y, m, d;

    if(rem < 0)
    {
        rem += 86400;
        days--;
    }
    mcu_civil_from_days(days, &y, &m, &d);
    t->year = (uint16_t)y;
    t->month = (uint8_t)m;
    t->day = (uint8_t)d;
    t->hour = (uint8_t)(rem / 3600);
    t->minute = (uint8_t)((rem % 3600) / 60);
    t->second = (uint8_t)(rem % 60);
}

/* 只读硬件 RTC 时间（不含校时偏移） */
static void mcu_read_raw(MCU_RTC_Time *t)
{
    uint16_t y, mon, d, h, mi, s;

    RTC_GetTime(&y, &mon, &d, &h, &mi, &s);
    t->year = y;
    t->month = (uint8_t)mon;
    t->day = (uint8_t)d;
    t->hour = (uint8_t)h;
    t->minute = (uint8_t)mi;
    t->second = (uint8_t)s;
    t->weekday = 0;
}

/* RTC_GetTime 不返回星期，按年月日推算 */
static uint8_t mcu_weekday(uint16_t y, uint8_t mon, uint8_t d)
{
    static const uint8_t month_offset[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    uint16_t wy = y;

    if(mon < 3)
    {
        wy--;
    }
    return (uint8_t)((wy + wy / 4 - wy / 100 + wy / 400 +
                      month_offset[(mon >= 1 && mon <= 12) ? (mon - 1) : 0] +
                      d) % 7);
}

void MCU_RTC_Init(void)
{
    /* 32.768kHz 时钟由 HAL_TimeInit() 在 HAL_Init() 中配置 */
}

uint8_t MCU_RTC_Begin(MCU_RTC_Time *time)
{
    if(!mcu_rtc_begin_done)
    {
        MCU_RTC_Time raw;
        MCU_RTC_Time start;

        /* 硬件时间由 HAL_TimeInit() 的 RTC_InitTime(2020-01-01) 建立基准，
         * 这里只把显示时间平移到 MCU_RTC_START_*，不动计数器。 */
        mcu_read_raw(&raw);
        start.year = MCU_RTC_START_YEAR;
        start.month = MCU_RTC_START_MONTH;
        start.day = MCU_RTC_START_DAY;
        start.hour = MCU_RTC_START_HOUR;
        start.minute = MCU_RTC_START_MINUTE;
        start.second = MCU_RTC_START_SECOND;
        start.weekday = 0;
        mcu_rtc_offset_sec = mcu_time_to_sec(&start) - mcu_time_to_sec(&raw);
        mcu_rtc_begin_done = 1;
        PRINT("MCU RTC start %04u-%02u-%02u %02u:%02u:%02u\n",
              MCU_RTC_START_YEAR, MCU_RTC_START_MONTH, MCU_RTC_START_DAY,
              MCU_RTC_START_HOUR, MCU_RTC_START_MINUTE, MCU_RTC_START_SECOND);
    }

    if(!MCU_RTC_ReadTime(time))
    {
        return 0;
    }

    return 1;
}

uint8_t MCU_RTC_ReadTime(MCU_RTC_Time *time)
{
    MCU_RTC_Time raw;

    if(!time)
    {
        return 0;
    }

    mcu_read_raw(&raw);
    mcu_sec_to_time(mcu_time_to_sec(&raw) + mcu_rtc_offset_sec, time);
    time->weekday = mcu_weekday(time->year, time->month, time->day);

    return 1;
}

uint8_t MCU_RTC_SetTime(const MCU_RTC_Time *time)
{
    MCU_RTC_Time raw;

    if(!time)
    {
        return 0;
    }
    if(time->year < 2020 || time->year > 2064 ||
       time->month < 1 || time->month > 12 ||
       time->day < 1 || time->day > 31 ||
       time->hour > 23 || time->minute > 59 || time->second > 59)
    {
        return 0;
    }

    /* 只调整偏移量，调用 RTC_InitTime() 会重写 TMOS 的时基计数器。 */
    mcu_read_raw(&raw);
    mcu_rtc_offset_sec = mcu_time_to_sec(time) - mcu_time_to_sec(&raw);
    mcu_rtc_begin_done = 1;

    return 1;
}
