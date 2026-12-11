#pragma once

struct TouchPoint {
    int x;
    int y;
};

enum class TouchEvent { None, Pressed, Moved, Released };

void beginTouch();
TouchEvent readTouch(TouchPoint &point);
