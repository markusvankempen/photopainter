/*
 * Literature Clock for the Waveshare PhotoPainter (RP2040, 7.3" 7-color e-paper)
 * Author: Markus van Kempen <Markus.van.Kempen@gmail.com>
 * Version: see LITCLOCK_VERSION in examples/litclock.h, history in README.md
 */
#include "litclock.h"
#include "timezone.h"
#include "run_File.h"

#include "led.h"
#include "waveshare_PCF85063.h"
#include "DEV_Config.h"
void EPD_7IN3F_PinReport(void);          /* lib/e-Paper/EPD_7in3f.c */
void EPD_7IN3F_Debug(const char *arg);

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    ACT_NONE = 0,
    ACT_SHOW,
    ACT_NEXT,
    ACT_WAIT
};

#include "pico/multicore.h"
#include "hardware/sync.h"

static int g_interval = LITCLOCK_DEFAULT_MINUTES;
static int g_random = 0;
static TimeZone g_zone = {1, 0};
static int g_utc_ready;
static Time_data g_command_utc;

/* Core 1 owns the keyboard. Core 0 owns the card, the clock chip, and the
   panel. While core 0 is busy, core 1 answers the commands that only read
   these shared values and queues the rest for core 0. */
#define CMD_SLOTS 4
#define CMD_LEN 120
static char g_cmd[CMD_SLOTS][CMD_LEN];
static volatile uint32_t g_cmd_head;   /* written by core 1 */
static volatile uint32_t g_cmd_tail;   /* written by core 0 */
static volatile int g_busy;
static int g_panel_watch;               /* `panel watch`: print panel pins while idle */
static const char *volatile g_phase = "starting";
static volatile uint32_t g_snap_date;  /* YYYYMMDD of the time on the glass */
static volatile uint32_t g_snap_time;  /* HHMMSS */
static volatile uint32_t g_shown_ms;   /* uptime when the last page finished */
static volatile uint32_t g_wait_ms;    /* gap until the next page */
static uint32_t g_cmd_ms[CMD_SLOTS];   /* uptime when each queued line arrived */
static uint32_t g_arrival_ms;          /* arrival time of the command running now */

static Time_data add_minutes(Time_data t, int mins);
static int g_clock_set;                /* time or sync just set the clock */

static ZoneTime zone_time(Time_data t)
{
    return (ZoneTime){2000 + t.years, t.months, t.days, t.hours, t.minutes, t.seconds};
}

static Time_data device_time(ZoneTime t)
{
    return (Time_data){t.year - 2000, t.month, t.day, t.hour, t.minute, t.second};
}

static Time_data local_time(Time_data utc)
{
    int64_t epoch;
    ZoneTime local;
    if (utc.years == 0 || !zone_to_epoch(zone_time(utc), &epoch) ||
        !zone_utc_to_local(g_zone, epoch, &local)) return (Time_data){0};
    return device_time(local);
}

static int utc_from_local(Time_data local, Time_data *utc)
{
    int64_t epoch;
    ZoneTime result;
    if (!zone_local_to_utc(g_zone, zone_time(local), &epoch) ||
        !zone_from_epoch(epoch, &result) || result.year == 2000) return 0;
    *utc = device_time(result);
    return 1;
}

static int set_utc_clock(Time_data utc, int has_card)
{
    int64_t epoch;
    if (!has_card || utc.years == 0 || !zone_to_epoch(zone_time(utc), &epoch)) {
        printf("cannot set clock: valid UTC time and SD card required\n");
        return 0;
    }
    if (!litclock_remove_file("0:/utc.txt")) {
        printf("cannot invalidate UTC clock marker; clock not changed\n");
        return 0;
    }
    g_utc_ready = 0;
    PCF85063_SetTime_YMD(utc.years, utc.months, utc.days);
    PCF85063_SetTime_HMS(utc.hours, utc.minutes, utc.seconds);
    int64_t actual;
    if (!zone_to_epoch(zone_time(PCF85063_GetTime()), &actual) ||
        actual < epoch || actual > epoch + 2) {
        printf("RTC write verification failed; clock requires resync\n");
        g_utc_ready = 0;
        return 0;
    }
    if (!litclock_store_line("0:/utc.txt", "utc")) {
        printf("cannot save UTC clock marker; clock requires resync\n");
        g_utc_ready = 0;
        return 0;
    }
    g_utc_ready = 1;
    g_command_utc = utc;
    return 1;
}

/* Move a time forward by whole seconds, keeping the seconds field. */
static Time_data add_seconds(Time_data t, uint32_t secs)
{
    uint32_t total = (uint32_t)t.seconds + secs;
    UWORD keep = (UWORD)(total % 60);
    t = add_minutes(t, (int)(total / 60));
    t.seconds = keep;
    return t;
}

static void snapshot_time(Time_data t)
{
    g_snap_date = (uint32_t)(2000 + t.years) * 10000u + (uint32_t)t.months * 100u + t.days;
    g_snap_time = (uint32_t)t.hours * 10000u + (uint32_t)t.minutes * 100u + t.seconds;
}

static void set_busy(const char *phase)
{
    g_phase = phase;
    g_busy = 1;
}

static void set_idle(void)
{
    g_phase = "idle";
    g_busy = 0;
}

static void prompt(void)
{
    printf("> ");
    fflush(stdout);
}

static void print_about(void)
{
    printf("\n%s %s\n", LITCLOCK_NAME, LITCLOCK_VERSION);
    printf("Author:  %s\n", LITCLOCK_AUTHOR);
    printf("Email:   %s\n", LITCLOCK_EMAIL);
    printf("Built:   %s %s\n", __DATE__, __TIME__);
    printf("\n");
}

