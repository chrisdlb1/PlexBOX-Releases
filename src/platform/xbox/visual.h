// The visualisations: each frame is the last one, moved a little, with the sound drawn on top. New drawings in the
// MilkDrop and Geiss manner, not their presets.
#pragma once
#include <xtl.h>

namespace visual {

struct Preset {
	const char *engine, *name; // "MilkDrop" or "Geiss"
	int warp, mode, shape;     // mode 0 keeps colour, 1 maps brightness through a palette
	float decay, hue;
	int palette;
};

const int kPresets = 8;
extern const Preset kList[kPresets];

bool Init(IDirect3DDevice9 *device);
void Set(int preset); // any number: it wraps; crosses over from the one before in two seconds
int Current();
// Fills the screen. `still` holds the picture where it is moving slowly (music paused); dim from 0 to 1.
// Leaves the device's states changed: call ui::Begin() afterwards.
void Draw(float seconds, bool still, float dim);

} // namespace visual
