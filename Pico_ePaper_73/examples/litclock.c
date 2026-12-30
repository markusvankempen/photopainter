/*
 * Literature Clock for the Waveshare PhotoPainter (RP2040, 7.3" 7-color e-paper)
 * Author: Markus van Kempen <Markus.van.Kempen@gmail.com>
 * Version: see LITCLOCK_VERSION in examples/litclock.h, history in README.md
 */
#include "litclock.h"

#include "DEV_Config.h"
#include "EPD_7in3f.h"
#include "GUI_Paint.h"
#include "GUI_BMPfile.h"
#include "font_serif.h"
#include "hw_config.h"
#include "ff.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* upright: 480x800, the way the frame stands.
   landscape: 800x480, for when the frame is on its side.
   orient.txt on the card selects which. */
#define MARGIN 28

#define QUOTE_MAX 700
#define MAX_LINES 28
#define MAX_COLS 100

static int g_page_w = 800;
static int g_page_h = 480;
static int g_landscape = 1;
static char g_greet[80];

/* The glass has seven colors. These are the ones the pages actually use. */
#define GREET_OFF    0
#define GREET_DAY    1
#define GREET_HOUR   2
#define GREET_ALWAYS 3
#define DATE_SHORT   0
#define DATE_LONG    1
#define DATE_NUM     2
#define DATE_PHOTO   3
#define PHOTO_TIME   1
#define PHOTO_DATE   2
#define PHOTO_TOP_LEFT     0
#define PHOTO_TOP_RIGHT    1
#define PHOTO_BOTTOM_LEFT  2
#define PHOTO_BOTTOM_RIGHT 3
#define EMOJI_HEART  0x001
#define EMOJI_SUN    0x002
#define EMOJI_FLAG   0x004
#define EMOJI_JOY    0x008
#define EMOJI_EYES   0x010
#define EMOJI_ROFL   0x020
#define EMOJI_FIRE   0x040
#define EMOJI_THUMB  0x080
#define EMOJI_SMILE  0x100
#define EMOJI_ALL    0x0FF
#define DEFAULT_GREET "to my love Stephanie :heart:"

typedef struct {
    UWORD bg, text, time, phrase, title, greet;
    int show_clock;
    int show_date;
    int date_fmt;
    int hour24;
    int ampm;
    int hello;
    int picture;
    int bands;
    int rules;
    int greetwhen;
    int emoji;
    int quotes;         /* show the quotes (no = pictures only, needs photos yes) */
    int photos;         /* show random pictures from pic/ on a schedule */
    int photoat;        /* a picture window starts at this minute past the hour */
    int photoevery;     /* ... and again every N minutes: 5 10 15 20 30 60 */
    int photofor;       /* each window lasts this many minutes, then quotes */
    int photo_overlay;
    int photo_position;
} Style;

static Style g_style;
static void load_orient(void);
static void load_style(void);

static void style_defaults(void)
{
    g_style.bg = EPD_7IN3F_WHITE;
    g_style.text = EPD_7IN3F_BLACK;
    g_style.time = EPD_7IN3F_RED;
    g_style.phrase = EPD_7IN3F_RED;
    g_style.title = EPD_7IN3F_BLACK;
    g_style.greet = EPD_7IN3F_RED;
    g_style.show_clock = 1;
    g_style.show_date = 1;
    g_style.date_fmt = DATE_LONG;
    g_style.hour24 = 0;
    g_style.ampm = 0;
    g_style.hello = 1;
    g_style.picture = 1;
    g_style.bands = 1;
    g_style.rules = 0;
    g_style.greetwhen = GREET_DAY;
    g_style.emoji = EMOJI_ALL;
    g_style.quotes = 1;
    g_style.photos = 1;
    g_style.photoat = 2;
    g_style.photoevery = 60;
    g_style.photofor = 5;
    g_style.photo_overlay = PHOTO_TIME | PHOTO_DATE;
    g_style.photo_position = PHOTO_TOP_RIGHT;
}

static char g_phrase[80];
static char g_text[QUOTE_MAX];
static char g_title[96];
static char g_author[80];

typedef struct {
    char text[MAX_COLS];
    uint8_t red[MAX_COLS];
    uint8_t n;
} Line;

static Line g_lines[MAX_LINES];

static sd_card_t *card(void)
{
    return sd_get_by_num(0);
}

static int mount_card(void)
{
    sd_card_t *sd = card();
    if (!sd) return 0;
    FRESULT fr = f_mount(&sd->fatfs, sd->pcName, 1);
    if (fr != FR_OK) {
        printf("mount failed %d\r\n", fr);
        return 0;
    }
    sd->mounted = true;
    return 1;
}

static void unmount_card(void)
{
    sd_card_t *sd = card();
    if (!sd) return;
    f_unmount(sd->pcName);
    sd->mounted = false;
}

static void copy_field(char *dst, int dst_n, const char *src)
{
    int i = 0;
    if (!src) {
        dst[0] = 0;
        return;
    }
    while (src[i] && src[i] != '\r' && src[i] != '\n' && i < dst_n - 1) {
        unsigned char c = (unsigned char)src[i];
        dst[i++] = (c >= ' ' && c <= '~') ? (char)c : ' ';
    }
    while (i > 0 && dst[i - 1] == ' ') i--;
    dst[i] = 0;
}

static int split_fields(char *line, char **field, int max_fields)
{
    int n = 0;
    field[n++] = line;
    for (char *p = line; *p && n < max_fields; p++) {
        if (*p == '|') {
            *p = 0;
            field[n++] = p + 1;
        }
    }
    return n;
}

static int find_phrase(const char *hay, const char *needle)
{
    if (!needle || !needle[0]) return -1;
    int nlen = (int)strlen(needle);
    for (int i = 0; hay[i]; i++) {
        int j = 0;
        while (needle[j] && hay[i + j] &&
               tolower((unsigned char)hay[i + j]) == tolower((unsigned char)needle[j]))
            j++;
        if (j == nlen) return i;
    }
    return -1;
}

static int quote_day(Time_data now)
{
    static const int month_days[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int days = (int)now.years * 365 + ((int)now.years + 3) / 4;
    for (int month = 1; month < now.months && month <= 12; month++)
        days += month_days[month] + (month == 2 && now.years % 4 == 0);
    return days + now.days - 1;
}

/* Returns the passage count, 0 when the hour file is missing, or -1
   when the file exists but this minute has no line. */
static int load_quote(Time_data now, int *slot)
{
    g_phrase[0] = g_text[0] = g_title[0] = g_author[0] = 0;
    if (!mount_card()) return 0;

    char path[32];
    snprintf(path, sizeof path, "0:/quotes/%02d.txt", now.hours);
    FIL fil;
    FRESULT fr = f_open(&fil, path, FA_READ);
    if (fr != FR_OK) {
        printf("no %s (%d)\r\n", path, fr);
        unmount_card();
        return 0;
    }

    int count = 0;
    char line[1024];
    while (f_gets(line, sizeof line, &fil)) {
        watchdog_update();
        if (line[0] == '\r' || line[0] == '\n') continue;
        int minute = atoi(line);
        if (minute == now.minutes) count++;
    }

    if (count == 0) {
        f_close(&fil);
        unmount_card();
        return -1;
    }

    int want = (quote_day(now) + *slot) % count;
    int wrapped = *slot >= count;
    *slot = want;
    int seen = 0;
    int found = 0;
    f_lseek(&fil, 0);
    while (f_gets(line, sizeof line, &fil)) {
        watchdog_update();
        if (atoi(line) != now.minutes) continue;
        if (seen++ != want) continue;
        char *field[5];
        if (split_fields(line, field, 5) < 5) break;
        copy_field(g_phrase, sizeof g_phrase, field[1]);
        copy_field(g_text, sizeof g_text, field[2]);
        copy_field(g_title, sizeof g_title, field[3]);
        copy_field(g_author, sizeof g_author, field[4]);
        found = 1;
        break;
    }
    f_close(&fil);
    unmount_card();
    printf("quote %d/%d %s%s\r\n", want + 1, count, g_title,
           (count > 1 && wrapped) ? "  (wrapped around, next goes back to the first)" : "");
    return found ? count : -1;
}

static int serif_gw(const SerifFont *font, char c)
{
    if (c < ' ' || c > '~') c = ' ';
    return font->widths[(unsigned char)c - ' '];
}

static int span_px(const SerifFont *font, const char *s, int n)
{
    int w = 0;
    for (int i = 0; i < n; i++)
        w += serif_gw(font, s[i]) + 1;
    if (n > 0) w -= 1;
    return w;
}

static void serif_char(int x, int y, char c, const SerifFont *font, UWORD color)
{
    if (c < ' ' || c > '~') return;
    int index = c - ' ';
    int w = font->widths[index];
    uint32_t start = font->offsets[index];
    uint32_t stop = font->offsets[index + 1];
    if (w <= 0 || stop <= start) return;
    int row_bytes = (w + 7) / 8;
    const uint8_t *ptr = font->bits + start;
    for (int row = 0; row < font->height; row++) {
        for (int col = 0; col < w; col++) {
            int px = x + col;
            int py = y + row;
            if (px < 0 || py < 0 || px >= g_page_w || py >= g_page_h) continue;
            if (ptr[col / 8] & (0x80 >> (col % 8)))
                Paint_SetPixel((UWORD)px, (UWORD)py, color);
        }
        ptr += row_bytes;
    }
}

static void draw_serif(int x, int y, const char *s, int n, const SerifFont *font, UWORD color)
{
    for (int i = 0; i < n; i++) {
        serif_char(x, y, s[i], font, color);
        x += serif_gw(font, s[i]) + 1;
    }
}

static void draw_serif_centered(int y, const char *s, const SerifFont *font, UWORD color)
{
    if (!s || !s[0] || y + font->height > g_page_h) return;
    int n = (int)strlen(s);
    int max_w = g_page_w - 2 * MARGIN;
    if (span_px(font, s, n) <= max_w) {
        int x = (g_page_w - span_px(font, s, n)) / 2;
        if (x < MARGIN / 2) x = MARGIN / 2;
        draw_serif(x, y, s, n, font, color);
        return;
    }
    
    /* Text is too long - try to wrap at a space */
    int split = n / 2;
    while (split > 0 && s[split] != ' ') split--;
    if (split == 0) split = n / 2;
    
    /* Draw first line */
    int n1 = split;
    while (n1 > 1 && span_px(font, s, n1) > max_w) n1--;
    if (n1 > 0) {
        int x1 = (g_page_w - span_px(font, s, n1)) / 2;
        if (x1 < MARGIN / 2) x1 = MARGIN / 2;
        draw_serif(x1, y, s, n1, font, color);
    }
    
    /* Draw second line if there's room */
    if (y + font->height * 2 < g_page_h) {
        const char *s2 = s + n1;
        while (*s2 == ' ') s2++;
        int n2 = (int)strlen(s2);
        while (n2 > 1 && span_px(font, s2, n2) > max_w) n2--;
        if (n2 > 0) {
            int x2 = (g_page_w - span_px(font, s2, n2)) / 2;
            if (x2 < MARGIN / 2) x2 = MARGIN / 2;
            draw_serif(x2, y + font->height + 2, s2, n2, font, color);
        }
    }
}

/* One line only. Too long gets "..." so it can never run into the next line. */
static void draw_serif_oneline(int y, const char *s, const SerifFont *font, UWORD color)
{
    if (!s || !s[0] || y < 0 || y + font->height > g_page_h) return;
    char buf[160];
    snprintf(buf, sizeof buf, "%s", s);
    int max_w = g_page_w - 2 * MARGIN;
    int n = (int)strlen(buf);
    if (span_px(font, buf, n) > max_w) {
        while (n > 4 && span_px(font, buf, n) + span_px(font, "...", 3) > max_w) n--;
        buf[n] = 0;
        strcat(buf, "...");
        n = (int)strlen(buf);
    }
    int x = (g_page_w - span_px(font, buf, n)) / 2;
    if (x < MARGIN / 2) x = MARGIN / 2;
    draw_serif(x, y, buf, n, font, color);
}

static int wrap_serif(const char *text, int red_lo, int red_hi, const SerifFont *font, int max_w)
{
    int len = (int)strlen(text);
    int i = 0;
    int nlines = 0;

    while (i < len && nlines < MAX_LINES) {
        while (i < len && text[i] == ' ') i++;
        if (i >= len) break;

        Line *ln = &g_lines[nlines];
        ln->n = 0;
        while (i < len && ln->n < MAX_COLS - 1) {
            if (text[i] == ' ') {
                int j = i + 1;
                while (j < len && text[j] == ' ') j++;
                int end = j;
                while (end < len && text[end] != ' ') end++;
                int gap = ln->n > 0 ? serif_gw(font, ' ') + 1 : 0;
                int need = gap + span_px(font, text + j, end - j);
                if (span_px(font, ln->text, ln->n) + need > max_w) break;
                if (ln->n > 0) {
                    ln->text[ln->n] = ' ';
                    ln->red[ln->n] = 0;
                    ln->n++;
                }
                i = j;
                continue;
            }
            int add = serif_gw(font, text[i]) + (ln->n ? 1 : 0);
            if (ln->n > 0 && span_px(font, ln->text, ln->n) + add > max_w) break;
            unsigned char ch = (unsigned char)text[i];
            ln->text[ln->n] = (ch >= ' ' && ch <= '~') ? (char)ch : ' ';
            ln->red[ln->n] = (i >= red_lo && i < red_hi) ? 1 : 0;
            ln->n++;
            i++;
        }
        ln->text[ln->n] = 0;
        if (ln->n == 0) break;
        nlines++;
    }
    return nlines;
}

static void fill_rect(int x0, int y0, int x1, int y1, UWORD color)
{
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > g_page_w - 1) x1 = g_page_w - 1;
    if (y1 > g_page_h) y1 = g_page_h;
    if (x1 <= x0 || y1 <= y0) return;
    Paint_DrawRectangle((UWORD)x0, (UWORD)y0, (UWORD)x1, (UWORD)y1,
                        color, DOT_PIXEL_1X1, DRAW_FILL_FULL);
}

