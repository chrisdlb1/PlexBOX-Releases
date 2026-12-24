// The app's log: a file beside the XEX, and each line also as a UDP datagram to the PC named in net_log.txt.
#pragma once
#include <string>

// Where the app keeps what it writes (settings, log, cache, pictures). Beside the XEX when that can be written; a
// package on the stock dashboard is read-only, so then a folder on the hard drive. name may include a folder.
std::string DataPath(const char *name);
void LogOpen();
void Log(const char *format, ...);
void LogClose();

// What the drawing thread is doing, for the watchdog to report if it stops.
extern const char *volatile g_stage;
