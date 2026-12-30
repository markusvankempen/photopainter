#ifndef PHOTOPAINTER_TIMEZONE_H
#define PHOTOPAINTER_TIMEZONE_H

#include <stdint.h>

typedef struct {
    int year, month, day, hour, minute, second;
} ZoneTime;

typedef struct {
    int eastern;
    int offset_minutes;
} TimeZone;

int zone_parse(const char *text, TimeZone *zone);
void zone_name(TimeZone zone, char *out, int size);
int zone_to_epoch(ZoneTime value, int64_t *epoch);
int zone_from_epoch(int64_t epoch, ZoneTime *value);
int zone_offset(TimeZone zone, int64_t utc);
int zone_utc_to_local(TimeZone zone, int64_t utc, ZoneTime *local);
int zone_local_to_utc(TimeZone zone, ZoneTime local, int64_t *utc);

#endif