static void color_bands(int x, int y, int w, int h, int across)
{
    UWORD bands[] = {
        EPD_7IN3F_RED, EPD_7IN3F_ORANGE, EPD_7IN3F_YELLOW,
        EPD_7IN3F_GREEN, EPD_7IN3F_BLUE
    };
    int n = 5;
    if (across) {
        int stripe = h / n;
        for (int i = 0; i < n; i++)
            fill_rect(x, y + i * stripe, x + w, y + (i + 1) * stripe, bands[i]);
    } else {
        int stripe = w / n;
        for (int i = 0; i < n; i++)
            fill_rect(x + i * stripe, y, x + (i + 1) * stripe, y + h, bands[i]);
    }
}

static const char *hello_for(int hour)
{
    if (hour < 12) return "Good morning";
    if (hour < 17) return "Good afternoon";
    if (hour < 21) return "Good evening";
    return "Good night";
}

static void clock_text(char *buf, int n, Time_data now)
{
    if (g_style.hour24) {
        snprintf(buf, n, "%02d:%02d", now.hours, now.minutes);
        return;
    }
    int h12 = now.hours % 12;
    if (h12 == 0) h12 = 12;
    if (g_style.ampm)
        snprintf(buf, n, "%d:%02d %s", h12, now.minutes, now.hours < 12 ? "AM" : "PM");
    else
        snprintf(buf, n, "%d:%02d", h12, now.minutes);
}

static void date_text_format(char *buf, int n, Time_data now, int format)
{
    static const char *mon3[] = {
        "", "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    static const char *wday[] = {
        "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"
    };
    int y = 2000 + now.years;
    int m = now.months;
    int d = now.days;
    if (m < 1) m = 1;
    if (m > 12) m = 12;
    if (format == DATE_NUM) {
        snprintf(buf, n, "%04d-%02d-%02d", y, m, d);
        return;
    }
    if (format == DATE_SHORT) {
        snprintf(buf, n, "%s %d", mon3[m], d);
        return;
    }
    static const int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    int yy = y - (m < 3);
    int w = (yy + yy / 4 - yy / 100 + yy / 400 + t[m - 1] + d) % 7;
    if (w < 0) w += 7;
    if (format == DATE_PHOTO)
        snprintf(buf, n, "%s %d %s", wday[w], d, mon3[m]);
    else
        snprintf(buf, n, "%s, %s %d", wday[w], mon3[m], d);
}

static void date_text(char *buf, int n, Time_data now)
{
    date_text_format(buf, n, now, g_style.date_fmt);
}

static void draw_quote_block(int top, int bottom)
{
    int red_lo = -1;
    int red_hi = -1;
    int at = find_phrase(g_text, g_phrase);
    if (at >= 0) {
        red_lo = at;
        red_hi = at + (int)strlen(g_phrase);
    }

    int max_w = g_page_w - 2 * MARGIN;
    const SerifFont *fonts[] = {&Serif54, &Serif42, &Serif32, &Serif22};
    const SerifFont *font = &Serif22;
    int nlines = 0;
    int gap = 6;
    int area = bottom - top;
    for (int f = 0; f < 4; f++) {
        font = fonts[f];
        nlines = wrap_serif(g_text, red_lo, red_hi, font, max_w);
        if (nlines > 0 && nlines * (font->height + gap) <= area) break;
    }

    int block = nlines * (font->height + gap);
    int y = top;
    if (block < area) y = top + (area - block) / 2;
    for (int i = 0; i < nlines && y + font->height < bottom; i++) {
        Line *ln = &g_lines[i];
        int x = (g_page_w - span_px(font, ln->text, ln->n)) / 2;
        if (x < 8) x = 8;
        int cx = x;
        for (int c = 0; c < ln->n; c++) {
            UWORD color = ln->red[c] ? g_style.phrase : g_style.text;
            serif_char(cx, y, ln->text[c], font, color);
            cx += serif_gw(font, ln->text[c]) + 1;
        }
        y += font->height + gap;
    }
}

static int draw_clock_and_date(int y, Time_data now, const SerifFont *clock_font)
{
    if (g_style.show_clock) {
        char clock[20];
        clock_text(clock, sizeof clock, now);
        draw_serif_centered(y, clock, clock_font, g_style.time);
        y += clock_font->height + 8;
    }
    if (g_style.show_date && now.years != 0) {
        char date[48];
        date_text(date, sizeof date, now);
        draw_serif_centered(y, date, &Serif22, g_style.time);
        y += Serif22.height + 8;
    }
    return y;
}

static void emoji_text(char *buf, int n);

static void pix(int x, int y, UWORD color)
{
    if (x < 0 || y < 0 || x >= g_page_w || y >= g_page_h) return;
    Paint_SetPixel((UWORD)x, (UWORD)y, color);
}

static void draw_heart(int x, int y, int w)
{
    int r = w / 4;
    if (r < 4) r = 4;
    Paint_DrawCircle((UWORD)(x + r), (UWORD)(y + r), (UWORD)r, EPD_7IN3F_RED, DOT_PIXEL_1X1, DRAW_FILL_FULL);
    Paint_DrawCircle((UWORD)(x + w - r), (UWORD)(y + r), (UWORD)r, EPD_7IN3F_RED, DOT_PIXEL_1X1, DRAW_FILL_FULL);
    int top = y + r;
    int bot = y + w - 1;
    int span = bot - top;
    if (span < 1) span = 1;
    for (int i = 0; i < span; i++) {
        int inset = i * (w / 2 - 1) / span;
        fill_rect(x + inset, top + i, x + w - inset, top + i + 1, EPD_7IN3F_RED);
    }
    Paint_DrawCircle((UWORD)(x + r - 1), (UWORD)(y + r - 2), (UWORD)(r / 3), EPD_7IN3F_WHITE, DOT_PIXEL_1X1, DRAW_FILL_FULL);
}

static void face_disc(int cx, int cy, int r)
{
    if (r < 6) r = 6;
    Paint_DrawCircle((UWORD)cx, (UWORD)cy, (UWORD)r, EPD_7IN3F_BLACK, DOT_PIXEL_1X1, DRAW_FILL_FULL);
    Paint_DrawCircle((UWORD)cx, (UWORD)cy, (UWORD)(r - 2), EPD_7IN3F_YELLOW, DOT_PIXEL_1X1, DRAW_FILL_FULL);
}

static void squint(int cx, int cy, int w)
{
    fill_rect(cx - w, cy, cx + w, cy + 3, EPD_7IN3F_BLACK);
    pix(cx - w - 1, cy + 1, EPD_7IN3F_BLACK);
    pix(cx + w + 1, cy + 1, EPD_7IN3F_BLACK);
}

static void smile(int cx, int cy, int r)
{
    if (r < 3) r = 3;
    for (int dx = -r; dx <= r; dx++) {
        int yy = cy - (dx * dx) / (r * 2);
        pix(cx + dx, yy, EPD_7IN3F_BLACK);
        pix(cx + dx, yy + 1, EPD_7IN3F_BLACK);
    }
}

static void tear(int cx, int cy, int r)
{
    if (r < 2) r = 2;
    Paint_DrawCircle((UWORD)cx, (UWORD)cy, (UWORD)r, EPD_7IN3F_BLUE, DOT_PIXEL_1X1, DRAW_FILL_FULL);
    Paint_DrawCircle((UWORD)cx, (UWORD)(cy + r), (UWORD)(r / 2 + 1), EPD_7IN3F_BLUE, DOT_PIXEL_1X1, DRAW_FILL_FULL);
}

static void draw_joy(int x, int y, int s)
{
    int r = s / 2 - 1;
    int cx = x + s / 2;
    int cy = y + s / 2;
    face_disc(cx, cy, r);
    int ex = r / 3;
    squint(cx - ex, cy - r / 6, r / 5);
    squint(cx + ex, cy - r / 6, r / 5);
    smile(cx, cy + r / 8, r / 2);
    tear(cx - r + 1, cy + r / 2, r / 6);
    tear(cx + r - 1, cy + r / 2, r / 6);
}

static void draw_smile(int x, int y, int s)
{
    int r = s / 2 - 1;
    int cx = x + s / 2;
    int cy = y + s / 2;
    face_disc(cx, cy, r);
    int eye = r / 8;
    if (eye < 1) eye = 1;
    Paint_DrawCircle((UWORD)(cx - r / 3), (UWORD)(cy - r / 4), (UWORD)eye,
                     EPD_7IN3F_BLACK, DOT_PIXEL_1X1, DRAW_FILL_FULL);
    Paint_DrawCircle((UWORD)(cx + r / 3), (UWORD)(cy - r / 4), (UWORD)eye,
                     EPD_7IN3F_BLACK, DOT_PIXEL_1X1, DRAW_FILL_FULL);
    smile(cx, cy + r / 6, r / 2);
}

