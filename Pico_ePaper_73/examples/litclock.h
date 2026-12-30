/*
 * Literature Clock for the Waveshare PhotoPainter (RP2040, 7.3" 7-color e-paper)
 * Author: Markus van Kempen <Markus.van.Kempen@gmail.com>
 * Version: see LITCLOCK_VERSION in examples/litclock.h, history in README.md
 */
#ifndef LITCLOCK_H_
#define LITCLOCK_H_

#define LITCLOCK_NAME   "Literature Clock"
/* Single source of truth. Bump it here and add a line to README.md. */
#define LITCLOCK_VERSION "0.15.1"
#define LITCLOCK_AUTHOR "Markus van Kempen"
#define LITCLOCK_EMAIL  "Markus.van.Kempen@gmail.com"

#include "waveshare_PCF85063.h"

/* The panel takes about half a minute to refresh, so a page never
   turns faster than this. clock.txt may ask for a longer gap. */
#define LITCLOCK_MIN_MINUTES 5
#define LITCLOCK_MAX_MINUTES 60
#define LITCLOCK_DEFAULT_MINUTES 15
/* clock.txt may say this instead of a number. Each page then waits
   a fresh length from 1 to 15 minutes. */
#define LITCLOCK_RANDOM (-1)
#define LITCLOCK_WELCOME_MAX 60
#define LITCLOCK_WELCOME_DEFAULT "Welcome to Photo and Qoute Painter :joy: with :heart: by MvK"

int litclock_show_welcome(void);
int litclock_apply_time_file(Time_data *local);
int litclock_read_interval(void);
int litclock_read_line(const char *path, char *buf, int buf_n);
int litclock_store_line(const char *path, const char *line);
int litclock_remove_file(const char *path);
int litclock_style_set(const char *key, const char *value);
void litclock_style_print(void);
int litclock_choose_slot(Time_data now, int button_held);
void litclock_show(Time_data now, int slot, float volts);
void litclock_test(const char *name);
int litclock_show_image(const char *filename);
int litclock_list_images(void);
int litclock_photo_active(Time_data now);  /* 1 inside a picture window */
int litclock_photo_edge(Time_data now);    /* minutes to the next window start or end, -1 if none */
void litclock_arm(Time_data now, int interval_min);

#endif
