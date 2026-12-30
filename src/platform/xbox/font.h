// Text sheets made on the console from its own SegoeXbox-Light (flash:) with XUI, the only reader of that font
// format, so that no Microsoft font has to be shipped. From Xbox 360 Speed Tester's font.cpp.
#pragma once
#include <xtl.h>
#include <vector>

namespace font {

struct Face {
	int px;                      // size in screen pixels
	int thicken;                 // the console has the Light weight only: pixels added for the heavier weights
	std::vector<unsigned> codes; // characters, in code order
};

// Fills `out` with one PBF1 sheet per face. False: the console font could not be used.
bool Bake(IDirect3DDevice9 *device, const D3DPRESENT_PARAMETERS &present, const Face *faces, int count,
	std::vector<unsigned char> *out);

} // namespace font
