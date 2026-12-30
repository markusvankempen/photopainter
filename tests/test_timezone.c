#include "../Pico_ePaper_73/timezone.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static int64_t epoch(int year, int month, int day, int hour, int minute)
{
    int64_t value;
    assert(zone_to_epoch((ZoneTime){year, month, day, hour, minute, 0}, &value));
    return value;
}

int main(void)
{
    TimeZone zone;
    ZoneTime t;
    int64_t utc;
    assert(zone_parse("eastern", &zone));
    assert(zone_offset(zone, epoch(2027, 3, 14, 6, 59)) == -300);
    assert(zone_offset(zone, epoch(2027, 3, 14, 7, 0)) == -240);
    assert(zone_offset(zone, epoch(2027, 11, 7, 5, 59)) == -240);
    assert(zone_offset(zone, epoch(2027, 11, 7, 6, 0)) == -300);
    assert(zone_local_to_utc(zone, (ZoneTime){2027, 3, 14, 1, 59, 0}, &utc));
    assert(utc == epoch(2027, 3, 14, 6, 59));
    assert(!zone_local_to_utc(zone, (ZoneTime){2027, 3, 14, 2, 30, 0}, &utc));
    assert(zone_local_to_utc(zone, (ZoneTime){2027, 3, 14, 3, 0, 0}, &utc));
    assert(utc == epoch(2027, 3, 14, 7, 0));
    assert(zone_local_to_utc(zone, (ZoneTime){2027, 11, 7, 0, 59, 0}, &utc));
    assert(utc == epoch(2027, 11, 7, 4, 59));
    assert(!zone_local_to_utc(zone, (ZoneTime){2027, 11, 7, 1, 30, 0}, &utc));
    assert(zone_local_to_utc(zone, (ZoneTime){2027, 11, 7, 2, 30, 0}, &utc));
    assert(utc == epoch(2027, 11, 7, 7, 30));
    assert(zone_parse("utc+05:45", &zone));
    assert(zone_utc_to_local(zone, epoch(2028, 2, 29, 23, 30), &t));
    assert(t.year == 2028 && t.month == 3 && t.day == 1 && t.hour == 5 && t.minute == 15);
    assert(zone_local_to_utc(zone, t, &utc) && utc == epoch(2028, 2, 29, 23, 30));
    assert(!zone_parse("utc+14:30", &zone));
    assert(!zone_parse("utc+05:99", &zone));
    assert(!zone_parse("utc+5", &zone));
    const char *invalid[] = {"", "u", "ut", "utc+", "utc+0", "utc+05",
                             "utc+05:", "utc+05:0", "utc+05:001", "utc-14:01",
                             "utc+15:00", "utc+xx:00"};
    for (unsigned i = 0; i < sizeof invalid / sizeof invalid[0]; i++)
        assert(!zone_parse(invalid[i], &zone));
    assert(zone_parse("utc-14:00", &zone));
    assert(zone_local_to_utc(zone, (ZoneTime){2027, 1, 1, 0, 0, 0}, &utc));
    assert(utc == epoch(2027, 1, 1, 14, 0));
    assert(!zone_local_to_utc(zone, (ZoneTime){2099, 12, 31, 23, 0, 0}, &utc));
    assert(zone_parse("utc+14:00", &zone));
    assert(!zone_local_to_utc(zone, (ZoneTime){2000, 1, 1, 0, 0, 0}, &utc));
    assert(!zone_to_epoch((ZoneTime){2027, 2, 29, 0, 0, 0}, &utc));
    assert(zone_to_epoch((ZoneTime){2028, 2, 29, 23, 59, 59}, &utc));
    assert(zone_from_epoch(utc, &t) && t.year == 2028 && t.month == 2 && t.day == 29);
    assert(!zone_from_epoch(-1, &t));
    assert(!zone_to_epoch((ZoneTime){2100, 1, 1, 0, 0, 0}, &utc));
    puts("timezone tests passed");
    return 0;
}