static void draw_rofl(int x, int y, int s)
{
    int r = s / 2 - 1;
    int cx = x + s / 2;
    int cy = y + s / 2;
    face_disc(cx, cy, r);
    int ex = r / 3;
    squint(cx - ex, cy - r / 4, r / 4);
    squint(cx + ex, cy - r / 4, r / 4);
    int mr = r / 3;
    if (mr < 3) mr = 3;
    Paint_DrawCircle((UWORD)cx, (UWORD)(cy + r / 5), (UWORD)mr, EPD_7IN3F_BLACK, DOT_PIXEL_1X1, DRAW_FILL_FULL);
    Paint_DrawCircle((UWORD)cx, (UWORD)(cy + r / 4), (UWORD)(mr / 2), EPD_7IN3F_RED, DOT_PIXEL_1X1, DRAW_FILL_FULL);
    tear(cx - r, cy + r / 3, r / 5);
    tear(cx + r, cy + r / 3, r / 5);
}

static void draw_one_eye(int cx, int cy, int r)
{
    if (r < 4) r = 4;
    Paint_DrawCircle((UWORD)cx, (UWORD)cy, (UWORD)r, EPD_7IN3F_BLACK, DOT_PIXEL_1X1, DRAW_FILL_FULL);
    Paint_DrawCircle((UWORD)cx, (UWORD)cy, (UWORD)(r - 2), EPD_7IN3F_WHITE, DOT_PIXEL_1X1, DRAW_FILL_FULL);
    Paint_DrawCircle((UWORD)(cx + 1), (UWORD)(cy + 1), (UWORD)(r / 2), EPD_7IN3F_BLACK, DOT_PIXEL_1X1, DRAW_FILL_FULL);
    int hr = r / 6;
    if (hr < 1) hr = 1;
    Paint_DrawCircle((UWORD)(cx - r / 3), (UWORD)(cy - r / 3), (UWORD)hr, EPD_7IN3F_WHITE, DOT_PIXEL_1X1, DRAW_FILL_FULL);
}

static void draw_eyes(int x, int y, int h)
{
    int r = h / 2 - 2;
    draw_one_eye(x + r + 1, y + h / 2, r);
    draw_one_eye(x + h + r, y + h / 2, r);
}

static void flame(int x, int y, int w, int h, UWORD color)
{
    int cx = x + w / 2;
    int span = h;
    if (span < 2 || w < 2) return;
    int half = w / 2;
    for (int i = 0; i < span; i++) {
        int wide = (i * half) / span;
        if (i > span / 3) {
            int back = ((i - span / 3) * (half / 3)) / (span - span / 3 + 1);
            if (wide > half - back) wide = half - back;
        }
        if (wide < 1) wide = 1;
        fill_rect(cx - wide, y + i, cx + wide, y + i + 1, color);
    }
}

static void draw_fire(int x, int y, int w, int h)
{
    flame(x, y, w, h, EPD_7IN3F_RED);
    flame(x + w / 6, y + h / 4, (w * 2) / 3, (h * 3) / 4, EPD_7IN3F_ORANGE);
    flame(x + w / 4, y + h / 2, w / 2, h / 2, EPD_7IN3F_YELLOW);
}

static void draw_thumb(int x, int y, int w, int h)
{
    int palm_x = x + w / 4;
    fill_rect(palm_x, y + h / 2, x + w, y + h - 1, EPD_7IN3F_YELLOW);
    Paint_DrawCircle((UWORD)(x + (w * 2) / 3), (UWORD)(y + (h * 3) / 4), (UWORD)(w / 4), EPD_7IN3F_YELLOW, DOT_PIXEL_1X1, DRAW_FILL_FULL);
    fill_rect(x + w / 8, y + h / 5, x + w / 2, y + (h * 2) / 3, EPD_7IN3F_YELLOW);
    int tr = w / 6;
    if (tr < 2) tr = 2;
    Paint_DrawCircle((UWORD)(x + w / 4), (UWORD)(y + h / 5), (UWORD)tr, EPD_7IN3F_YELLOW, DOT_PIXEL_1X1, DRAW_FILL_FULL);
    fill_rect(x + w / 3, y + h / 2, x + w / 3 + 2, y + (h * 4) / 5, EPD_7IN3F_ORANGE);
}

static void draw_sun_icon(int x, int y, int s)
{
    int c = s / 2;
    int cx = x + c;
    int cy = y + c;
    int outer = c - 1;
    int gap = s / 6;
    int disc = s / 3;
    Paint_DrawLine((UWORD)cx, (UWORD)(cy - outer), (UWORD)cx, (UWORD)(cy - disc - 1), EPD_7IN3F_ORANGE, DOT_PIXEL_3X3, LINE_STYLE_SOLID);
    Paint_DrawLine((UWORD)cx, (UWORD)(cy + disc + 1), (UWORD)cx, (UWORD)(cy + outer), EPD_7IN3F_ORANGE, DOT_PIXEL_3X3, LINE_STYLE_SOLID);
    Paint_DrawLine((UWORD)(cx - outer), (UWORD)cy, (UWORD)(cx - disc - 1), (UWORD)cy, EPD_7IN3F_ORANGE, DOT_PIXEL_3X3, LINE_STYLE_SOLID);
    Paint_DrawLine((UWORD)(cx + disc + 1), (UWORD)cy, (UWORD)(cx + outer), (UWORD)cy, EPD_7IN3F_ORANGE, DOT_PIXEL_3X3, LINE_STYLE_SOLID);
    Paint_DrawLine((UWORD)(cx - outer + gap), (UWORD)(cy - outer + gap), (UWORD)(cx - disc), (UWORD)(cy - disc), EPD_7IN3F_ORANGE, DOT_PIXEL_3X3, LINE_STYLE_SOLID);
    Paint_DrawLine((UWORD)(cx + disc), (UWORD)(cy - disc), (UWORD)(cx + outer - gap), (UWORD)(cy - outer + gap), EPD_7IN3F_ORANGE, DOT_PIXEL_3X3, LINE_STYLE_SOLID);
    Paint_DrawLine((UWORD)(cx - outer + gap), (UWORD)(cy + outer - gap), (UWORD)(cx - disc), (UWORD)(cy + disc), EPD_7IN3F_ORANGE, DOT_PIXEL_3X3, LINE_STYLE_SOLID);
    Paint_DrawLine((UWORD)(cx + disc), (UWORD)(cy + disc), (UWORD)(cx + outer - gap), (UWORD)(cy + outer - gap), EPD_7IN3F_ORANGE, DOT_PIXEL_3X3, LINE_STYLE_SOLID);
    Paint_DrawCircle((UWORD)cx, (UWORD)cy, (UWORD)disc, EPD_7IN3F_YELLOW, DOT_PIXEL_1X1, DRAW_FILL_FULL);
    Paint_DrawCircle((UWORD)cx, (UWORD)cy, (UWORD)(disc / 2), EPD_7IN3F_ORANGE, DOT_PIXEL_1X1, DRAW_FILL_FULL);
}

static void draw_maple(int x, int y, int scale)
{
    static const char *leaf[] = {
        "      #.#      ",
        "     #####     ",
        "    #######    ",
        "   ## ### ##   ",
        "  ## ##### ##  ",
        " ############  ",
        "  ## ##### ##  ",
        "   # ##### #   ",
        "     #####     ",
        "      ###      ",
        "       #       ",
        "       #       ",
        "      ###      ",
    };
    int rows = 13;
    int cols = 15;
    for (int row = 0; row < rows; row++) {
        for (int col = 0; col < cols; col++) {
            if (leaf[row][col] != '#') continue;
            fill_rect(x + col * scale, y + row * scale,
                      x + (col + 1) * scale, y + (row + 1) * scale, EPD_7IN3F_RED);
        }
    }
}

static void draw_flag(int x, int y, int w, int h)
{
    int bar = w / 4;
    fill_rect(x, y, x + bar, y + h, EPD_7IN3F_RED);
    fill_rect(x + bar, y, x + w - bar, y + h, EPD_7IN3F_WHITE);
    fill_rect(x + w - bar, y, x + w, y + h, EPD_7IN3F_RED);
    int scale = h / 16;
    if (scale < 1) scale = 1;
    int lw = 15 * scale;
    int lh = 13 * scale;
    draw_maple(x + (w - lw) / 2, y + (h - lh) / 2, scale);
}

static int emoji_from_name(const char *name)
{
    if (strcmp(name, "heart") == 0 || strcmp(name, "love") == 0) return EMOJI_HEART;
    if (strcmp(name, "joy") == 0 || strcmp(name, "laugh") == 0 || strcmp(name, "lol") == 0) return EMOJI_JOY;
    if (strcmp(name, "eyes") == 0) return EMOJI_EYES;
    if (strcmp(name, "rofl") == 0 || strcmp(name, "rolling") == 0) return EMOJI_ROFL;
    if (strcmp(name, "fire") == 0 || strcmp(name, "flame") == 0) return EMOJI_FIRE;
    if (strcmp(name, "thumb") == 0 || strcmp(name, "like") == 0) return EMOJI_THUMB;
    if (strcmp(name, "sun") == 0) return EMOJI_SUN;
    if (strcmp(name, "flag") == 0 || strcmp(name, "canada") == 0) return EMOJI_FLAG;
    return 0;
}

static int emoji_code(const char *s, int *adv)
{
    if (s[0] != ':') return 0;
    const char *end = strchr(s + 1, ':');
    if (!end) return 0;
    int n = (int)(end - (s + 1));
    if (n < 1 || n > 14) return 0;
    char name[16];
    memcpy(name, s + 1, n);
    name[n] = 0;
    for (int i = 0; i < n; i++) name[i] = (char)tolower((unsigned char)name[i]);
    int kind = strcmp(name, "smile") == 0 ? EMOJI_SMILE : emoji_from_name(name);
    if (!kind) return 0;
    *adv = n + 2;
    return kind;
}

static int icon_w(int kind, int h)
{
    if (kind == EMOJI_EYES || kind == EMOJI_FLAG) return h * 2;
    if (kind == EMOJI_FIRE || kind == EMOJI_THUMB) return (h * 3) / 4;
    return h;
}

static void draw_icon(int kind, int x, int y, int h)
{
    int w = icon_w(kind, h);
    if (kind == EMOJI_HEART) draw_heart(x, y, h);
    else if (kind == EMOJI_SMILE) draw_smile(x, y, h);
    else if (kind == EMOJI_JOY) draw_joy(x, y, h);
    else if (kind == EMOJI_EYES) draw_eyes(x, y, h);
    else if (kind == EMOJI_ROFL) draw_rofl(x, y, h);
    else if (kind == EMOJI_FIRE) draw_fire(x, y, w, h);
    else if (kind == EMOJI_THUMB) draw_thumb(x, y, w, h);
    else if (kind == EMOJI_SUN) draw_sun_icon(x, y, h);
    else if (kind == EMOJI_FLAG) draw_flag(x, y + h / 8, w, (h * 3) / 4);
}