static void help_menu(void)
{
    printf("\n");
    printf("Literature clock. Type a command and press return.\n");
    printf("A command with no option prints the current setting.\n");
    printf("\n");
    printf("Type  help <topic>  for one page:\n");
    printf("  help time       set the clock, sync from the Mac\n");
    printf("  help screen     orient, interval, clock, date, format, ampm\n");
    printf("  help colors     color bg, text, time, phrase, title, greet\n");
    printf("  help greeting   greet, greetwhen, hello, picture, bands\n");
    printf("  help welcome    startup welcome message\n");
    printf("  help emoji      heart, laugh, eyes, fire, thumb, sun, flag\n");
    printf("  help pictures   show, next, test, image, list\n");
    printf("  help debug      status, rtc, debug, about\n");
    printf("  help all        every page in a row\n");
    printf("\n");
    printf("You can also type  help <command>,  for example  help interval.\n");
    printf("While the screen redraws (about 30 s) help, status, rtc and debug\n");
    printf("answer at once. Other commands wait and run when it finishes.\n");
    printf("\n");
}

static void help_time(void)
{
    printf("\n== time ==\n");
    printf("time                       show the clock\n");
    printf("time 8:15                  set hour and minute\n");
    printf("time 8:15:30               include seconds\n");
    printf("time 2026-10-07 8:15       set the date as well\n");
    printf("sync 2026-10-07 8:15:30    set the clock without redrawing\n");
    printf("syncutc 2026-10-07 12:15:30  set UTC time without redrawing\n");
    printf("timezone eastern|utc|utc+05:30  select time zone\n");
    printf("                           python3 scripts/sync_time.py sends it\n");
    printf("\n");
}

static void help_screen(void)
{
    printf("\n== screen ==\n");
    printf("orient upright|landscape   how the frame stands\n");
    printf("interval 1|5|10|15|30|60   minutes between pages, on clock marks\n");
    printf("interval random            a new gap each time, 1 to 15 minutes\n");
    printf("clock yes|no               time on the quote page\n");
    printf("date long|short|numeric    Wednesday, Oct 7 | Oct 7 | 2026-10-07\n");
    printf("date yes|no                show or hide the date\n");
    printf("format 12|24               8:15 or 08:15\n");
    printf("ampm yes|no                8:15 AM, only with format 12\n");
    printf("rules yes|no               colored lines under the date (default no)\n");
    printf("quotes yes|no              no = pictures only, no quotes (needs photos yes)\n");
    printf("photos yes|no              random pictures from pic/ on a schedule (default yes)\n");
    printf("                           photos no = quotes only\n");
    printf("photoevery 5|10|15|20|30|60  a picture window opens this often (default 60)\n");
    printf("photofor 1..60             minutes each window lasts, then quotes (default 5)\n");
    printf("photoat 0..59              minute past the hour the first window opens (default 2)\n");
    printf("photooverlay both|date|time|off  content on automatic photos (default both)\n");
    printf("photoposition top-left|top-right|bottom-left|bottom-right (default top-right)\n");
    printf("                           every 10, for 5, at 0: picture :00-:04, quotes :05-:09\n");
    printf("\n");
}

static void help_colors(void)
{
    printf("\n== colors ==\n");
    printf("color <which> <name>\n");
    printf("  which   bg text time phrase title greet\n");
    printf("  name    black white red yellow orange green blue\n");
    printf("examples\n");
    printf("  color bg white\n");
    printf("  color text black\n");
    printf("  color time red\n");
    printf("  color phrase red\n");
    printf("  color greet blue\n");
    printf("\n");
}

static void help_greeting(void)
{
    printf("\n== greeting page ==\n");
    printf("greet <text>               your line, e.g. greet to my love Stephanie :heart:\n");
    printf("greet none                 clear that line\n");
    printf("greet off                  never show the greeting page\n");
    printf("greetwhen off|day|hour|always\n");
    printf("                           never, once a day, once an hour, every page\n");
    printf("hello yes|no               Good morning, afternoon, or evening\n");
    printf("picture yes|no             sun and book\n");
    printf("bands yes|no               rainbow strip\n");
    printf("emoji ...                  see  help emoji\n");
    printf("\n");
}

static void help_welcome(void)
{
    printf("\n== startup welcome ==\n");
    printf("welcome                    show the saved message\n");
    printf("welcome <text>             set message (up to %d ASCII characters)\n", LITCLOCK_WELCOME_MAX);
    printf("welcome off                disable the startup welcome\n");
    printf("welcome default            restore the default welcome\n");
    printf("color greet red            set welcome and greeting text color\n");
    printf("Use :smile: or other emoji codes in the message.\n\n");
}

static void help_emoji(void)
{
    printf("\n== emoji ==\n");
    printf("Pictures are drawn in the panel colors. In a greet line use a code:\n");
    printf("  :heart: :joy: :eyes: :rofl: :fire: :thumb: :sun: :flag:\n");
    printf("emoji all                  show all of them under the greeting\n");
    printf("emoji heart joy fire       any mix of heart joy eyes rofl fire thumb sun flag\n");
    printf("emoji off                  hide the row\n");
    printf("\n");
}

static void help_pictures(void)
{
    printf("\n== pictures and tests ==\n");
    printf("show                       draw the current page again\n");
    printf("next                       another passage for this minute\n");
    printf("list                       BMP files in pic/\n");
    printf("image <name.bmp>           show one, e.g. image winston1_land.bmp\n");
    printf("test colors|bars|grid      test patterns\n");
    printf("test black|white|red|yellow|orange|green|blue\n");
    printf("                           a solid color\n");
    printf("\n");
}

static void help_debug(void)
{
    printf("\n== debug ==\n");
    printf("status                     every setting and both clocks\n");
    printf("rtc                        clock chip against the software clock\n");
    printf("debug                      uptime, battery, button, card\n");
    printf("about                      author, email, build date (also: version)\n");
    printf("\n");
}

