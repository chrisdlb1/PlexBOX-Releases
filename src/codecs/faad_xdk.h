// Forced into every FAAD2 file: its own lrintf for Windows is x86 assembly, and the XDK's library has none.
#pragma once
#define HAVE_LRINTF 1
static __inline long lrintf(float f) { return (long)f; }
