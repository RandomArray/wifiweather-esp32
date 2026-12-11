#include "touch.h"

#include <Arduino.h>
#include <SPI.h>

namespace {
constexpr int Select = 33;
constexpr int Interrupt = 36;
SPIClass touchSpi(VSPI);

int readAxis(uint8_t command) {
    touchSpi.transfer(command);
    return touchSpi.transfer16(0) >> 3;
}

int median(int a, int b, int c) {
    return a + b + c - min(a, min(b, c)) - max(a, max(b, c));
}
}

void beginTouch() {
    pinMode(Select, OUTPUT);
    digitalWrite(Select, HIGH);
    pinMode(Interrupt, INPUT);
    touchSpi.begin(25, 39, 32, Select);
}

TouchEvent readTouch(TouchPoint &point) {
    static uint32_t pressedAt = 0;
    static uint32_t releasedAt = 0;
    static uint32_t lastSample = 0;
    static bool pressed = false;
    static TouchPoint lastPoint{};
    const uint32_t now = millis();
    if (digitalRead(Interrupt) == HIGH) {
        if (!releasedAt) releasedAt = now;
        if (now - releasedAt >= 25) {
            pressedAt = 0;
            if (pressed) {
                pressed = false;
                point = lastPoint;
                return TouchEvent::Released;
            }
        }
        return TouchEvent::None;
    }
    releasedAt = 0;
    if (!pressedAt) pressedAt = now;
    if (now - pressedAt < 25 || now - lastSample < 16) return TouchEvent::None;
    lastSample = now;

    touchSpi.beginTransaction(SPISettings(1500000, MSBFIRST, SPI_MODE0));
    digitalWrite(Select, LOW);
    int z1 = readAxis(0xb0);
    int z2 = readAxis(0xc0);
    readAxis(0xd0);  // Let the sampling capacitor settle on initial contact.
    int x[3], y[3];
    for (int i = 0; i < 3; ++i) {
        x[i] = readAxis(0xd0);
        y[i] = readAxis(0x90);
    }
    digitalWrite(Select, HIGH);
    touchSpi.endTransaction();

    int rawX = median(x[0], x[1], x[2]);
    int rawY = median(y[0], y[1], y[2]);
    if (z1 + 4095 - z2 < 350 || rawX < 100 || rawX > 4000 || rawY < 100 || rawY > 4000) return TouchEvent::None;
    for (int i = 0; i < 3; ++i) {
        if (abs(x[i] - rawX) > 160 || abs(y[i] - rawY) > 160) return TouchEvent::None;
    }
    // Convert portrait controller coordinates into LCD rotation 1.
    point.x = constrain(map(rawY, 192, 3650, 0, 319), 0L, 319L);
    point.y = constrain(map(rawX, 235, 3820, 0, 239), 0L, 239L);
    lastPoint = point;
    if (pressed) return TouchEvent::Moved;
    pressed = true;
    return TouchEvent::Pressed;
}
