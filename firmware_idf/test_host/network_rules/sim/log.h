// The record of one run: "<seconds> <kind> <text>" lines, compared and checked by check.py.
#pragma once
#include <stdio.h>
void logOpen(const char* path);
void logClose();
extern "C" void logLine(const char* kind, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
extern "C" void simDebug(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
