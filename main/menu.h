// Main menu header
#pragma once

#include "lvgl.h"

void menu_start(void);

/* Update the home screen time display.
 * @param datetime  "yyyy/MM/dd,HH:mm:ss" or similar — parsed loosely */
void menu_set_time(const char *datetime);

/* Update the home screen weather display.
 * @param raw  "City|HH:mm|<temp>|..." from +WEATHER URC, or free-form */
void menu_set_weather(const char *raw);
