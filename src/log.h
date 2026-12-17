#pragma once

#include <windows.h>

bool LogEnabled();
void LogInit();
void LogClose();
void LogLine(const wchar_t* fmt, ...);