static int walk_greet(const char *s, const SerifFont *font, int x, int y, UWORD color, int draw)
{
    int cursor = x;
    int h = font->height;
    int i = 0;
    while (s[i]) {
        if (s[i] == ':') {
            int adv = 0;
            int kind = emoji_code(s + i, &adv);
            if (kind) {
                if (draw) draw_icon(kind, cursor, y, h);
                cursor += icon_w(kind, h) + 4;
                i += adv;
                continue;
            }
            if (draw) draw_serif(cursor, y, s + i, 1, font, color);
            cursor += span_px(font, s + i, 1);
            i++;
            continue;
        }
        int n = 0;
        while (s[i + n] && s[i + n] != ':') n++;
        if (draw) draw_serif(cursor, y, s + i, n, font, color);
        cursor += span_px(font, s + i, n);
        i += n;
    }
    return cursor - x;
}

static int draw_greet_line(int y, const char *s, UWORD color)
{
    if (!s || !s[0]) return y;
    const SerifFont *font = g_landscape ? &Serif22 : &Serif32;
    int w = walk_greet(s, font, 0, 0, color, 0);
    if (w > g_page_w - 16 && !g_landscape) {
        font = &Serif22;
        w = walk_greet(s, font, 0, 0, color, 0);
    }
    if (y + font->height >= g_page_h) return y;
    int x = (g_page_w - w) / 2;
    if (x < 4) x = 4;
    walk_greet(s, font, x, y, color, 1);
    return y + font->height;
}

static const int emoji_order[] = {
    EMOJI_HEART, EMOJI_JOY, EMOJI_EYES, EMOJI_ROFL,
    EMOJI_FIRE, EMOJI_THUMB, EMOJI_SUN, EMOJI_FLAG
};

static int emoji_row_width(void)
{
    int w = 0;
    int gap = 8;
    int h = 36;
    int n = 0;
    for (int i = 0; i < 8; i++) {
        if (!(g_style.emoji & emoji_order[i])) continue;
        w += icon_w(emoji_order[i], h) + gap;
        n++;
    }
    if (n > 0) w -= gap;
    return w;
}

static void draw_emoji_row(int x, int y)
{
    int gap = 8;
    int h = 36;
    for (int i = 0; i < 8; i++) {
        if (!(g_style.emoji & emoji_order[i])) continue;
        draw_icon(emoji_order[i], x, y, h);
        x += icon_w(emoji_order[i], h) + gap;
    }
}

static void paint_greeting(Time_data now)
{
    printf("=== GREETING PAGE (firmware %s) ===\r\n", LITCLOCK_VERSION);
    printf("orientation: %s\r\n", g_landscape ? "landscape" : "upright");
    printf("page size: %dx%d\r\n", g_page_w, g_page_h);
    char dt[48];
    date_text(dt, sizeof dt, now);
    printf("date: %s\r\n", dt);
    char tm[20];
    clock_text(tm, sizeof tm, now);
    printf("time: %s\r\n", tm);
    printf("hello: %s\r\n", g_style.hello ? "yes" : "no");
    printf("picture: %s\r\n", g_style.picture ? "yes" : "no");
    printf("bands: %s\r\n", g_style.bands ? "yes" : "no");
    printf("greet: \"%s\"\r\n", g_greet[0] ? g_greet : "(none)");
    char emoji[80];
    emoji_text(emoji, sizeof emoji);
    printf("emoji: %s\r\n", emoji);
    printf("colors: bg=%d text=%d greet=%d\r\n", g_style.bg, g_style.text, g_style.greet);
    Paint_Clear(g_style.bg);
    int y = g_landscape ? 16 : 36;
    if (g_style.bands) {
        color_bands(0, 0, g_page_w, g_landscape ? 28 : 56, 0);
        y = g_landscape ? 40 : 72;
    }
    if (g_style.picture) {
        if (g_landscape) {
            Paint_DrawCircle(120, 110, 36, EPD_7IN3F_YELLOW, DOT_PIXEL_1X1, DRAW_FILL_FULL);
            Paint_DrawCircle(120, 110, 16, EPD_7IN3F_ORANGE, DOT_PIXEL_1X1, DRAW_FILL_FULL);
            fill_rect(200, 70, 340, 160, EPD_7IN3F_BLUE);
            fill_rect(216, 82, 326, 148, EPD_7IN3F_WHITE);
            fill_rect(200, 70, 214, 160, EPD_7IN3F_RED);
            y = 176;
        } else {
            Paint_DrawCircle(360, 180, 48, EPD_7IN3F_YELLOW, DOT_PIXEL_1X1, DRAW_FILL_FULL);
            Paint_DrawCircle(360, 180, 20, EPD_7IN3F_ORANGE, DOT_PIXEL_1X1, DRAW_FILL_FULL);
            fill_rect(56, 130, 220, 250, EPD_7IN3F_BLUE);
            fill_rect(78, 146, 204, 234, EPD_7IN3F_WHITE);
            fill_rect(56, 130, 74, 250, EPD_7IN3F_RED);
            y = 280;
        }
    }
    if (g_style.hello) {
        draw_serif_centered(y, hello_for(now.hours), &Serif42, g_style.text);
        y += Serif42.height + 8;
    }
    y = draw_clock_and_date(y, now, g_landscape ? &Serif42 : &Serif54);
    draw_serif_centered(y, "Literature Clock", &Serif32, g_style.text);
    y += Serif32.height + 10;
    if (g_greet[0]) {
        y = draw_greet_line(y, g_greet, g_style.greet);
        y += 8;
    }
    if (g_style.emoji) {
        int ew = emoji_row_width();
        int eh = 56;
        int ex = (g_page_w - ew) / 2;
        int ey = y + 8;
        if (ey + eh >= g_page_h)
            ey = g_page_h - eh - 8;
        if (ey > 8 && ex > 0)
            draw_emoji_row(ex, ey);
    }
}

static void paint_page(Time_data now, int slot, int quote_count, float volts)
{
    printf("=== QUOTE PAGE (firmware %s) ===\r\n", LITCLOCK_VERSION);
    printf("orientation: %s\r\n", g_landscape ? "landscape" : "upright");
    printf("page size: %dx%d\r\n", g_page_w, g_page_h);
    printf("clock: 20%02d-%02d-%02d %02d:%02d:%02d\r\n",
           now.years, now.months, now.days, now.hours, now.minutes, now.seconds);
    char dt[48];
    date_text(dt, sizeof dt, now);
    printf("date shown: %s (%s)\r\n", g_style.show_date ? dt : "(hidden)", 
           g_style.show_date ? (g_style.date_fmt == DATE_LONG ? "long" : g_style.date_fmt == DATE_SHORT ? "short" : "numeric") : "off");
    char tm[20];
    clock_text(tm, sizeof tm, now);
    printf("time shown: %s (%s)\r\n", g_style.show_clock ? tm : "(hidden)", g_style.show_clock ? "visible" : "off");
    printf("quote: slot=%d count=%d\r\n", slot, quote_count);
    if (quote_count > 0) {
        printf("title: %s\r\n", g_title);
        printf("author: %s\r\n", g_author);
        printf("phrase: %s\r\n", g_phrase);
        int tlen = (int)strlen(g_text);
        printf("text: %d chars, \"%.*s%s\"\r\n", tlen, tlen > 60 ? 60 : tlen, g_text, tlen > 60 ? "..." : "");
    }
    printf("battery: %.2f V\r\n", volts);
    printf("colors: bg=%d text=%d time=%d phrase=%d title=%d\r\n",
           g_style.bg, g_style.text, g_style.time, g_style.phrase, g_style.title);
    Paint_Clear(g_style.bg);
    int y = g_landscape ? 16 : 28;
    int header = draw_clock_and_date(y, now, g_landscape ? &Serif42 : &Serif54);
    int quote_top = y;
    if (header != y) {
        if (g_style.rules) {
            int rule = header;
            fill_rect(MARGIN, rule, g_page_w - MARGIN, rule + 3, g_style.time);
            fill_rect(MARGIN, rule + 5, g_page_w - MARGIN, rule + 8, EPD_7IN3F_ORANGE);
            fill_rect(MARGIN, rule + 10, g_page_w - MARGIN, rule + 13, EPD_7IN3F_YELLOW);
            quote_top = rule + 24;
        } else {
            quote_top = header + 6;
        }
    }
    int foot = g_landscape ? 64 : 96;
    int quote_bot = g_page_h - foot;

    if (now.years == 0) {
        draw_serif_centered(quote_top + 20, "The clock is not set.", &Serif32, g_style.text);
        draw_serif_centered(quote_top + 70, "Put time.txt on the card.", &Serif22, g_style.text);
    } else if (quote_count > 0) {
        draw_quote_block(quote_top, quote_bot);
        if (g_landscape) {
            char by[140];
            if (quote_count > 1)
                snprintf(by, sizeof by, "%s  (%d of %d)", g_author, (slot % quote_count) + 1, quote_count);
            else
                snprintf(by, sizeof by, "%s", g_author);
            draw_serif_oneline(g_page_h - 56, g_title, &Serif22, g_style.title);
            draw_serif_oneline(g_page_h - 28, by, &Serif22, g_style.title);
        } else {
            draw_serif_oneline(g_page_h - 78, g_title, &Serif22, g_style.title);
            draw_serif_oneline(g_page_h - 50, g_author, &Serif22, g_style.title);
            if (quote_count > 1) {
                char which[24];
                snprintf(which, sizeof which, "%d of %d", (slot % quote_count) + 1, quote_count);
                draw_serif_centered(g_page_h - 24, which, &Serif22, g_style.title);
            }
        }
    } else if (quote_count == 0) {
        draw_serif_centered(quote_top + 40, "Add the quotes folder", &Serif32, g_style.text);
        draw_serif_centered(quote_top + 84, "to the card.", &Serif32, g_style.text);
    } else {
        char msg[40];
        char clock[20];
        clock_text(clock, sizeof clock, now);
        snprintf(msg, sizeof msg, "No passage for %s.", clock);
        draw_serif_centered(quote_top + 40, msg, &Serif32, g_style.text);
    }

    if (volts < 3.3f) {
        int w = span_px(&Serif22, "Low battery", 11);
        draw_serif(g_page_w - w - 8, 4, "Low battery", 11, &Serif22, EPD_7IN3F_RED);
    }
}

static UBYTE *begin_frame(void)
{
    printf("e-Paper init\r\n");
    EPD_7IN3F_Init();
    UDOUBLE imagesize = ((EPD_7IN3F_WIDTH % 2 == 0) ? (EPD_7IN3F_WIDTH / 2) : (EPD_7IN3F_WIDTH / 2 + 1)) * EPD_7IN3F_HEIGHT;
    UBYTE *image = (UBYTE *)malloc(imagesize);
    if (!image) {
        printf("no image buffer\r\n");
        return NULL;
    }
    Paint_NewImage(image, EPD_7IN3F_WIDTH, EPD_7IN3F_HEIGHT, 0, EPD_7IN3F_WHITE);
    Paint_SetScale(7);
    Paint_SetRotate(g_landscape ? ROTATE_180 : ROTATE_270);
    Paint_SelectImage(image);
    return image;
}

