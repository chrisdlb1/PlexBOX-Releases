#include <xtl.h>
#include <xgraphics.h>
#include <stdio.h>
#include <vector>

#include "log.h"
#include "screen.h"

namespace {

const UINT kWidth = 1920, kHeight = 1080;

void Put32(BYTE *at, DWORD value) // BMP is little-endian, the console is not
{
	at[0] = static_cast<BYTE>(value);
	at[1] = static_cast<BYTE>(value >> 8);
	at[2] = static_cast<BYTE>(value >> 16);
	at[3] = static_cast<BYTE>(value >> 24);
}

} // namespace

void SaveScreen(IDirect3DDevice9 *device)
{
	IDirect3DTexture9 *copy = 0;
	if (FAILED(device->CreateTexture(kWidth, kHeight, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &copy, 0))) {
		Log("screen: no memory");
		return;
	}
	// A resolve writes the console's tiled layout, so it is untiled into ordinary rows.
	std::vector<DWORD> pixels(kWidth * kHeight);
	D3DLOCKED_RECT locked;
	device->Resolve(D3DRESOLVE_RENDERTARGET0, 0, copy, 0, 0, 0, 0, 1.0f, 0, 0);
	device->BlockUntilIdle();
	if (SUCCEEDED(copy->LockRect(0, &locked, 0, D3DLOCK_READONLY))) {
		XGUntileSurface(&pixels[0], kWidth * 4, 0, locked.pBits, kWidth, kHeight, 0, 4);
		copy->UnlockRect(0);
	}
	copy->Release();

	FILE *file = 0;
	if (fopen_s(&file, DataPath("screen.bmp").c_str(), "wb") != 0 || !file) {
		Log("screen: could not create the file");
		return;
	}
	BYTE header[54] = { 'B', 'M' };
	Put32(header + 2, 54 + kWidth * kHeight * 4);
	Put32(header + 10, 54);
	Put32(header + 14, 40);
	Put32(header + 18, kWidth);
	Put32(header + 22, static_cast<DWORD>(-static_cast<int>(kHeight))); // rows from the top
	header[26] = 1;
	header[28] = 32;
	fwrite(header, 1, sizeof header, file);
	std::vector<BYTE> row(kWidth * 4);
	for (UINT y = 0; y < kHeight; ++y) {
		for (UINT x = 0; x < kWidth; ++x)
			Put32(&row[x * 4], pixels[y * kWidth + x]);
		fwrite(&row[0], 1, row.size(), file);
	}
	fclose(file);
	Log("screen: saved");
}
