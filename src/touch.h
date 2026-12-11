#pragma once

struct TouchPoint {
    int x;
    int y;
};

void beginTouch();
bool readTap(TouchPoint &point);