static void end_frame(UBYTE *image)
{
    if (!image) return;
    printf("e-Paper refresh\r\n");
    EPD_7IN3F_Display(image);
    /* A dead panel only comes back after seconds without power. */
    for (int attempt = 2; attempt <= 3 && EPD_7IN3F_RefreshMs < 5000; attempt++) {
        printf("PANEL DID NOT REFRESH (busy %lu ms). Attempt %d of 3, panel off for %d s.\r\n",
               (unsigned long)EPD_7IN3F_RefreshMs, attempt, attempt == 2 ? 6 : 20);
        EPD_7IN3F_PowerDown();
        g_epd_off_ms = (attempt == 2) ? 6000 : 20000;
        EPD_7IN3F_Init();
        EPD_7IN3F_Display(image);
    }
    g_epd_off_ms = 1500;
    if (EPD_7IN3F_RefreshMs < 5000)
        printf("PANEL STILL DID NOT REFRESH (busy %lu ms). The glass shows the old page.\r\n",
               (unsigned long)EPD_7IN3F_RefreshMs);
    else
        printf("refresh done, panel busy %lu ms\r\n", (unsigned long)EPD_7IN3F_RefreshMs);
    EPD_7IN3F_PowerDown();
    printf("panel power off (image stays on the glass)\r\n");
    free(image);
}

#define WELCOME_LINES 8
static int wrap_welcome(const char *text, const SerifFont *font,
                        char lines[WELCOME_LINES][LITCLOCK_WELCOME_MAX + 1])
{
    memset(lines, 0, WELCOME_LINES * (LITCLOCK_WELCOME_MAX + 1));
    int row = 0;
    for (int i = 0; text[i];) {
        int advance = 1, code_length = 0;
        if (emoji_code(text + i, &code_length)) advance = code_length;
        int len = (int)strlen(lines[row]);
        if (len == 0 && text[i] == ' ') {
            i++;
            continue;
        }
        memcpy(lines[row] + len, text + i, advance);
        lines[row][len + advance] = 0;
        if (walk_greet(lines[row], font, 0, 0, 0, 0) <= g_page_w - 2 * MARGIN) {
            i += advance;
            continue;
        }
        lines[row][len] = 0;
        if (!len || row + 1 >= WELCOME_LINES) return 0;
        char *space = strrchr(lines[row], ' ');
        if (space) {
            snprintf(lines[row + 1], LITCLOCK_WELCOME_MAX + 1, "%s", space + 1);
            *space = 0;
        }
        row++;
    }
    return row + 1;
}

int litclock_show_welcome(void)
{
    char text[LITCLOCK_WELCOME_MAX + 2];
    if (!litclock_read_line("0:/welcome.txt", text, sizeof text))
        snprintf(text, sizeof text, "%s", LITCLOCK_WELCOME_DEFAULT);
    if (strcmp(text, "off") == 0) return 0;
    if (!text[0] || strlen(text) > LITCLOCK_WELCOME_MAX) {
        printf("invalid welcome.txt; using default\r\n");
        snprintf(text, sizeof text, "%s", LITCLOCK_WELCOME_DEFAULT);
    }
    load_orient();
    load_style();
    char lines[WELCOME_LINES][LITCLOCK_WELCOME_MAX + 1];
    const SerifFont *fonts[] = {&Serif54, &Serif42, &Serif32, &Serif22};
    const SerifFont *font = NULL;
    int count = 0;
    for (unsigned i = 0; i < sizeof fonts / sizeof fonts[0]; i++) {
        count = wrap_welcome(text, fonts[i], lines);
        if (count && count * (fonts[i]->height + 8) <= g_page_h - 100) {
            font = fonts[i];
            break;
        }
    }
    if (!font) {
        printf("welcome text does not fit the screen\r\n");
        return 0;
    }
    UBYTE *image = begin_frame();
    if (!image) return 0;
    printf("=== STARTUP WELCOME ===\r\nwelcome: %s\r\n", text);
    Paint_Clear(g_style.bg);
    color_bands(0, 0, g_page_w, 20, 0);
    color_bands(0, g_page_h - 20, g_page_w, 20, 0);
    int y = (g_page_h - count * (font->height + 8)) / 2;
    for (int i = 0; i < count; i++) {
        int width = walk_greet(lines[i], font, 0, 0, g_style.greet, 0);
        walk_greet(lines[i], font, (g_page_w - width) / 2, y, g_style.greet, 1);
        y += font->height + 8;
    }
    end_frame(image);
    return 1;
}

static void test_colors(void)
{
    printf("=== TEST: 7 COLORS ===\r\n");
    UBYTE *image = begin_frame();
    if (!image) return;
    Paint_Clear(EPD_7IN3F_WHITE);
    
    UWORD colors[] = {EPD_7IN3F_BLACK, EPD_7IN3F_WHITE, EPD_7IN3F_RED,
                      EPD_7IN3F_YELLOW, EPD_7IN3F_ORANGE, EPD_7IN3F_GREEN, EPD_7IN3F_BLUE};
    const char *names[] = {"BLACK", "WHITE", "RED", "YELLOW", "ORANGE", "GREEN", "BLUE"};
    
    int bar_h = g_page_h / 7;
    for (int i = 0; i < 7; i++) {
        int y0 = i * bar_h;
        int y1 = (i == 6) ? g_page_h : (i + 1) * bar_h;
        fill_rect(0, y0, g_page_w, y1, colors[i]);
        
        UWORD text_color = (i == 1) ? EPD_7IN3F_BLACK : EPD_7IN3F_WHITE;
        draw_serif_centered(y0 + bar_h / 2 - Serif42.height / 2, names[i], &Serif42, text_color);
    }
    end_frame(image);
}

static void test_solid(UWORD color, const char *name)
{
    printf("=== TEST: SOLID %s ===\r\n", name);
    UBYTE *image = begin_frame();
    if (!image) return;
    Paint_Clear(color);
    UWORD text_color = (color == EPD_7IN3F_WHITE || color == EPD_7IN3F_YELLOW) ? EPD_7IN3F_BLACK : EPD_7IN3F_WHITE;
    draw_serif_centered(g_page_h / 2 - Serif54.height / 2, name, &Serif54, text_color);
    end_frame(image);
}

static void test_bars(void)
{
    printf("=== TEST: RAINBOW BARS ===\r\n");
    UBYTE *image = begin_frame();
    if (!image) return;
    Paint_Clear(EPD_7IN3F_WHITE);
    color_bands(0, 0, g_page_w, g_page_h, g_landscape ? 1 : 0);
    draw_serif_centered(g_page_h / 2 - Serif54.height / 2, "RAINBOW", &Serif54, EPD_7IN3F_WHITE);
    end_frame(image);
}

static void test_grid(void)
{
    printf("=== TEST: GRID ===\r\n");
    UBYTE *image = begin_frame();
    if (!image) return;
    Paint_Clear(EPD_7IN3F_WHITE);
    
    int step = 50;
    for (int x = 0; x < g_page_w; x += step) {
        Paint_DrawLine((UWORD)x, 0, (UWORD)x, (UWORD)g_page_h, EPD_7IN3F_BLACK, DOT_PIXEL_1X1, LINE_STYLE_SOLID);
    }
    for (int y = 0; y < g_page_h; y += step) {
        Paint_DrawLine(0, (UWORD)y, (UWORD)g_page_w, (UWORD)y, EPD_7IN3F_BLACK, DOT_PIXEL_1X1, LINE_STYLE_SOLID);
    }
    
    char dim[40];
    snprintf(dim, sizeof dim, "%d x %d", g_page_w, g_page_h);
    draw_serif_centered(g_page_h / 2 - Serif42.height / 2, dim, &Serif42, EPD_7IN3F_RED);
    end_frame(image);
}

int litclock_apply_time_file(Time_data *local)
{
    if (!mount_card()) return 0;
    FIL fil;
    FRESULT fr = f_open(&fil, "0:/time.txt", FA_READ);
    if (fr != FR_OK) {
        unmount_card();
        return 0;
    }
    char line[64];
    if (!f_gets(line, sizeof line, &fil)) {
        f_close(&fil);
        unmount_card();
        return 0;
    }
    f_close(&fil);

    int year, month, day, hour, minute, second = 0;
    int got = sscanf(line, "%d-%d-%d %d:%d:%d", &year, &month, &day, &hour, &minute, &second);
    int set = 0;
    if (got >= 5 && year >= 2001 && year <= 2099 &&
        month >= 1 && month <= 12 && day >= 1 && day <= 31 &&
        hour >= 0 && hour <= 23 && minute >= 0 && minute <= 59 &&
        second >= 0 && second <= 59) {
        *local = (Time_data){year % 100, month, day, hour, minute, second};
        set = 1;
    } else printf("invalid time.txt; file not applied\r\n");
    unmount_card();
    return set;
}

static void trim_line(char *s)
{
    int n = (int)strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' '))
        s[--n] = 0;
}

int litclock_read_line(const char *path, char *buf, int buf_n)
{
    buf[0] = 0;
    if (!path || buf_n < 2 || !mount_card()) return 0;
    FIL fil;
    int ok = 0;
    if (f_open(&fil, path, FA_READ) == FR_OK) {
        if (f_gets(buf, buf_n, &fil)) {
            trim_line(buf);
            ok = 1;
        }
        f_close(&fil);
    }
    unmount_card();
    return ok;
}

int litclock_store_line(const char *path, const char *line)
{
    if (!path || !line || !mount_card()) return 0;
    FIL fil;
    FRESULT fr = f_open(&fil, path, FA_CREATE_ALWAYS | FA_WRITE);
    if (fr != FR_OK) {
        unmount_card();
        return 0;
    }
    int written = f_printf(&fil, "%s\n", line);
    fr = f_close(&fil);
    unmount_card();
    return written == (int)strlen(line) + 1 && fr == FR_OK;
}

int litclock_remove_file(const char *path)
{
    if (!path || !mount_card()) return 0;
    FRESULT fr = f_unlink(path);
    unmount_card();
    return fr == FR_OK || fr == FR_NO_FILE;
}

static int allowed_gap(int n)
{
    return n == 1 || n == 5 || n == 10 || n == 15 || n == 30 || n == 60;
}

int litclock_read_interval(void)
{
    int interval = LITCLOCK_DEFAULT_MINUTES;
    if (!mount_card()) return interval;
    FIL fil;
    if (f_open(&fil, "0:/clock.txt", FA_READ) == FR_OK) {
        char line[32];
        if (f_gets(line, sizeof line, &fil)) {
            trim_line(line);
            for (char *p = line; *p; p++)
                *p = (char)tolower((unsigned char)*p);
            if (strstr(line, "rand"))
                interval = LITCLOCK_RANDOM;
            else
                interval = atoi(line);
        }
        f_close(&fil);
    }
    unmount_card();
    if (interval == LITCLOCK_RANDOM) {
        printf("interval random\r\n");
        return interval;
    }
    if (!allowed_gap(interval)) {
        printf("invalid clock.txt interval; using %d min\r\n", LITCLOCK_DEFAULT_MINUTES);
        return LITCLOCK_DEFAULT_MINUTES;
    }
    printf("interval %d min\r\n", interval);
    return interval;
}

