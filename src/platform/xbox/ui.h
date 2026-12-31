// Drawing for the 1920x1080 screen. Every position and size is a whole pixel; images and glyphs are shown 1:1.
#pragma once
#include <xtl.h>
#include <string>

namespace ui {

enum Font { kRegular24, kRegular28, kSemi30, kSemi36, kSemi48, kSemi64, kBold96, kBold150, kIcons, kFontCount };

// Google Material Icons, by code point.
enum IconCode {
	kIconHome = 0xE88A, kIconMovie = 0xE02C, kIconTv = 0xE333, kIconMusicVideo = 0xE063, kIconSearch = 0xE8B6,
	kIconSettings = 0xE8B8, kIconPlay = 0xE037, kIconReplay = 0xE042, kIconWatched = 0xE86C, kIconUnwatched = 0xE15D,
	kIconPause = 0xE034, kIconPrevious = 0xE045, kIconNext = 0xE044, kIconCaptions = 0xE01C, kIconMore = 0xE5D3, kIconExit = 0xE879,
	kIconPerson = 0xE7FD, kIconServer = 0xE875, kIconSeasons = 0xE04A, kIconHide = 0xE8F5, kIconInfo = 0xE88E,
	kIconShuffle = 0xE043, kIconRepeat = 0xE040, kIconQueue = 0xE03D, kIconVisual = 0xE1B8, kIconAlbum = 0xE019
};

bool Init(IDirect3DDevice9 *device);
void Begin(); // at the start of every frame: sets the states drawing needs
// Nothing is drawn above y until Unclip: for lists that scroll under a header.
// Everything drawn after this is faded to `alpha` and moved by (dx, dy), until Layer(1, 0, 0). Video is not affected.
void Layer(float alpha, int dx, int dy);
void ClipTop(int y);
void Unclip();

void Rect(int x, int y, int w, int h, D3DCOLOR colour, int radius = 0);
void Ring(int x, int y, int w, int h, int radius, int thickness, D3DCOLOR colour); // inside the box
void Glow(int x, int y, int w, int h, int radius, int size, D3DCOLOR colour);      // outside the box
// A solid triangle in the top right corner of a rounded box, following its rounded corner.
void Corner(int x, int y, int w, int h, int radius, int size, D3DCOLOR colour);
void Gradient(int x, int y, int w, int h, D3DCOLOR from, D3DCOLOR to, bool left_to_right);
// The texture at its own size, the middle part cut to w x h if it is larger.
void Image(int x, int y, int w, int h, IDirect3DTexture9 *texture, int radius = 0, D3DCOLOR tint = 0xFFFFFFFF);

// The whole texture stretched over w x h, smoothed and blurred: artwork as a background.
void Blurred(int x, int y, int w, int h, IDirect3DTexture9 *texture, D3DCOLOR tint);

// y is the top of the line. Text is UTF-8; a max_width above zero cuts it off with an ellipsis. Returns its width.
int Text(Font font, int x, int y, D3DCOLOR colour, const std::string &text, int max_width = 0);
int Width(Font font, const std::string &text);
int LineHeight(Font font);
void Cap(bool back, int x, int cy); // the BACK or START picture, 36x30 centred in the 48x48 box from x
int CapMiddle(Font font); // from a line's top down to the middle of its capitals
// The PlexBOX logo at its own size, top left at (x, y). False if its file is missing.
enum LogoKind { kLogoMark, kLogoWordmark, kLogoLarge };
bool Logo(LogoKind kind, int x, int y);
// The console's own picture of a controller button (A, B, X or Y), 40 pixels, centred on (cx, cy). False if its file is
// missing: the caller then draws a plain disc.
bool PadButton(char button, int cx, int cy);
// A 40 pixel icon centred on (cx, cy).
void Icon(int cx, int cy, D3DCOLOR colour, IconCode code);
// The console's own loading spinner, turning, centred on (cx, cy).
void Spinner(int cx, int cy);
// Word-wrapped, at most max_lines, the last one cut off with an ellipsis.
// A decoded picture: brightness at full size and two colour planes at half (BT.709, limited range).
void Video(int x, int y, int w, int h, D3DBaseTexture *luma, D3DBaseTexture *blue, D3DBaseTexture *red, float u0,
	float v0, float u1, float v1, bool smooth = false);

// A subtitle: white with a black edge, centred, its last line ending at `bottom`. It is drawn into a texture when the
// words change, and costs one rectangle a frame after that.
void Caption(const std::string &text, int bottom);

void Paragraph(Font font, int x, int y, int width, int max_lines, int line_step, D3DCOLOR colour,
	const std::string &text);

} // namespace ui
