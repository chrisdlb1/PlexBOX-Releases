// Artwork, fetched at the size it is drawn and kept as textures.
#pragma once
#include <xtl.h>
#include <string>

#include "plex.h"

namespace pictures {

void Init(IDirect3DDevice9 *device, plex::Api *apis); // apis: one per worker
// The texture if it has arrived, else 0 (and it is asked for). path: a server picture, or a full https:// address.
// tint: if given, gets a colour that fades the picture in during its first moments.
IDirect3DTexture9 *Get(const std::string &base, const std::string &token, const std::string &path, int width,
	int height, D3DCOLOR *tint = 0);
void NextFrame();
// Lets everything go (other server or profile).
void Clear();

} // namespace pictures