static void print_help(const char *topic_in)
{
    char topic[24];
    snprintf(topic, sizeof topic, "%s", topic_in ? topic_in : "");
    for (char *p = topic; *p; p++) *p = (char)tolower((unsigned char)*p);
    int n = (int)strlen(topic);
    while (n > 0 && topic[n - 1] == ' ') topic[--n] = 0;

    if (!topic[0]) { help_menu(); return; }
    if (!strcmp(topic, "all")) {
        help_time(); help_screen(); help_colors(); help_greeting();
        watchdog_update();
        help_emoji(); help_pictures(); help_debug();
        return;
    }
    if (!strcmp(topic, "time") || !strcmp(topic, "sync") ||
        !strcmp(topic, "syncutc") || !strcmp(topic, "timezone")) help_time();
    else if (!strcmp(topic, "screen") || !strcmp(topic, "orient") || !strcmp(topic, "interval")
             || !strcmp(topic, "clock") || !strcmp(topic, "date") || !strcmp(topic, "format")
             || !strcmp(topic, "ampm") || !strcmp(topic, "rules") || !strcmp(topic, "photos")
             || !strcmp(topic, "quotes") || !strcmp(topic, "photoat") || !strcmp(topic, "photoevery")
             || !strcmp(topic, "photofor")) help_screen();
    else if (!strcmp(topic, "colors") || !strcmp(topic, "color")) help_colors();
    else if (!strcmp(topic, "greeting") || !strcmp(topic, "greet") || !strcmp(topic, "greetwhen")
             || !strcmp(topic, "hello") || !strcmp(topic, "picture") || !strcmp(topic, "bands")) help_greeting();
    else if (!strcmp(topic, "welcome")) help_welcome();
    else if (!strcmp(topic, "emoji")) help_emoji();
    else if (!strcmp(topic, "pictures") || !strcmp(topic, "images") || !strcmp(topic, "image")
             || !strcmp(topic, "show") || !strcmp(topic, "next") || !strcmp(topic, "test")
             || !strcmp(topic, "list")) help_pictures();
    else if (!strcmp(topic, "debug") || !strcmp(topic, "status") || !strcmp(topic, "rtc")
             || !strcmp(topic, "diag") || !strcmp(topic, "about") || !strcmp(topic, "version")) help_debug();
    else {
        printf("no help page for \"%s\". Type help for the list.\n", topic);
    }
}

static int word_is(const char *line, const char *cmd, const char **rest)
{
    int n = (int)strlen(cmd);
    if (strncmp(line, cmd, n) != 0) return 0;
    if (line[n] != 0 && line[n] != ' ') return 0;
    const char *p = line + n;
    while (*p == ' ') p++;
    *rest = p;
    return 1;
}

static int valid_hms(int h, int mi, int s)
{
    return h >= 0 && h <= 23 && mi >= 0 && mi <= 59 && s >= 0 && s <= 59;
}

static float measureVBAT(void);

static void print_status(Time_data now)
{
    char line[80];
    printf("=== STATUS (firmware %s) ===\r\n", LITCLOCK_VERSION);
    printf("software time: %04d-%02d-%02d %02d:%02d:%02d\n",
           2000 + now.years, now.months, now.days, now.hours, now.minutes, now.seconds);
    
    Time_data rtc = g_utc_ready ? local_time(PCF85063_GetTime()) : (Time_data){0};
    printf("RTC local:     %04d-%02d-%02d %02d:%02d:%02d\n",
           2000 + rtc.years, rtc.months, rtc.days, rtc.hours, rtc.minutes, rtc.seconds);
    
    int delta_min = (rtc.hours * 60 + rtc.minutes) - (now.hours * 60 + now.minutes);
    printf("RTC vs soft:   %d minutes%s\n", delta_min, 
           (rtc.years != now.years || rtc.months != now.months || rtc.days != now.days) ? " (different day)" : "");
    char zone[24];
    zone_name(g_zone, zone, sizeof zone);
    printf("timezone:      %s%s\n", zone, g_utc_ready ? "" : " (clock needs sync)");
    
    printf("battery:       %.2f V\n", measureVBAT());
    
    if (litclock_read_line("0:/orient.txt", line, sizeof line) && line[0])
        printf("orient:        %s\n", line);
    else
        printf("orient:        upright\n");
    
    if (g_random)
        printf("interval:      random (1-15 min)\n");
    else
        printf("interval:      %d min\n", g_interval);
    
    if (litclock_read_line("0:/greet.txt", line, sizeof line) && line[0])
        printf("greet:         %s\n", line);
    else
        printf("greet:         (default)\n");
    
    litclock_style_print();
}

static void remember_gap(int gap)
{
    if (gap == LITCLOCK_RANDOM) {
        g_random = 1;
        g_interval = 15;
    } else {
        g_random = 0;
        g_interval = gap;
    }
}

static int save_style(int has_card, const char *key, const char *value)
{
    if (!has_card || !litclock_style_set(key, value)) {
        printf("not saved: %s %s\n", key, value);
        return ACT_NONE;
    }
    printf("%s %s\n", key, value);
    return ACT_SHOW;
}

static void fold_ascii(char *s, int cap)
{
    int j = 0;
    for (int i = 0; s[i] && j < cap - 1; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c >= ' ' && c <= '~') s[j++] = (char)c;
    }
    s[j] = 0;
}

