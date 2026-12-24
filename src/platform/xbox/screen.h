// Screenshots of the app's own picture, for testing from the PC.
#pragma once
#include <xtl.h>

// Saves the 1920x1080 frame just drawn as game:\screen.bmp. Call before Present.
void SaveScreen(IDirect3DDevice9 *device);
