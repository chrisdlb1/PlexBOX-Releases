// The console's H.264 decoder on the graphics chip (dash.ExtraAVCodecs.xex, through the XDK's xav.lib).
// Adapted from "Xbox 360 GPU Video Decoding", Copyright (C) 2026 HG-ERIK, GPL-3.0-or-later:
// https://github.com/HG-ERIK/Xbox360-GPU-Video-Decoding
#pragma once
#include <xtl.h>

namespace h264 {

// Hands the decoder the next access unit (Annex B) and its timestamp. Return false when there is none yet.
typedef bool (*ReadFn)(BYTE **data, DWORD *length, __int64 *stamp);

// One decoded picture: three linear 8-bit planes in graphics memory.
struct Frame {
	DWORD handle;
	DWORD pitch_y, height_y, pitch_c, height_c;
	DWORD y, u, v;
	DWORD crop_x, crop_y, width, height;
	__int64 stamp;
};

// Extra flags the Direct3D device must be created with.
DWORD DeviceFlags();
bool Init(IDirect3DDevice9 *device, D3DPRESENT_PARAMETERS *present);
bool Open(ReadFn read);
bool Take(Frame &frame);
// Once a frame while the decoder is open: hands back released pictures.
void Pump();
// Around a Present that is not showing video: hides the decoder's queue from the swap, which would otherwise add a
// yield point of its own and upset the count the decoder relies on (the screen froze).
void HideQueue();
void ShowQueue();
void Release(const Frame &frame);
void Close();

} // namespace h264