static int handle_command(char *line, Time_data *now, int has_card)
{
    while (*line == ' ') line++;
    if (!line[0]) return ACT_NONE;
    int nlen = (int)strlen(line);
    while (nlen > 0 && line[nlen - 1] == ' ') line[--nlen] = 0;

    for (char *p = line; *p && *p != ' '; p++)
        *p = (char)tolower((unsigned char)*p);

    const char *rest = line;
    if (strcmp(line, "about") == 0 || strcmp(line, "version") == 0) {
        print_about();
        return ACT_NONE;
    }
    if (word_is(line, "help", &rest) || strcmp(line, "?") == 0) {
        print_help(strcmp(line, "?") == 0 ? "" : rest);
        return ACT_NONE;
    }
    if (word_is(line, "status", &rest) || (word_is(line, "time", &rest) && rest[0] == 0)) {
        print_status(*now);
        return ACT_NONE;
    }
    if (word_is(line, "orient", &rest) && rest[0] == 0) {
        print_status(*now);
        return ACT_NONE;
    }
    if (word_is(line, "interval", &rest) && rest[0] == 0) {
        if (g_random) printf("interval random\n");
        else printf("interval %d\n", g_interval);
        return ACT_NONE;
    }
    if (word_is(line, "timezone", &rest)) {
        char name[24];
        if (!rest[0]) {
            zone_name(g_zone, name, sizeof name);
            printf("timezone %s\n", name);
            return ACT_NONE;
        }
        char input[24];
        snprintf(input, sizeof input, "%s", rest);
        for (char *p = input; *p; p++) *p = (char)tolower((unsigned char)*p);
        TimeZone zone;
        if (!zone_parse(input, &zone)) {
            printf("use timezone eastern, utc, or utc+05:30 (range -14:00 to +14:00)\n");
            return ACT_NONE;
        }
        zone_name(zone, name, sizeof name);
        if (!has_card || !litclock_store_line("0:/timezone.txt", name)) {
            printf("could not save timezone.txt\n");
            return ACT_NONE;
        }
        g_zone = zone;
        printf("timezone %s\n", name);
        return ACT_SHOW;
    }
    if ((word_is(line, "color", &rest) || word_is(line, "style", &rest)
         || word_is(line, "clock", &rest) || word_is(line, "date", &rest)
         || word_is(line, "format", &rest) || word_is(line, "ampm", &rest)
         || word_is(line, "greetwhen", &rest) || word_is(line, "hello", &rest)
         || word_is(line, "picture", &rest) || word_is(line, "bands", &rest)
         || word_is(line, "rules", &rest)
         || word_is(line, "photos", &rest) || word_is(line, "quotes", &rest)
         || word_is(line, "photoat", &rest)
         || word_is(line, "photoevery", &rest) || word_is(line, "photofor", &rest)
         || word_is(line, "photooverlay", &rest) || word_is(line, "photoposition", &rest)
         || word_is(line, "emoji", &rest))
        && rest[0] == 0) {
        litclock_style_print();
        return ACT_NONE;
    }
    if (word_is(line, "greet", &rest) && rest[0] == 0) {
        char greet[80];
        if (litclock_read_line("0:/greet.txt", greet, sizeof greet) && greet[0])
            printf("greet %s\n", greet);
        else
            printf("greet\n");
        return ACT_NONE;
    }
    if (word_is(line, "welcome", &rest)) {
        char text[LITCLOCK_WELCOME_MAX + 2];
        if (!rest[0]) {
            if (!litclock_read_line("0:/welcome.txt", text, sizeof text))
                snprintf(text, sizeof text, "%s", LITCLOCK_WELCOME_DEFAULT);
            printf("welcome %s\n", text);
            return ACT_NONE;
        }
        if (strlen(rest) > LITCLOCK_WELCOME_MAX) {
            printf("welcome message is limited to %d characters\n", LITCLOCK_WELCOME_MAX);
            return ACT_NONE;
        }
        if (!has_card) {
            printf("cannot save welcome: SD card required\n");
            return ACT_NONE;
        }
        if (strcasecmp(rest, "default") == 0) {
            if (!litclock_remove_file("0:/welcome.txt")) {
                printf("could not restore welcome default\n");
                return ACT_NONE;
            }
            printf("welcome %s\n", LITCLOCK_WELCOME_DEFAULT);
        } else {
            snprintf(text, sizeof text, "%s", strcasecmp(rest, "off") == 0 ? "off" : rest);
            if (!litclock_store_line("0:/welcome.txt", text)) {
                printf("could not save welcome.txt\n");
                return ACT_NONE;
            }
            printf("welcome %s\n", text);
        }
        return ACT_NONE;
    }
    if (word_is(line, "time", &rest)) {
        int y = 2000 + now->years, mo = now->months, d = now->days;
        int h = 0, mi = 0, s = 0, got = 0;
        if (strchr(rest, '-') == NULL)
            got = sscanf(rest, "%d:%d:%d", &h, &mi, &s);
        else
            got = sscanf(rest, "%d-%d-%d %d:%d:%d", &y, &mo, &d, &h, &mi, &s);
        if (strchr(rest, '-') == NULL && got < 2) {
            printf("use time 8:15 or time 2026-10-07 8:15\n");
            return ACT_NONE;
        }
        if (strchr(rest, '-') != NULL && got < 5) {
            printf("use time 2026-10-07 8:15\n");
            return ACT_NONE;
        }
        if (now->years == 0 && strchr(rest, '-') == NULL) {
            printf("send a date first: time 2026-10-07 8:15\n");
            return ACT_NONE;
        }
        if (y < 2000) y += 2000;
        if (y < 2000 || y > 2099 || mo < 1 || mo > 12 || d < 1 || d > 31 || !valid_hms(h, mi, s)) {
            printf("that time is not valid\n");
            return ACT_NONE;
        }
        now->years = (UWORD)(y % 100);
        now->months = (UWORD)mo;
        now->days = (UWORD)d;
        now->hours = (UWORD)h;
        now->minutes = (UWORD)mi;
        now->seconds = (UWORD)s;
        Time_data utc;
        if (!utc_from_local(*now, &utc)) {
            printf("invalid or ambiguous local time; use syncutc instead\n");
            return ACT_NONE;
        }
        if (has_card && !litclock_remove_file("0:/time.txt")) {
            printf("cannot remove time.txt; clock not changed\n");
            return ACT_NONE;
        }
        if (!set_utc_clock(utc, has_card)) return ACT_NONE;
        printf("time %04d-%02d-%02d %02d:%02d:%02d\n", y, mo, d, h, mi, s);
        g_clock_set = 1;
        return ACT_SHOW;
    }
    if (word_is(line, "orient", &rest)) {
        char saved[16];
        for (char *p = (char *)rest; *p; p++)
            *p = (char)tolower((unsigned char)*p);
        if (strstr(rest, "land"))
            snprintf(saved, sizeof saved, "landscape");
        else if (strstr(rest, "up") || strstr(rest, "port"))
            snprintf(saved, sizeof saved, "upright");
        else {
            printf("use orient landscape or orient upright\n");
            return ACT_NONE;
        }
        if (!has_card || !litclock_store_line("0:/orient.txt", saved)) {
            printf("could not save orient.txt\n");
            return ACT_NONE;
        }
        printf("orient %s\n", saved);
        return ACT_SHOW;
    }
    if (word_is(line, "interval", &rest)) {
        char saved[16];
        for (char *p = (char *)rest; *p; p++)
            *p = (char)tolower((unsigned char)*p);
        int n = atoi(rest);
        if (strcmp(rest, "random") == 0)
            snprintf(saved, sizeof saved, "random");
        else if (n == 1 || n == 5 || n == 10 || n == 15 || n == 30 || n == 60)
            snprintf(saved, sizeof saved, "%d", n);
        else {
            printf("interval is 1, 5, 10, 15, 30, 60, or random\n");
            return ACT_NONE;
        }
        if (!has_card || !litclock_store_line("0:/clock.txt", saved)) {
            printf("could not save clock.txt\n");
            return ACT_NONE;
        }
        remember_gap(strcmp(saved, "random") == 0 ? LITCLOCK_RANDOM : n);
        printf("interval %s\n", saved);
        return ACT_WAIT;
    }
    if (word_is(line, "color", &rest)) {
        char which[16], name[16];
        if (sscanf(rest, "%15s %15s", which, name) != 2) {
            printf("color bg white\n");
            printf("which: bg text time phrase title greet\n");
            printf("colors: black white red yellow orange green blue\n");
            return ACT_NONE;
        }
        return save_style(has_card, which, name);
    }
    if (word_is(line, "clock", &rest)) return save_style(has_card, "clock", rest);
    if (word_is(line, "date", &rest)) return save_style(has_card, "date", rest);
    if (word_is(line, "format", &rest)) return save_style(has_card, "format", rest);
    if (word_is(line, "ampm", &rest)) return save_style(has_card, "ampm", rest);
    if (word_is(line, "hello", &rest)) return save_style(has_card, "hello", rest);
    if (word_is(line, "picture", &rest)) return save_style(has_card, "picture", rest);
    if (word_is(line, "bands", &rest)) return save_style(has_card, "bands", rest);
    if (word_is(line, "rules", &rest)) return save_style(has_card, "rules", rest);
    if (word_is(line, "photos", &rest)) return save_style(has_card, "photos", rest);
    if (word_is(line, "quotes", &rest)) return save_style(has_card, "quotes", rest);
    if (word_is(line, "photoat", &rest)) return save_style(has_card, "photoat", rest);
    if (word_is(line, "photoevery", &rest)) return save_style(has_card, "photoevery", rest);
    if (word_is(line, "photofor", &rest)) return save_style(has_card, "photofor", rest);
    if (word_is(line, "photooverlay", &rest)) return save_style(has_card, "photooverlay", rest);
    if (word_is(line, "photoposition", &rest)) return save_style(has_card, "photoposition", rest);
    if (word_is(line, "emoji", &rest)) return save_style(has_card, "emoji", rest);
    if (word_is(line, "greetwhen", &rest)) {
        int act = save_style(has_card, "greetwhen", rest);
        if (act == ACT_SHOW && has_card) litclock_remove_file("0:/greetday.txt");
        return act;
    }
    if (word_is(line, "greet", &rest)) {
        char text[80];
        snprintf(text, sizeof text, "%s", rest);
        fold_ascii(text, (int)sizeof text);
        if (!text[0]) {
            printf("use greet Hello, greet none, or greet off\n");
            return ACT_NONE;
        }
        char key[80];
        snprintf(key, sizeof key, "%s", text);
        for (char *p = key; *p; p++)
            *p = (char)tolower((unsigned char)*p);
        if (strcmp(key, "none") == 0) text[0] = 0;
        else if (strcmp(key, "off") == 0) snprintf(text, sizeof text, "off");
        if (!has_card || !litclock_store_line("0:/greet.txt", text)) {
            printf("could not save greet.txt\n");
            return ACT_NONE;
        }
        printf("greet %s\n", text[0] ? text : "none");
        if (strcmp(text, "off") == 0) return ACT_NONE;
        litclock_remove_file("0:/greetday.txt");
        return ACT_SHOW;
    }
    int utc_input = word_is(line, "syncutc", &rest);
    if (utc_input || word_is(line, "sync", &rest)) {
        int y = 0, mo = 0, d = 0, h = 0, mi = 0, s = 0;
        if (sscanf(rest, "%d-%d-%d %d:%d:%d", &y, &mo, &d, &h, &mi, &s) != 6
            || y < 2000 || y > 2099 || mo < 1 || mo > 12 || d < 1 || d > 31
            || !valid_hms(h, mi, s)) {
            printf("use sync 2026-10-07 08:15:30\n");
            return ACT_NONE;
        }
        Time_data t;
        t.years = (UWORD)(y % 100);
        t.months = (UWORD)mo;
        t.days = (UWORD)d;
        t.hours = (UWORD)h;
        t.minutes = (UWORD)mi;
        t.seconds = (UWORD)s;
        uint32_t late = to_ms_since_boot(get_absolute_time()) - g_arrival_ms;
        t = add_seconds(t, (late + 500) / 1000);
        Time_data utc;
        if (utc_input) utc = t;
        else if (!utc_from_local(t, &utc)) {
            printf("invalid or ambiguous local time; use syncutc instead\n");
            return ACT_NONE;
        }
        if (has_card && !litclock_remove_file("0:/time.txt")) {
            printf("cannot remove time.txt; clock not changed\n");
            return ACT_NONE;
        }
        if (!set_utc_clock(utc, has_card)) return ACT_NONE;
        *now = local_time(utc);
        snapshot_time(*now);
        g_clock_set = 1;
        printf("synced %04d-%02d-%02d %02d:%02d:%02d (waited %lu ms in the queue)\n",
               2000 + t.years, t.months, t.days, t.hours, t.minutes, t.seconds,
               (unsigned long)late);
        return ACT_WAIT;
    }
    if (strcmp(line, "show") == 0) return ACT_SHOW;
    if (strcmp(line, "next") == 0) return ACT_NEXT;
    if (strcmp(line, "rtc") == 0) {
        Time_data rtc = PCF85063_GetTime();
        printf("firmware %s\n", LITCLOCK_VERSION);
        printf("%s %04d-%02d-%02d %02d:%02d:%02d\n",
               g_utc_ready ? "RTC UTC:" : "RTC raw (not initialized):",
               2000 + rtc.years, rtc.months, rtc.days, rtc.hours, rtc.minutes, rtc.seconds);
        if (g_utc_ready) {
            Time_data local = local_time(rtc);
            printf("RTC local: %04d-%02d-%02d %02d:%02d:%02d\n",
                   2000 + local.years, local.months, local.days, local.hours, local.minutes, local.seconds);
        }
        printf("Software: %04d-%02d-%02d %02d:%02d:%02d\n",
               2000 + now->years, now->months, now->days, now->hours, now->minutes, now->seconds);
        return ACT_NONE;
    }
    if (strcmp(line, "debug") == 0 || strcmp(line, "diag") == 0) {
        printf("=== DIAGNOSTICS (firmware %s) ===\r\n", LITCLOCK_VERSION);
        printf("Uptime: %lld ms\n", time_us_64() / 1000);
        printf("Software time: %04d-%02d-%02d %02d:%02d:%02d\n",
               2000 + now->years, now->months, now->days, now->hours, now->minutes, now->seconds);
        Time_data rtc = PCF85063_GetTime();
        printf("%s %04d-%02d-%02d %02d:%02d:%02d\n",
               g_utc_ready ? "RTC UTC:" : "RTC raw (not initialized):",
               2000 + rtc.years, rtc.months, rtc.days, rtc.hours, rtc.minutes, rtc.seconds);
        printf("Battery: %.3f V\n", measureVBAT());
        printf("Interval: %d min%s\n", g_interval, g_random ? " (random)" : "");
        printf("NEXT button: %s\n", DEV_Digital_Read(BAT_STATE) ? "released" : "pressed");
        printf("SD card: %s\n", has_card ? "present" : "not found");
        return ACT_NONE;
    }
    if (word_is(line, "panel", &rest)) {
        if (strncmp(rest, "watch", 5) == 0) {
            g_panel_watch = !g_panel_watch;
            printf("panel watch %s (pin report every 30 s while waiting)\n", g_panel_watch ? "on" : "off");
        } else {
            EPD_7IN3F_Debug(rest);
        }
        return ACT_NONE;
    }
    if (word_is(line, "test", &rest)) {
        litclock_test(rest);
        return ACT_NONE;
    }
    if (word_is(line, "image", &rest)) {
        if (!rest[0] || strcmp(rest, "list") == 0 || strcmp(rest, "ls") == 0) {
            litclock_list_images();
        } else {
            litclock_show_image(rest);
        }
        return ACT_NONE;
    }
    if (strcmp(line, "list") == 0 || strcmp(line, "ls") == 0) {
        litclock_list_images();
        return ACT_NONE;
    }

    printf("unknown command, type help\n");
    return ACT_NONE;
}

