#pragma once

#include <stdint.h>

class Adafruit_GFX;

void drawConditionIcon(Adafruit_GFX &display, const char *conditions, int x, int y,
                       uint16_t cloudColor, uint16_t accentColor);