int litclock_choose_slot(Time_data now, int button_held)
{
    int hhmm = now.hours * 100 + now.minutes;
    int date = now.years * 10000 + now.months * 100 + now.days;
    int saved_date = -1;
    int saved_hhmm = -1;
    int saved_slot = 0;
    int slot = 0;

    if (!mount_card()) return 0;
    FIL fil;
    if (f_open(&fil, "0:/slot.txt", FA_READ) == FR_OK) {
        char line[32];
        if (f_gets(line, sizeof line, &fil))
            sscanf(line, "%d %d %d", &saved_date, &saved_hhmm, &saved_slot);
        f_close(&fil);
    }
    if (button_held && saved_date == date && saved_hhmm == hhmm)
        slot = saved_slot + 1;

    if (f_open(&fil, "0:/slot.txt", FA_CREATE_ALWAYS | FA_WRITE) == FR_OK) {
        f_printf(&fil, "%d %d %d\r\n", date, hhmm, slot);
        f_close(&fil);
    }
    unmount_card();
    return slot;
}

static void load_orient(void)
{
    g_landscape = 1;
    if (!mount_card()) {
        g_page_w = 800;
        g_page_h = 480;
        return;
    }
    FIL fil;
    if (f_open(&fil, "0:/orient.txt", FA_READ) == FR_OK) {
        char line[32];
        if (f_gets(line, sizeof line, &fil)) {
            for (char *p = line; *p; p++)
                *p = (char)tolower((unsigned char)*p);
            if (strstr(line, "up") || strstr(line, "port"))
                g_landscape = 0;
        }
        f_close(&fil);
    }
    unmount_card();
    g_page_w = g_landscape ? 800 : 480;
    g_page_h = g_landscape ? 480 : 800;
    printf("orient %s\r\n", g_landscape ? "landscape" : "upright");
}

static const char *color_name(UWORD c)
{
    switch (c) {
    case EPD_7IN3F_WHITE: return "white";
    case EPD_7IN3F_GREEN: return "green";
    case EPD_7IN3F_BLUE: return "blue";
    case EPD_7IN3F_RED: return "red";
    case EPD_7IN3F_YELLOW: return "yellow";
    case EPD_7IN3F_ORANGE: return "orange";
    default: return "black";
    }
}

static int parse_color(const char *s, UWORD *out)
{
    if (strcmp(s, "black") == 0) *out = EPD_7IN3F_BLACK;
    else if (strcmp(s, "white") == 0) *out = EPD_7IN3F_WHITE;
    else if (strcmp(s, "green") == 0) *out = EPD_7IN3F_GREEN;
    else if (strcmp(s, "blue") == 0) *out = EPD_7IN3F_BLUE;
    else if (strcmp(s, "red") == 0) *out = EPD_7IN3F_RED;
    else if (strcmp(s, "yellow") == 0) *out = EPD_7IN3F_YELLOW;
    else if (strcmp(s, "orange") == 0) *out = EPD_7IN3F_ORANGE;
    else return 0;
    return 1;
}

static int parse_yes(const char *s, int *out)
{
    if (strcmp(s, "yes") == 0 || strcmp(s, "on") == 0) { *out = 1; return 1; }
    if (strcmp(s, "no") == 0 || strcmp(s, "off") == 0) { *out = 0; return 1; }
    return 0;
}

static const char *yesno(int v)
{
    return v ? "yes" : "no";
}

static void emoji_text(char *buf, int n)
{
    if (!g_style.emoji) {
        snprintf(buf, n, "off");
        return;
    }
    if ((g_style.emoji & EMOJI_ALL) == EMOJI_ALL) {
        snprintf(buf, n, "all");
        return;
    }
    buf[0] = 0;
    if (g_style.emoji & EMOJI_HEART) snprintf(buf + strlen(buf), n - strlen(buf), "heart ");
    if (g_style.emoji & EMOJI_JOY) snprintf(buf + strlen(buf), n - strlen(buf), "joy ");
    if (g_style.emoji & EMOJI_EYES) snprintf(buf + strlen(buf), n - strlen(buf), "eyes ");
    if (g_style.emoji & EMOJI_ROFL) snprintf(buf + strlen(buf), n - strlen(buf), "rofl ");
    if (g_style.emoji & EMOJI_FIRE) snprintf(buf + strlen(buf), n - strlen(buf), "fire ");
    if (g_style.emoji & EMOJI_THUMB) snprintf(buf + strlen(buf), n - strlen(buf), "thumb ");
    if (g_style.emoji & EMOJI_SUN) snprintf(buf + strlen(buf), n - strlen(buf), "sun ");
    if (g_style.emoji & EMOJI_FLAG) snprintf(buf + strlen(buf), n - strlen(buf), "flag ");
    int len = (int)strlen(buf);
    if (len > 0 && buf[len - 1] == ' ') buf[len - 1] = 0;
}

static const char *greetwhen_name(int v)
{
    if (v == GREET_HOUR) return "hour";
    if (v == GREET_ALWAYS) return "always";
    if (v == GREET_OFF) return "off";
    return "day";
}

static const char *photo_overlay_name(int value)
{
    if (value == (PHOTO_TIME | PHOTO_DATE)) return "both";
    if (value == PHOTO_TIME) return "time";
    if (value == PHOTO_DATE) return "date";
    return "off";
}

static const char *photo_position_name(int value)
{
    if (value == PHOTO_TOP_LEFT) return "top-left";
    if (value == PHOTO_BOTTOM_LEFT) return "bottom-left";
    if (value == PHOTO_BOTTOM_RIGHT) return "bottom-right";
    return "top-right";
}

static int apply_style_kv(const char *key, const char *val)
{
    if (strcmp(key, "bg") == 0) return parse_color(val, &g_style.bg);
    if (strcmp(key, "text") == 0) return parse_color(val, &g_style.text);
    if (strcmp(key, "time") == 0) return parse_color(val, &g_style.time);
    if (strcmp(key, "phrase") == 0) return parse_color(val, &g_style.phrase);
    if (strcmp(key, "title") == 0) return parse_color(val, &g_style.title);
    if (strcmp(key, "greet") == 0) return parse_color(val, &g_style.greet);
    if (strcmp(key, "clock") == 0) return parse_yes(val, &g_style.show_clock);
    if (strcmp(key, "ampm") == 0) return parse_yes(val, &g_style.ampm);
    if (strcmp(key, "hello") == 0) return parse_yes(val, &g_style.hello);
    if (strcmp(key, "picture") == 0) return parse_yes(val, &g_style.picture);
    if (strcmp(key, "bands") == 0) return parse_yes(val, &g_style.bands);
    if (strcmp(key, "rules") == 0) return parse_yes(val, &g_style.rules);
    if (strcmp(key, "photos") == 0) {
        if (!parse_yes(val, &g_style.photos)) return 0;
        if (!g_style.photos) g_style.quotes = 1;   /* something must show: back to quotes */
        return 1;
    }
    if (strcmp(key, "photooverlay") == 0) {
        if (strcmp(val, "both") == 0) g_style.photo_overlay = PHOTO_TIME | PHOTO_DATE;
        else if (strcmp(val, "time") == 0) g_style.photo_overlay = PHOTO_TIME;
        else if (strcmp(val, "date") == 0) g_style.photo_overlay = PHOTO_DATE;
        else if (strcmp(val, "off") == 0) g_style.photo_overlay = 0;
        else return 0;
        return 1;
    }
    if (strcmp(key, "photoposition") == 0) {
        if (strcmp(val, "top-left") == 0) g_style.photo_position = PHOTO_TOP_LEFT;
        else if (strcmp(val, "top-right") == 0) g_style.photo_position = PHOTO_TOP_RIGHT;
        else if (strcmp(val, "bottom-left") == 0) g_style.photo_position = PHOTO_BOTTOM_LEFT;
        else if (strcmp(val, "bottom-right") == 0) g_style.photo_position = PHOTO_BOTTOM_RIGHT;
        else return 0;
        return 1;
    }
    if (strcmp(key, "quotes") == 0) {
        int q;
        if (!parse_yes(val, &q)) return 0;
        if (!q && !g_style.photos) return 0;       /* quotes off needs photos on */
        g_style.quotes = q;
        return 1;
    }
    if (strcmp(key, "photoat") == 0) {
        if (!isdigit((unsigned char)val[0])) return 0;
        int m = atoi(val);
        if (m < 0 || m > 59) return 0;
        g_style.photoat = m;
        return 1;
    }
    if (strcmp(key, "photoevery") == 0) {
        if (!isdigit((unsigned char)val[0])) return 0;
        int n = atoi(val);
        if (n != 5 && n != 10 && n != 15 && n != 20 && n != 30 && n != 60) return 0;
        g_style.photoevery = n;
        return 1;
    }
    if (strcmp(key, "photofor") == 0) {
        if (!isdigit((unsigned char)val[0])) return 0;
        int n = atoi(val);
        if (n < 1 || n > 60) return 0;
        g_style.photofor = n;
        return 1;
    }
    if (strcmp(key, "format") == 0) {
        if (strcmp(val, "24") == 0 || strcmp(val, "24h") == 0) { g_style.hour24 = 1; return 1; }
        if (strcmp(val, "12") == 0 || strcmp(val, "12h") == 0) { g_style.hour24 = 0; return 1; }
        return 0;
    }
    if (strcmp(key, "date") == 0) {
        if (strcmp(val, "short") == 0) { g_style.show_date = 1; g_style.date_fmt = DATE_SHORT; return 1; }
        if (strcmp(val, "long") == 0) { g_style.show_date = 1; g_style.date_fmt = DATE_LONG; return 1; }
        if (strcmp(val, "numeric") == 0) { g_style.show_date = 1; g_style.date_fmt = DATE_NUM; return 1; }
        return parse_yes(val, &g_style.show_date);
    }
    if (strcmp(key, "emoji") == 0) {
        if (strcmp(val, "off") == 0 || strcmp(val, "no") == 0 || strcmp(val, "none") == 0) {
            g_style.emoji = 0;
            return 1;
        }
        if (strcmp(val, "all") == 0 || strcmp(val, "yes") == 0) {
            g_style.emoji = EMOJI_ALL;
            return 1;
        }
        int bits = 0;
        int any = 0;
        const char *p = val;
        while (*p) {
            while (*p == ' ' || *p == '+' || *p == ',') p++;
            if (!*p) break;
            char word[16];
            int n = 0;
            while (*p && *p != ' ' && *p != '+' && *p != ',' && n < 15)
                word[n++] = *p++;
            word[n] = 0;
            any = 1;
            if (strcmp(word, "all") == 0) bits = EMOJI_ALL;
            else {
                int kind = emoji_from_name(word);
                if (!kind) return 0;
                bits |= kind;
            }
        }
        if (!any) return 0;
        g_style.emoji = bits;
        return 1;
    }
    if (strcmp(key, "greetwhen") == 0) {
        if (strcmp(val, "off") == 0 || strcmp(val, "no") == 0) g_style.greetwhen = GREET_OFF;
        else if (strcmp(val, "day") == 0) g_style.greetwhen = GREET_DAY;
        else if (strcmp(val, "hour") == 0) g_style.greetwhen = GREET_HOUR;
        else if (strcmp(val, "always") == 0 || strcmp(val, "every") == 0) g_style.greetwhen = GREET_ALWAYS;
        else return 0;
        return 1;
    }
    return 0;
}