/* Core 0: run the commands core 1 queued. */
static int console_poll(Time_data *now, int has_card)
{
    while (g_cmd_tail != g_cmd_head) {
        char line[CMD_LEN];
        __dmb();
        snprintf(line, sizeof line, "%s", g_cmd[g_cmd_tail % CMD_SLOTS]);
        __dmb();
        g_arrival_ms = g_cmd_ms[g_cmd_tail % CMD_SLOTS];
        g_cmd_tail = g_cmd_tail + 1;

        set_busy("running a command");
        Time_data local = local_time(*now);
        int act = handle_command(line, &local, has_card);
        if (g_clock_set) *now = g_command_utc;
        set_idle();
        if (act != ACT_NONE) return act;
        prompt();
    }
    return ACT_NONE;
}

static void print_live(void)
{
    uint32_t now_ms = to_ms_since_boot(get_absolute_time());
    uint32_t d = g_snap_date, t = g_snap_time;
    printf("=== LIVE %s (screen busy: %s) ===\n", LITCLOCK_VERSION, g_phase);
    if (d == 0)
        printf("time on glass:  not drawn yet\n");
    else
        printf("time on glass:  %04u-%02u-%02u %02u:%02u:%02u\n",
               (unsigned)(d / 10000), (unsigned)(d / 100 % 100), (unsigned)(d % 100),
               (unsigned)(t / 10000), (unsigned)(t / 100 % 100), (unsigned)(t % 100));
    printf("uptime:         %lu s\n", (unsigned long)(now_ms / 1000));
    printf("last page:      %lu s ago\n", (unsigned long)((now_ms - g_shown_ms) / 1000));
    if (g_random)
        printf("interval:       random, next gap %lu s\n", (unsigned long)(g_wait_ms / 1000));
    else
        printf("interval:       %d min, next gap %lu s\n", g_interval, (unsigned long)(g_wait_ms / 1000));
    printf("queued:         %u\n", (unsigned)(g_cmd_head - g_cmd_tail));
}

