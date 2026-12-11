#pragma once

#include <stddef.h>
#include <time.h>

constexpr time_t EarliestValidTime = 1704067200;
constexpr double SynodicDays = 29.530588;

time_t observationTime(const char *timestamp);
// Applies the board-wide clock format: in 24-hour mode %I becomes %H and %p (with its leading space) is dropped.
void setClock24Hour(bool enabled);
bool clock24Hour();
bool clockFormat(const char *format, bool hours24, char *out, size_t size);
void formatLocalTime(char *out, size_t size, time_t timestamp, const char *format);
double moonPhase(time_t timestamp);
const char *moonPhaseName(double phase);
time_t nextMoonPhase(time_t timestamp, double phase, double target);