static void load_style(void)
{
    style_defaults();
    if (!mount_card()) return;
    FIL fil;
    if (f_open(&fil, "0:/style.txt", FA_READ) == FR_OK) {
        char line[64];
        while (f_gets(line, sizeof line, &fil)) {
            trim_line(line);
            char *sp = strchr(line, ' ');
            if (!sp) continue;
            *sp = 0;
            char *val = sp + 1;
            while (*val == ' ') val++;
            for (char *p = line; *p; p++) *p = (char)tolower((unsigned char)*p);
            for (char *p = val; *p; p++) *p = (char)tolower((unsigned char)*p);
            apply_style_kv(line, val);
        }
        f_close(&fil);
    }
    unmount_card();
}

static int save_style(void)
{
    if (!mount_card()) return 0;
    FIL fil;
    if (f_open(&fil, "0:/style.txt", FA_CREATE_ALWAYS | FA_WRITE) != FR_OK) {
        unmount_card();
        return 0;
    }
    const char *date = "no";
    if (g_style.show_date) {
        if (g_style.date_fmt == DATE_SHORT) date = "short";
        else if (g_style.date_fmt == DATE_NUM) date = "numeric";
        else date = "long";
    }
    f_printf(&fil, "bg %s\n", color_name(g_style.bg));
    f_printf(&fil, "text %s\n", color_name(g_style.text));
    f_printf(&fil, "time %s\n", color_name(g_style.time));
    f_printf(&fil, "phrase %s\n", color_name(g_style.phrase));
    f_printf(&fil, "title %s\n", color_name(g_style.title));
    f_printf(&fil, "greet %s\n", color_name(g_style.greet));
    f_printf(&fil, "clock %s\n", yesno(g_style.show_clock));
    f_printf(&fil, "date %s\n", date);
    f_printf(&fil, "format %s\n", g_style.hour24 ? "24" : "12");
    f_printf(&fil, "ampm %s\n", yesno(g_style.ampm));
    f_printf(&fil, "hello %s\n", yesno(g_style.hello));
    f_printf(&fil, "picture %s\n", yesno(g_style.picture));
    f_printf(&fil, "bands %s\n", yesno(g_style.bands));
    f_printf(&fil, "rules %s\n", yesno(g_style.rules));
    f_printf(&fil, "quotes %s\n", yesno(g_style.quotes));
    f_printf(&fil, "photos %s\n", yesno(g_style.photos));
    f_printf(&fil, "photoat %d\n", g_style.photoat);
    f_printf(&fil, "photoevery %d\n", g_style.photoevery);
    f_printf(&fil, "photofor %d\n", g_style.photofor);
    f_printf(&fil, "photooverlay %s\n", photo_overlay_name(g_style.photo_overlay));
    f_printf(&fil, "photoposition %s\n", photo_position_name(g_style.photo_position));
    char emoji[80];
    emoji_text(emoji, sizeof emoji);
    f_printf(&fil, "emoji %s\n", emoji);
    f_printf(&fil, "greetwhen %s\n", greetwhen_name(g_style.greetwhen));
    f_close(&fil);
    unmount_card();
    return 1;
}

int litclock_style_set(const char *key, const char *value)
{
    if (!key || !value || !value[0]) return 0;
    char k[24], v[80];
    snprintf(k, sizeof k, "%s", key);
    snprintf(v, sizeof v, "%s", value);
    for (char *p = k; *p; p++) *p = (char)tolower((unsigned char)*p);
    for (char *p = v; *p; p++) *p = (char)tolower((unsigned char)*p);
    load_style();
    if (!apply_style_kv(k, v)) return 0;
    return save_style();
}

void litclock_style_print(void)
{
    load_style();
    const char *date = "no";
    if (g_style.show_date) {
        if (g_style.date_fmt == DATE_SHORT) date = "short";
        else if (g_style.date_fmt == DATE_NUM) date = "numeric";
        else date = "long";
    }
    printf("bg %s\n", color_name(g_style.bg));
    printf("text %s\n", color_name(g_style.text));
    printf("time %s\n", color_name(g_style.time));
    printf("phrase %s\n", color_name(g_style.phrase));
    printf("title %s\n", color_name(g_style.title));
    printf("greet %s\n", color_name(g_style.greet));
    printf("clock %s\n", yesno(g_style.show_clock));
    printf("date %s\n", date);
    printf("format %s\n", g_style.hour24 ? "24" : "12");
    printf("ampm %s\n", yesno(g_style.ampm));
    printf("hello %s\n", yesno(g_style.hello));
    printf("picture %s\n", yesno(g_style.picture));
    printf("bands %s\n", yesno(g_style.bands));
    printf("rules %s\n", yesno(g_style.rules));
    printf("quotes %s\n", yesno(g_style.quotes));
    printf("photos %s\n", yesno(g_style.photos));
    printf("photoat %d\n", g_style.photoat);
    printf("photoevery %d\n", g_style.photoevery);
    printf("photofor %d\n", g_style.photofor);
    printf("photooverlay %s\n", photo_overlay_name(g_style.photo_overlay));
    printf("photoposition %s\n", photo_position_name(g_style.photo_position));
    char emoji[80];
    emoji_text(emoji, sizeof emoji);
    printf("emoji %s\n", emoji);
    printf("greetwhen %s\n", greetwhen_name(g_style.greetwhen));
}

/* greet.txt "off" skips the greeting page. Otherwise greetwhen decides:
   day (once each day), hour, always, or off. */
static int claim_greeting(Time_data now)
{
    g_greet[0] = 0;
    if (g_style.greetwhen == GREET_OFF) return 0;
    if (now.years == 0 || !mount_card()) return 0;

    FIL fil;
    int have_greet = 0;
    if (f_open(&fil, "0:/greet.txt", FA_READ) == FR_OK) {
        have_greet = 1;
        if (f_gets(g_greet, sizeof g_greet, &fil))
            trim_line(g_greet);
        f_close(&fil);
    }
    if (!have_greet)
        snprintf(g_greet, sizeof g_greet, "%s", DEFAULT_GREET);
    if (strcmp(g_greet, "off") == 0) {
        g_greet[0] = 0;
        unmount_card();
        return 0;
    }

    if (g_style.greetwhen == GREET_ALWAYS) {
        unmount_card();
        return 1;
    }

    char today[16];
    int ncmp = 7;
    if (g_style.greetwhen == GREET_HOUR) {
        snprintf(today, sizeof today, "2%02d%02d%02d%02d", now.years, now.months, now.days, now.hours);
        ncmp = 9;
    } else {
        snprintf(today, sizeof today, "2%02d%02d%02d", now.years, now.months, now.days);
    }
    int show = 1;
    if (f_open(&fil, "0:/greetday.txt", FA_READ) == FR_OK) {
        char line[16];
        if (f_gets(line, sizeof line, &fil) && strncmp(line, today, ncmp) == 0)
            show = 0;
        f_close(&fil);
    }
    if (show && f_open(&fil, "0:/greetday.txt", FA_CREATE_ALWAYS | FA_WRITE) == FR_OK) {
        f_printf(&fil, "%s\r\n", today);
        f_close(&fil);
    }
    unmount_card();
    return show;
}

void litclock_test(const char *name)
{
    load_orient();
    if (!name || !name[0] || strcmp(name, "colors") == 0) {
        test_colors();
    } else if (strcmp(name, "bars") == 0 || strcmp(name, "rainbow") == 0) {
        test_bars();
    } else if (strcmp(name, "grid") == 0) {
        test_grid();
    } else if (strcmp(name, "black") == 0) {
        test_solid(EPD_7IN3F_BLACK, "BLACK");
    } else if (strcmp(name, "white") == 0) {
        test_solid(EPD_7IN3F_WHITE, "WHITE");
    } else if (strcmp(name, "red") == 0) {
        test_solid(EPD_7IN3F_RED, "RED");
    } else if (strcmp(name, "yellow") == 0) {
        test_solid(EPD_7IN3F_YELLOW, "YELLOW");
    } else if (strcmp(name, "orange") == 0) {
        test_solid(EPD_7IN3F_ORANGE, "ORANGE");
    } else if (strcmp(name, "green") == 0) {
        test_solid(EPD_7IN3F_GREEN, "GREEN");
    } else if (strcmp(name, "blue") == 0) {
        test_solid(EPD_7IN3F_BLUE, "BLUE");
    } else {
        printf("unknown test: %s\r\n", name);
        printf("try: colors bars grid black white red yellow orange green blue\r\n");
    }
}

static void draw_photo_plate(Time_data t)
{
    if (!g_style.photo_overlay) return;
    char time[24], date[40];
    clock_text(time, sizeof time, t);
    date_text_format(date, sizeof date, t, DATE_PHOTO);
    int time_width = (g_style.photo_overlay & PHOTO_TIME) ? span_px(&Serif32, time, strlen(time)) : 0;
    int date_width = (g_style.photo_overlay & PHOTO_DATE) ? span_px(&Serif22, date, strlen(date)) : 0;
    int width = (time_width > date_width ? time_width : date_width) + 24;
    int height = 16 + ((g_style.photo_overlay & PHOTO_TIME) ? Serif32.height : 0)
                    + ((g_style.photo_overlay & PHOTO_DATE) ? Serif22.height : 0);
    int right = g_style.photo_position == PHOTO_TOP_RIGHT || g_style.photo_position == PHOTO_BOTTOM_RIGHT;
    int bottom = g_style.photo_position == PHOTO_BOTTOM_LEFT || g_style.photo_position == PHOTO_BOTTOM_RIGHT;
    int x0 = right ? g_page_w - width - 14 : 14;
    int y0 = bottom ? g_page_h - height - 14 : 14;
    int x1 = x0 + width;
    int y1 = y0 + height;
    fill_rect(x0, y0, x1, y1, EPD_7IN3F_WHITE);
    Paint_DrawRectangle((UWORD)x0, (UWORD)y0, (UWORD)x1, (UWORD)y1,
                        EPD_7IN3F_BLACK, DOT_PIXEL_2X2, DRAW_FILL_EMPTY);
    int y = y0 + 8;
    if (g_style.photo_overlay & PHOTO_TIME) {
        draw_serif(x0 + (width - time_width) / 2, y, time, strlen(time), &Serif32, g_style.time);
        y += Serif32.height;
    }
    if (g_style.photo_overlay & PHOTO_DATE)
        draw_serif(x0 + (width - date_width) / 2, y, date, strlen(date), &Serif22, g_style.time);
}