/* Core 1: read the keyboard for ever. */
static int live_command(const char *text)
{
    char cmd[CMD_LEN];
    snprintf(cmd, sizeof cmd, "%s", text);
    char *p = cmd;
    while (*p == ' ') p++;
    int n = (int)strlen(p);
    while (n > 0 && p[n - 1] == ' ') p[--n] = 0;
    for (char *q = p; *q; q++) *q = (char)tolower((unsigned char)*q);

    if (strcmp(p, "about") == 0 || strcmp(p, "version") == 0) {
        print_about();
        return 1;
    }
    if (strcmp(p, "?") == 0) {
        print_help("");
        return 1;
    }
    if (strncmp(p, "help", 4) == 0 && (p[4] == 0 || p[4] == ' ')) {
        const char *topic = p + 4;
        while (*topic == ' ') topic++;
        print_help(topic);
        return 1;
    }
    if (strcmp(p, "status") == 0 || strcmp(p, "time") == 0 || strcmp(p, "rtc") == 0
        || strcmp(p, "debug") == 0 || strcmp(p, "diag") == 0) {
        print_live();
        return 1;
    }
    return 0;
}

static void console_core(void)
{
    char line[CMD_LEN];
    int len = 0;
    while (1) {
        int c = getchar_timeout_us(0);
        if (c == PICO_ERROR_TIMEOUT) {
            sleep_ms(5);
            continue;
        }
        if (c == '\r' || c == '\n') {
            if (len == 0) continue;
            printf("\n");
            line[len] = 0;
            len = 0;
            if (g_busy && live_command(line)) {
                prompt();
                continue;
            }
            if (g_cmd_head - g_cmd_tail >= CMD_SLOTS) {
                printf("too many waiting commands, try again\n");
                prompt();
                continue;
            }
            snprintf(g_cmd[g_cmd_head % CMD_SLOTS], CMD_LEN, "%s", line);
            g_cmd_ms[g_cmd_head % CMD_SLOTS] = to_ms_since_boot(get_absolute_time());
            __dmb();
            g_cmd_head = g_cmd_head + 1;
            if (g_busy)
                printf("screen busy (%s), queued: %s\n", g_phase, line);
            continue;
        }
        if (c == 8 || c == 127) {
            if (len > 0) {
                len--;
                printf("\b \b");
                fflush(stdout);
            }
            continue;
        }
        if (c < 32 || c > 126) continue;
        if (len < (int)sizeof line - 1) {
            line[len++] = (char)c;
            putchar(c);
            fflush(stdout);
        }
    }
}

