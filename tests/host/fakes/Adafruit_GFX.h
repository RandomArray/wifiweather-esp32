#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct TextDraw { int x, y; std::string text; };

class Adafruit_GFX {
    int x = 0, y = 0;
public:
    std::vector<TextDraw> labels;
    void setFont() {}
    void setTextSize(unsigned) {}
    void setTextColor(uint16_t) {}
    void setCursor(int left, int top) { x = left; y = top; }
    void print(const char *text) { labels.push_back({x, y, text}); }
    void fillRoundRect(int, int, int, int, int, uint16_t) {}
};
