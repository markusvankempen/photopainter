#include "timezone.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static int month_length(int year, int month)
{
    static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return days[month - 1] + (month == 2 && year % 4 == 0);
}

int zone_to_epoch(ZoneTime t, int64_t *epoch)
{
    if (t.year < 2000 || t.year > 2099 || t.month < 1 || t.month > 12 ||
        t.day < 1 || t.day > month_length(t.year, t.month) ||
        t.hour < 0 || t.hour > 23 || t.minute < 0 || t.minute > 59 ||
        t.second < 0 || t.second > 59) return 0;
    int days = 0;
    for (int year = 2000; year < t.year; year++) days += 365 + (year % 4 == 0);
    for (int month = 1; month < t.month; month++) days += month_length(t.year, month);
    days += t.day - 1;
    *epoch = (int64_t)days * 86400 + t.hour * 3600 + t.minute * 60 + t.second;
    return 1;
}

int zone_from_epoch(int64_t epoch, ZoneTime *t)
{
    if (epoch < 0) return 0;
    int64_t days = epoch / 86400;
    int seconds = (int)(epoch % 86400);
    int year = 2000;
    while (year <= 2099 && days >= 365 + (year % 4 == 0))
        days -= 365 + (year++ % 4 == 0);
    if (year > 2099) return 0;
    int month = 1;
    while (days >= month_length(year, month)) days -= month_length(year, month++);
    *t = (ZoneTime){year, month, (int)days + 1, seconds / 3600,
                    seconds / 60 % 60, seconds % 60};
    return 1;
}

int zone_parse(const char *text, TimeZone *zone)
{
    if (strcmp(text, "eastern") == 0) {
        *zone = (TimeZone){1, 0};
        return 1;
    }
    if (strcmp(text, "utc") == 0) {
        *zone = (TimeZone){0, 0};
        return 1;
    }
    if (strncmp(text, "utc", 3) != 0 || (text[3] != '+' && text[3] != '-') ||
        !isdigit((unsigned char)text[4]) || !isdigit((unsigned char)text[5]) ||
        text[6] != ':' || !isdigit((unsigned char)text[7]) ||
        !isdigit((unsigned char)text[8]) || text[9] != 0) return 0;
    int hours = (text[4] - '0') * 10 + text[5] - '0';
    int minutes = (text[7] - '0') * 10 + text[8] - '0';
    if (hours > 14 || minutes >= 60 || (hours == 14 && minutes != 0)) return 0;
    *zone = (TimeZone){0, (text[3] == '-' ? -1 : 1) * (hours * 60 + minutes)};
    return 1;
}

void zone_name(TimeZone zone, char *out, int size)
{
    if (zone.eastern) snprintf(out, size, "eastern");
    else {
        int n = zone.offset_minutes;
        snprintf(out, size, "utc%c%02d:%02d", n < 0 ? '-' : '+',
                 (n < 0 ? -n : n) / 60, (n < 0 ? -n : n) % 60);
    }
}

int zone_offset(TimeZone zone, int64_t utc)
{
    if (!zone.eastern) return zone.offset_minutes;
    ZoneTime t;
    if (!zone_from_epoch(utc, &t)) return -300;
    int64_t march, november;
    zone_to_epoch((ZoneTime){t.year, 3, 1, 0, 0, 0}, &march);
    zone_to_epoch((ZoneTime){t.year, 11, 1, 0, 0, 0}, &november);
    int march_weekday = (int)((march / 86400 + 6) % 7);
    int november_weekday = (int)((november / 86400 + 6) % 7);
    march += (int64_t)((7 - march_weekday) % 7 + 7) * 86400 + 7 * 3600;
    november += (int64_t)((7 - november_weekday) % 7) * 86400 + 6 * 3600;
    return utc >= march && utc < november ? -240 : -300;
}

int zone_utc_to_local(TimeZone zone, int64_t utc, ZoneTime *local)
{
    return zone_from_epoch(utc + (int64_t)zone_offset(zone, utc) * 60, local);
}

int zone_local_to_utc(TimeZone zone, ZoneTime local, int64_t *utc)
{
    int64_t epoch;
    if (!zone_to_epoch(local, &epoch)) return 0;
    int offsets[] = {zone.eastern ? -300 : zone.offset_minutes, -240};
    int count = 0;
    for (int i = 0; i < (zone.eastern ? 2 : 1); i++) {
        int64_t candidate = epoch - (int64_t)offsets[i] * 60;
        if (zone_offset(zone, candidate) == offsets[i]) {
            ZoneTime check, utc_time;
            if (zone_from_epoch(candidate, &utc_time) &&
                zone_utc_to_local(zone, candidate, &check)) {
                *utc = candidate;
                count++;
            }
        }
    }
    return count == 1;
}