float measureVBAT(void)
{
    float Voltage = 0.0;
    const float conversion_factor = 3.3f / (1 << 12);
    uint16_t result = adc_read();
    Voltage = result * conversion_factor * 3;
    printf("Raw value: 0x%03x, voltage: %f V\n", result, Voltage);
    return Voltage;
}

void chargeState_callback(uint gpio, uint32_t events)
{
    (void)gpio;
    (void)events;
    if (DEV_Digital_Read(VBUS)) {
        if (!DEV_Digital_Read(CHARGE_STATE))
            ledCharging();
        else
            ledCharged();
    }
}

static int minute_of(Time_data t)
{
    return (int)t.hours * 60 + (int)t.minutes;
}

static int wait_minutes(Time_data now)
{
    int wait_min;
    if (g_random) {
        uint32_t r = (uint32_t)time_us_64();
        r ^= r >> 16;
        wait_min = 1 + (int)(r % 15);
    } else {
        wait_min = g_interval - (minute_of(now) % g_interval);
        if (wait_min <= 0) wait_min = g_interval;
    }
    /* Picture windows. Wake when one opens or closes, even between interval
       marks. While a picture is showing, skip the interval marks so it stays
       up for the whole window. */
    int edge = litclock_photo_edge(now);
    if (edge > 0) {
        if (litclock_photo_active(now))
            wait_min = edge;
        else if (edge < wait_min)
            wait_min = edge;
    }
    return wait_min;
}

static Time_data add_minutes(Time_data t, int mins)
{
    int total = (int)t.hours * 60 + (int)t.minutes + mins;
    int extra_days = total / (24 * 60);
    total %= 24 * 60;
    t.hours = (UWORD)(total / 60);
    t.minutes = (UWORD)(total % 60);
    t.seconds = 0;
    while (extra_days-- > 0) {
        int dim = 31;
        if (t.months == 4 || t.months == 6 || t.months == 9 || t.months == 11)
            dim = 30;
        else if (t.months == 2)
            dim = ((t.years % 4) == 0) ? 29 : 28;
        t.days++;
        if (t.days > dim) {
            t.days = 1;
            t.months++;
            if (t.months > 12) {
                t.months = 1;
                t.years = (UWORD)((t.years + 1) % 100);
            }
        }
    }
    return t;
}

/* have_now: use the passed time and write it into the RTC. The chip on this
   frame was not advancing, so the page turn cannot wait for it. */
static Time_data show_once(int has_card, int button_held, Time_data now, int have_now)
{
    set_busy("drawing and refreshing the page, about 30 s");
    int set_from_file = 0;
    Time_data file_time;
    if (has_card)
        set_from_file = litclock_apply_time_file(&file_time);

    if (set_from_file) {
        if (!utc_from_local(file_time, &now) || !set_utc_clock(now, has_card)) {
            printf("time.txt cannot be converted; sync the clock over USB\n");
            now = (Time_data){0};
        } else if (!litclock_remove_file("0:/time.txt")) {
            printf("cannot remove time.txt; it may be applied again\n");
        }
    } else if (!have_now) {
        now = g_utc_ready ? PCF85063_GetTime() : (Time_data){0};
    }
    else if (now.years != 0) {
        PCF85063_SetTime_YMD(now.years, now.months, now.days);
        PCF85063_SetTime_HMS(now.hours, now.minutes, now.seconds);
    }

    remember_gap(has_card ? litclock_read_interval() : LITCLOCK_DEFAULT_MINUTES);
    Time_data local = local_time(now);
    int slot = 0;
    if (has_card && local.years != 0)
        slot = litclock_choose_slot(local, button_held);

    litclock_show(local, slot, measureVBAT());
    litclock_arm(local, g_interval);
    snapshot_time(local);
    g_shown_ms = to_ms_since_boot(get_absolute_time());
    set_idle();
    return now;
}

