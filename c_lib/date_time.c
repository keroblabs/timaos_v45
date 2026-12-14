#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "tima_libc.h"

#include <errno.h>

#define TM_YEAR_BASE 1900
#define EPOCH_YEAR 1970
#define MAX_YEAR 9999
#define SECONDS_PER_DAY INT64_C(86400)

static const char days[][4] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
static const char months[][4] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                 "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
static const uint8_t month_days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

static date_time_t local_tm;
static char local_buf[sizeof("Sun Jan 01 00:00:00 0001")];

static int days_in_month(int year, int month)
{
    bool_t leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    return month_days[month] + (month == 1 && leap);
}

static int64_t days_before_year(int year)
{
    int previous_year = year - 1;
    return INT64_C(365) * previous_year + previous_year / 4 - previous_year / 100 +
           previous_year / 400;
}

static bool_t date_is_valid(const date_time_t * tm)
{
    return tm != NULL && tm->tm_year >= 1 - TM_YEAR_BASE &&
           tm->tm_year <= MAX_YEAR - TM_YEAR_BASE && tm->tm_mon >= 0 && tm->tm_mon < 12 &&
           tm->tm_mday >= 1 &&
           tm->tm_mday <= days_in_month(tm->tm_year + TM_YEAR_BASE, tm->tm_mon) &&
           tm->tm_hour >= 0 && tm->tm_hour < 24 && tm->tm_min >= 0 && tm->tm_min < 60 &&
           tm->tm_sec >= 0 && tm->tm_sec < 60;
}

time_t tima_mktime(const date_time_t * tm)
{
    if (!date_is_valid(tm))
    {
        errno = EINVAL;
        return (time_t)-1;
    }

    int year = tm->tm_year + TM_YEAR_BASE;
    int64_t elapsed_days = days_before_year(year) - days_before_year(EPOCH_YEAR);
    for (int month = 0; month < tm->tm_mon; month++)
    {
        elapsed_days += days_in_month(year, month);
    }
    elapsed_days += tm->tm_mday - 1;
    int64_t seconds =
        elapsed_days * SECONDS_PER_DAY + tm->tm_hour * 3600 + tm->tm_min * 60 + tm->tm_sec;
    time_t timestamp = (time_t)seconds;
    if ((int64_t)timestamp != seconds)
    {
        errno = EOVERFLOW;
        return (time_t)-1;
    }
    return timestamp;
}

date_time_t * tima_localtime(time_t timestamp)
{
    int64_t epoch_days = days_before_year(EPOCH_YEAR);
    int64_t seconds = (int64_t)timestamp;
    if (seconds < -epoch_days * SECONDS_PER_DAY ||
        seconds >= (days_before_year(MAX_YEAR + 1) - epoch_days) * SECONDS_PER_DAY)
    {
        errno = EOVERFLOW;
        return NULL;
    }

    struct tm utc;
    if (gmtime_r(&timestamp, &utc) == NULL) return NULL;

    local_tm = (date_time_t){
        .tm_sec = utc.tm_sec,
        .tm_min = utc.tm_min,
        .tm_hour = utc.tm_hour,
        .tm_mday = utc.tm_mday,
        .tm_mon = utc.tm_mon,
        .tm_year = utc.tm_year,
        .tm_wday = utc.tm_wday,
        .tm_yday = utc.tm_yday,
        .tm_isdst = utc.tm_isdst,
    };
    return &local_tm;
}

char * tima_asctime(const date_time_t * tm)
{
    if (!date_is_valid(tm) || tm->tm_wday < 0 || tm->tm_wday >= 7)
    {
        errno = EINVAL;
        return NULL;
    }

    int length = snprintf(local_buf, sizeof(local_buf), "%s %s %02d %02d:%02d:%02d %04d",
                          days[tm->tm_wday], months[tm->tm_mon], tm->tm_mday, tm->tm_hour,
                          tm->tm_min, tm->tm_sec, tm->tm_year + TM_YEAR_BASE);
    return length >= 0 && (size_t)length < sizeof(local_buf) ? local_buf : NULL;
}

char * tima_ctime(time_t timestamp)
{
    const date_time_t * tm = tima_localtime(timestamp);
    return tm != NULL ? tima_asctime(tm) : NULL;
}
