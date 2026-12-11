#pragma once

#include "weather.h"

void beginDisplay();
void drawDisplay(const char *station, const Weather *weather, const char *status, bool ready);
void beginScreenshot();
bool streamScreenshot();