/* `now` is the time at shown_at. Bring it up to the present, unless the
   clock was just set by hand. */
static void catch_up(Time_data *now, absolute_time_t shown_at)
{
    if (g_clock_set) {
        g_clock_set = 0;
        return;
    }
    if (now->years == 0) return;
    uint32_t secs = (uint32_t)(absolute_time_diff_us(shown_at, get_absolute_time()) / 1000000);
    *now = add_seconds(*now, secs);
}

int main(void)
{
    printf("Literature clock\r\n");
    if (DEV_Module_Init() != 0)
        return -1;

    multicore_launch_core1(console_core);
    watchdog_enable(8 * 1000, 1);
    DEV_Delay_ms(1000);
    PCF85063_init();
    gpio_set_irq_enabled_with_callback(CHARGE_STATE, GPIO_IRQ_EDGE_RISE | GPIO_IRQ_EDGE_FALL, true, chargeState_callback);

    if (measureVBAT() < 3.1) {
        printf("low power\r\n");
        PCF85063_alarm_Time_Disable();
        ledLowPower();
        powerOff();
        return 0;
    }

    ledPowerOn();

    int has_card = (sdTest() == 0);
    char setting[32];
    if (has_card && litclock_read_line("0:/timezone.txt", setting, sizeof setting) &&
        !zone_parse(setting, &g_zone))
        printf("invalid timezone.txt; using eastern\n");
    g_utc_ready = has_card && litclock_read_line("0:/utc.txt", setting, sizeof setting)
                  && strcmp(setting, "utc") == 0;
    if (!g_utc_ready) printf("UTC clock not initialized; run scripts/sync_time.py\n");
    set_busy("showing startup welcome");
    if (litclock_show_welcome()) {
        printf("startup welcome: waiting 10 seconds\n");
        for (int i = 0; i < 100; i++) DEV_Delay_ms(100);
    }
    int button_held = !DEV_Digital_Read(BAT_STATE);
    absolute_time_t boot_t0 = get_absolute_time();
    Time_data now = show_once(has_card, button_held, (Time_data){0}, 0);
    absolute_time_t shown_at = boot_t0;
    int prev_button = DEV_Digital_Read(BAT_STATE);
    chargeState_callback(0, 0);
    printf("%s %s by %s <%s>\n", LITCLOCK_NAME, LITCLOCK_VERSION, LITCLOCK_AUTHOR, LITCLOCK_EMAIL);
    printf("serial ready, type help\n");

    /* Stay awake and turn the page on the Pico's own clock. Sleeping until
       the RTC alarm left the glass on one minute whenever that chip did
       not tick. */
    while (1) {
        Time_data local = local_time(now);
        int wait_min = wait_minutes(local);
        /* `now` was true at shown_at, the moment the last draw began. Count
           from there so the 30 s refresh does not push the clock behind. */
        int64_t wait_ms = (int64_t)wait_min * 60 * 1000 - (int64_t)now.seconds * 1000;
        if (wait_ms < 1000) wait_ms = 1000;
        g_wait_ms = (uint32_t)wait_ms;
        printf("next page in %d min%s at %02d:%02d\n", wait_min, g_random ? " (random)" : "",
               (local.hours * 60 + local.minutes + wait_min) / 60 % 24,
               (local.hours * 60 + local.minutes + wait_min) % 60);

        printf("> ");
        fflush(stdout);
        int restart = 0;
        absolute_time_t last_watch = get_absolute_time();
        while (absolute_time_diff_us(shown_at, get_absolute_time()) / 1000 < wait_ms) {
            if (g_panel_watch && absolute_time_diff_us(last_watch, get_absolute_time()) > 30 * 1000000) {
                last_watch = get_absolute_time();
                EPD_7IN3F_PinReport();
            }
            int act = console_poll(&now, has_card);
            if (act == ACT_SHOW || act == ACT_NEXT) {
                catch_up(&now, shown_at);
                shown_at = get_absolute_time();
                now = show_once(has_card, act == ACT_NEXT, now, 1);
                restart = 1;
                break;
            }
            if (act == ACT_WAIT) {
                catch_up(&now, shown_at);
                shown_at = get_absolute_time();
                restart = 1;
                break;
            }
            int button = DEV_Digital_Read(BAT_STATE);
            if (!button && prev_button) {
                printf("next\r\n");
                catch_up(&now, shown_at);
                shown_at = get_absolute_time();
                now = show_once(has_card, 1, now, 1);
                restart = 1;
                prev_button = button;
                break;
            }
            prev_button = button;
            DEV_Delay_ms(50);
        }
        if (restart) continue;

        Time_data rtc = PCF85063_GetTime();
        int delta = minute_of(rtc) - minute_of(now);
        printf("tick check: soft=%02d:%02d rtc=%02d:%02d delta=%d wait=%d\r\n",
               now.hours, now.minutes, rtc.hours, rtc.minutes, delta, wait_min);
        if (rtc.years == now.years && rtc.months == now.months && rtc.days == now.days
            && delta > 0 && delta <= wait_min + 1) {
            printf("using RTC time\r\n");
            now = rtc;
        } else {
            printf("advancing software clock by %d minutes\r\n", wait_min);
            now = add_minutes(now, wait_min);
        }
        now.seconds = 0;
        printf("tick %02d:%02d\r\n", now.hours, now.minutes);
        shown_at = get_absolute_time();
        now = show_once(has_card, 0, now, 1);
    }
}