static int show_image_impl(const char *filename, const Time_data *overlay)
{
    if (!filename || !filename[0]) {
        printf("usage: image filename.bmp\r\n");
        return 0;
    }
    
    char path[80];
    if (filename[0] == '0' && filename[1] == ':') {
        snprintf(path, sizeof path, "%s", filename);
    } else if (strncmp(filename, "pic/", 4) == 0) {
        snprintf(path, sizeof path, "0:/%s", filename);
    } else {
        snprintf(path, sizeof path, "0:/pic/%s", filename);
    }
    
    load_orient();
    printf("=== IMAGE: %s ===\r\n", path);
    printf("orientation: %s\r\n", g_landscape ? "landscape" : "upright");
    printf("page size: %dx%d\r\n", g_page_w, g_page_h);

    if (!mount_card()) {
        printf("SD card not found\r\n");
        return 0;
    }

    FIL fil;
    FRESULT fr = f_open(&fil, path, FA_READ);
    if (fr != FR_OK) {
        printf("cannot open %s (%d), try: list\r\n", path, fr);
        unmount_card();
        return 0;
    }

    uint8_t hdr[54];
    UINT br = 0;
    if (f_read(&fil, hdr, sizeof hdr, &br) != FR_OK || br != sizeof hdr
        || hdr[0] != 'B' || hdr[1] != 'M') {
        printf("not a BMP file\r\n");
        f_close(&fil);
        unmount_card();
        return 0;
    }
    uint32_t offset = hdr[10] | (hdr[11] << 8) | (hdr[12] << 16) | ((uint32_t)hdr[13] << 24);
    int32_t sw = (int32_t)(hdr[18] | (hdr[19] << 8) | (hdr[20] << 16) | ((uint32_t)hdr[21] << 24));
    int32_t sh = (int32_t)(hdr[22] | (hdr[23] << 8) | (hdr[24] << 16) | ((uint32_t)hdr[25] << 24));
    int bits = hdr[28] | (hdr[29] << 8);
    int top_down = sh < 0;
    if (top_down) sh = -sh;
    printf("bmp %dx%d, %d bit, %s\r\n", (int)sw, (int)sh, bits, top_down ? "top-down" : "bottom-up");
    if (bits != 24 || sw < 1 || sh < 1 || sw > 2000 || sh > 2000) {
        printf("need a 24-bit BMP, use scripts/convert_image.py\r\n");
        f_close(&fil);
        unmount_card();
        return 0;
    }

    int rotate = 0;
    if (sw == g_page_h && sh == g_page_w) {
        rotate = 1;
        printf("image is the other orientation, turning it 90 degrees\r\n");
    } else if (sw != g_page_w || sh != g_page_h) {
        printf("size differs from the page, centering\r\n");
    }

    UBYTE *image = begin_frame();
    if (!image) {
        f_close(&fil);
        unmount_card();
        return 0;
    }
    Paint_Clear(EPD_7IN3F_WHITE);

    static const uint8_t pal[7][3] = {
        {0, 0, 0}, {255, 255, 255}, {0, 255, 0}, {0, 0, 255},
        {255, 0, 0}, {255, 255, 0}, {255, 128, 0}
    };
    int row_bytes = (int)(((sw * 3) + 3) & ~3);
    uint8_t *row = (uint8_t *)malloc((size_t)row_bytes);
    if (!row) {
        printf("no row buffer\r\n");
        free(image);
        f_close(&fil);
        unmount_card();
        return 0;
    }

    int dw = rotate ? (int)sh : (int)sw;
    int dh = rotate ? (int)sw : (int)sh;
    int ox = (g_page_w - dw) / 2;
    int oy = (g_page_h - dh) / 2;
    for (int r = 0; r < sh; r++) {
        int file_row = top_down ? r : (int)sh - 1 - r;
        if (f_lseek(&fil, offset + (uint32_t)file_row * (uint32_t)row_bytes) != FR_OK
            || f_read(&fil, row, (UINT)row_bytes, &br) != FR_OK || br != (UINT)row_bytes) {
            printf("short read at row %d\r\n", r);
            break;
        }
        for (int c = 0; c < sw; c++) {
            int b = row[c * 3], g = row[c * 3 + 1], rr = row[c * 3 + 2];
            int best = 1, bestd = 1 << 30;
            for (int p = 0; p < 7; p++) {
                int dr = rr - pal[p][0], dg = g - pal[p][1], db = b - pal[p][2];
                int d = dr * dr + dg * dg + db * db;
                if (d < bestd) { bestd = d; best = p; }
            }
            int lx = rotate ? (int)sh - 1 - r : c;
            int ly = rotate ? c : r;
            int px = ox + lx, py = oy + ly;
            if (px < 0 || py < 0 || px >= g_page_w || py >= g_page_h) continue;
            Paint_SetPixel((UWORD)px, (UWORD)py, (UWORD)best);
        }
        watchdog_update();
    }
    free(row);
    f_close(&fil);
    unmount_card();

    if (overlay) {
        draw_photo_plate(*overlay);
        printf("photo overlay: %s %s\r\n", photo_overlay_name(g_style.photo_overlay),
               photo_position_name(g_style.photo_position));
    }
    end_frame(image);
    printf("image shown. The next page turn will replace it.\r\n");
    return 1;
}

int litclock_show_image(const char *filename)
{
    return show_image_impl(filename, NULL);
}

static int has_bmp_ext(const char *name)
{
    int len = (int)strlen(name);
    return len > 4 && strcasecmp(name + len - 4, ".bmp") == 0;
}

static int name_has(const char *name, const char *part)
{
    char low[64];
    int i = 0;
    for (; name[i] && i < (int)sizeof low - 1; i++)
        low[i] = (char)tolower((unsigned char)name[i]);
    low[i] = 0;
    return strstr(low, part) != NULL;
}

static char g_last_photo[64];

/* Count the pictures in pic/ that suit the frame, and copy out number `pick`
   (pick < 0 only counts). A picture named *_land is skipped when the frame
   stands upright, and *_port when it lies down. */
static int scan_photos(int orient_filter, int skip_last, int pick, char *out, int out_n)
{
    DIR dir;
    FILINFO fno;
    if (f_opendir(&dir, "0:/pic") != FR_OK) return 0;
    int count = 0;
    while (f_readdir(&dir, &fno) == FR_OK && fno.fname[0]) {
        if ((fno.fattrib & AM_DIR) || fno.fname[0] == '.') continue;
        if (!has_bmp_ext(fno.fname)) continue;
        if (orient_filter && name_has(fno.fname, g_landscape ? "_port" : "_land")) continue;
        if (skip_last && g_last_photo[0] && strcmp(fno.fname, g_last_photo) == 0) continue;
        if (count == pick && out) snprintf(out, (size_t)out_n, "%s", fno.fname);
        count++;
    }
    f_closedir(&dir);
    return count;
}

/* Pick a random picture for this orientation. Never the same one twice in a
   row when there is another to choose from. */
static int pick_photo(char *out, int out_n)
{
    if (!mount_card()) return 0;
    int orient_filter = 1, skip_last = 1;
    int count = scan_photos(orient_filter, skip_last, -1, NULL, 0);
    if (count == 0) { skip_last = 0; count = scan_photos(orient_filter, skip_last, -1, NULL, 0); }
    if (count == 0) { orient_filter = 0; count = scan_photos(orient_filter, skip_last, -1, NULL, 0); }
    if (count == 0) { unmount_card(); return 0; }
    uint32_t r = (uint32_t)time_us_64();
    r ^= r >> 15;
    int pick = (int)(r % (uint32_t)count);
    out[0] = 0;
    scan_photos(orient_filter, skip_last, pick, out, out_n);
    unmount_card();
    printf("picture %d of %d: %s\r\n", pick + 1, count, out);
    return out[0] != 0;
}

/* Picture windows. A window opens at photoat minutes past the hour and again
   every photoevery minutes, and lasts photofor minutes. Outside a window the
   quote shows. photoevery divides 60, so the pattern repeats every hour.
   Example: every 10, for 5, at 0 gives a picture at :00-:04, quotes at :05-:09. */
static int photo_for_eff(void)
{
    return g_style.photofor < g_style.photoevery ? g_style.photofor : g_style.photoevery;
}

static int photo_phase(Time_data now)
{
    int every = g_style.photoevery;
    return (((int)now.minutes - g_style.photoat) % every + every) % every;
}

int litclock_photo_active(Time_data now)
{
    if (!g_style.photos || now.years == 0) return 0;
    if (!g_style.quotes) return 1;                 /* pictures only: always a window */
    return photo_phase(now) < photo_for_eff();
}

/* Minutes until the picture window next opens or closes. -1 when pictures are
   off or the window never closes (photofor covers the whole cycle). */
int litclock_photo_edge(Time_data now)
{
    if (!g_style.photos || now.years == 0 || !g_style.quotes) return -1;
    int every = g_style.photoevery, len = photo_for_eff();
    if (len >= every) return -1;
    int phase = photo_phase(now);
    return phase < len ? len - phase : every - phase;
}

/* Show a random picture with the configured overlay. */
static int show_photo_page(Time_data now)
{
    char name[64];
    if (!pick_photo(name, sizeof name)) {
        printf("no pictures in pic/, showing the quote\r\n");
        return 0;
    }
    char path[80];
    snprintf(path, sizeof path, "pic/%s", name);
    if (!show_image_impl(path, &now)) return 0;
    snprintf(g_last_photo, sizeof g_last_photo, "%s", name);
    return 1;
}

int litclock_list_images(void)
{
    if (!mount_card()) {
        printf("SD card not found\r\n");
        return 0;
    }
    
    printf("=== IMAGES IN pic/ ===\r\n");
    
    DIR dir;
    FILINFO fno;
    FRESULT fr = f_opendir(&dir, "0:/pic");
    if (fr != FR_OK) {
        printf("cannot open pic/: %d\r\n", fr);
        unmount_card();
        return 0;
    }
    
    int count = 0;
    while (1) {
        fr = f_readdir(&dir, &fno);
        if (fr != FR_OK || fno.fname[0] == 0) break;
        
        // Skip directories and hidden files
        if (fno.fattrib & AM_DIR) continue;
        if (fno.fname[0] == '.') continue;
        
        // Show .bmp files
        int len = strlen(fno.fname);
        if (len > 4 && 
            (strcasecmp(fno.fname + len - 4, ".bmp") == 0 ||
             strcasecmp(fno.fname + len - 4, ".BMP") == 0)) {
            printf("  %s (%lu bytes)\r\n", fno.fname, fno.fsize);
            count++;
        }
    }
    
    f_closedir(&dir);
    unmount_card();
    
    if (count == 0) {
        printf("No BMP files found\r\n");
    } else {
        printf("\nTotal: %d image%s\r\n", count, count == 1 ? "" : "s");
        printf("Use: image filename.bmp\r\n");
    }
    
    return count;
}

void litclock_show(Time_data now, int slot, float volts)
{
    load_orient();
    load_style();
    int photo_due = litclock_photo_active(now);
    int quote_count = 0;
    if (now.years != 0 && !photo_due)
        quote_count = load_quote(now, &slot);
    int greet = claim_greeting(now);
    printf("%02d:%02d slot %d%s\r\n", now.hours, now.minutes, slot, photo_due ? " (picture hour)" : "");

    if (greet) {
        UBYTE *image = begin_frame();
        if (image) {
            paint_greeting(now);
            end_frame(image);
        }
    }

    if (photo_due) {
        if (show_photo_page(now)) return;
        quote_count = load_quote(now, &slot);
    } else if (quote_count < 0 && g_style.photos) {
        printf("no passage for this minute; trying a picture\r\n");
        if (show_photo_page(now)) return;
    }

    UBYTE *image = begin_frame();
    if (!image) return;
    paint_page(now, slot, quote_count, volts);
    end_frame(image);
}

static int days_in_month(int year, int month)
{
    static const int days[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month == 2 && (year % 4) == 0) return 29;
    if (month < 1 || month > 12) return 31;
    return days[month];
}

void litclock_arm(Time_data now, int interval_min)
{
    /* No RTC alarm. It reaches the NEXT key through the AUTO-NEXT switch,
       fires "next" one second early and the panel stops answering. The
       Pico's own timer decides when the page turns. */
    (void)now;
    (void)interval_min;
    PCF85063_alarm_Time_Disable();
    PCF85063_clear_alarm_flag();
    printf("rtc alarm off (the Pico timer turns the pages)\r\n");
}
