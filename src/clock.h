#pragma once

#include <stddef.h>
#include <time.h>

constexpr time_t EarliestValidTime = 1704067200;
constexpr double SynodicDays = 29.530588;

time_t observationTime(const char *timestamp);
void formatLocalTime(char *out, size_t size, time_t timestamp, const char *format);
double moonPhase(time_t timestamp);
const char *moonPhaseName(double phase);
time_t nextMoonPhase(time_t timestamp, double phase, double target);
