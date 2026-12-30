#define NOMINMAX
#include <xtl.h>
#include <xgraphics.h>
#include <xui.h>
#include <d3dx9.h>
#include <stdio.h>
#include <string.h>
#include <algorithm>

#include "font.h"
#include "log.h"

struct KernelString {
	unsigned short length, size;
	char *text;
};
extern "C" long __stdcall ObCreateSymbolicLink(KernelString *link, KernelString *target);

namespace font {
namespace {

const int kWidth = 1920, kHeight = 1080;

void MountFlash()
{
	static char link[] = "\\??\\flash:", target[] = "\\Device\\Flash";
	KernelString l = { sizeof link - 1, sizeof link, link };
	KernelString t = { sizeof target - 1, sizeof target, target };
	ObCreateSymbolicLink(&l, &t);
}

bool Exists(const char *path) { return GetFileAttributesA(path) != static_cast<DWORD>(-1); }

struct Glyph {
	unsigned code;
	int w, h, dx, dy, advance; // advance in pixels
	int x, y;
	std::vector<unsigned char> ink;
};

// The frame just drawn, as coverage (white on black).
bool Read(IDirect3DDevice9 *device, IDirect3DTexture9 *copy, std::vector<DWORD> &pixels)
{
	D3DLOCKED_RECT locked;
	device->Resolve(D3DRESOLVE_RENDERTARGET0, 0, copy, 0, 0, 0, 0, 1.0f, 0, 0);
	device->BlockUntilIdle();
	if (FAILED(copy->LockRect(0, &locked, 0, D3DLOCK_READONLY)))
		return false;
	XGUntileSurface(&pixels[0], kWidth * 4, 0, locked.pBits, kWidth, kHeight, 0, 4);
	copy->UnlockRect(0);
	return true;
}

class Baker {
public:
	Baker(IDirect3DDevice9 *d, HXUIDC c, IDirect3DTexture9 *t) : device(d), dc(c), copy(t), pixels(kWidth * kHeight), white(0)
	{
		XuiCreateSolidBrush(0xFFFFFFFF, &white);
	}

	// Draws `codes` in a grid, a screenful at a time, and cuts out each one's ink.
	bool Draw(HXUIFONT font, int cellw, int cellh, const std::vector<unsigned> &codes, std::vector<Glyph> &glyphs)
	{
		const int pad = cellw / 4, columns = kWidth / cellw, rows = kHeight / cellh, page = columns * rows;
		if (!page)
			return false;
		glyphs.resize(codes.size());
		for (size_t first = 0; first < codes.size(); first += page) {
			const size_t end = std::min(codes.size(), first + page);
			device->Clear(0, 0, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
			XuiRenderBegin(dc, 0xFF000000);
			D3DXMATRIX identity;
			D3DXMatrixIdentity(&identity);
			XuiRenderSetViewTransform(dc, &identity);
			for (size_t i = first; i < end; ++i) {
				const int n = static_cast<int>(i - first);
				const wchar_t text[2] = { static_cast<wchar_t>(codes[i]), 0 };
				D3DXMATRIX place;
				D3DXMatrixTranslation(&place, static_cast<float>(n % columns * cellw + pad),
					static_cast<float>(n / columns * cellh), 0);
				XuiRenderSetTransform(dc, &place);
				XuiSelectFont(dc, font);
				XuiSetColorFactor(dc, 0xFFFFFFFF);
				XuiSelectBrush(dc, white);
				XUIRect box(0, 0, static_cast<float>(cellw - pad), static_cast<float>(cellh));
				XuiDrawText(dc, text, XUI_FONT_STYLE_NORMAL | XUI_FONT_STYLE_SINGLE_LINE | XUI_FONT_STYLE_NO_WORDWRAP, 0,
					&box);
			}
			XuiRenderEnd(dc);
			if (!Read(device, copy, pixels))
				return false;
			for (size_t i = first; i < end; ++i) {
				const int n = static_cast<int>(i - first), cx = n % columns * cellw, cy = n / columns * cellh;
				int l = cellw, t = cellh, r = -1, b = -1;
				for (int y = 0; y < cellh; ++y)
					for (int x = 0; x < cellw; ++x)
						if (((pixels[(cy + y) * kWidth + cx + x] >> 8) & 255) > 6) {
							l = std::min(l, x); r = std::max(r, x);
							t = std::min(t, y); b = std::max(b, y);
						}
				Glyph &g = glyphs[i];
				g.code = codes[i];
				g.w = r < 0 ? 0 : r - l + 1;
				g.h = r < 0 ? 0 : b - t + 1;
				g.dx = r < 0 ? 0 : l - pad;
				g.dy = r < 0 ? 0 : t;
				g.ink.resize(g.w * g.h);
				for (int y = 0; y < g.h; ++y)
					for (int x = 0; x < g.w; ++x)
						g.ink[y * g.w + x] = static_cast<unsigned char>(pixels[(cy + t + y) * kWidth + cx + l + x] >> 8);
			}
		}
		return true;
	}

private:
	IDirect3DDevice9 *device;
	HXUIDC dc;
	IDirect3DTexture9 *copy;
	std::vector<DWORD> pixels;
	HXUIBRUSH white;
};

float Width(HXUIFONT font, const std::wstring &text)
{
	XUIRect box(0, 0, 8000, 1000);
	XuiMeasureText(font, text.c_str(), -1, XUI_FONT_STYLE_SINGLE_LINE | XUI_FONT_STYLE_NO_WORDWRAP, 0, &box);
	return box.GetWidth();
}

void Put16(std::vector<unsigned char> &out, int value)
{
	out.push_back(static_cast<unsigned char>(value >> 8));
	out.push_back(static_cast<unsigned char>(value));
}

void Sheet(std::vector<Glyph> &glyphs, int line, std::vector<unsigned char> &out)
{
	int area = 0, width = 256, x = 0, y = 0, row = 0;
	for (size_t i = 0; i < glyphs.size(); ++i)
		area += (glyphs[i].w + 1) * (glyphs[i].h + 1);
	while (width * width < area * 13 / 10)
		width *= 2;
	for (size_t i = 0; i < glyphs.size(); ++i) {
		Glyph &g = glyphs[i];
		if (x + g.w + 1 > width) {
			x = 0;
			y += row + 1;
			row = 0;
		}
		g.x = x;
		g.y = y;
		x += g.w + 1;
		row = std::max(row, g.h);
	}
	const int height = (y + row + 32) / 32 * 32;
	out.clear();
	out.push_back('P'); out.push_back('B'); out.push_back('F'); out.push_back('1');
	Put16(out, line);
	Put16(out, width);
	Put16(out, height);
	Put16(out, static_cast<int>(glyphs.size()));
	for (size_t i = 0; i < glyphs.size(); ++i) {
		const Glyph &g = glyphs[i];
		Put16(out, g.code); Put16(out, g.x); Put16(out, g.y); Put16(out, g.w); Put16(out, g.h);
		Put16(out, g.dx); Put16(out, g.dy); Put16(out, g.advance);
	}
	const size_t start = out.size();
	out.resize(start + static_cast<size_t>(width) * height, 0);
	for (size_t i = 0; i < glyphs.size(); ++i)
		for (int r = 0; r < glyphs[i].h; ++r)
			memcpy(&out[start + (glyphs[i].y + r) * width + glyphs[i].x], &glyphs[i].ink[r * glyphs[i].w], glyphs[i].w);
}

// Spreads the ink `by` pixels sideways and a little less downwards (Segoe's upright strokes are the heavier ones).
void Thicken(Glyph &g, int by)
{
	g.advance += by / 2; // Segoe's heavier weights are only slightly wider
	if (!g.w)
		return;
	const int down = by * 3 / 4, w = g.w + by, h = g.h + down;
	std::vector<unsigned char> wide(w * h, 0);
	for (int y = 0; y < g.h; ++y)
		for (int x = 0; x < g.w; ++x)
			for (int j = 0; j <= down; ++j)
				for (int i = 0; i <= by; ++i) {
					unsigned char &to = wide[(y + j) * w + x + i];
					to = std::max(to, g.ink[y * g.w + x]);
				}
	g.w = w;
	g.h = h;
	g.dy -= down / 2;
	g.ink.swap(wide);
}

bool BakeAll(Baker &baker, const Face *faces, int count, std::vector<unsigned char> *out)
{
	// XUI's sizes are its own: draw an H at a known size to learn what a size means in pixels.
	HXUIFONT probe = 0;
	const HRESULT made = XuiCreateFont(L"xbox", 100, XUI_FONT_STYLE_NORMAL, 0, &probe);
	if (FAILED(made) || !probe) {
		Log("font: create %08lX", made);
		return false;
	}
	std::vector<Glyph> h;
	bool drawn = false;
	for (int attempt = 0; attempt < 10 && !(drawn && h[0].h >= 20); ++attempt) // a first frame can come out empty
		drawn = baker.Draw(probe, 320, 320, std::vector<unsigned>(1, 'H'), h);
	XuiReleaseFont(probe);
	if (!drawn || h[0].h < 20) {
		Log("font: nothing was drawn");
		return false;
	}
	const float per_point = h[0].h / 100.0f;

	for (int f = 0; f < count; ++f) {
		const std::vector<unsigned> &codes = faces[f].codes;
		std::vector<unsigned> shown = codes; // stand-ins for the characters the console font does not have
		for (size_t i = 0; i < shown.size(); ++i)
			shown[i] = shown[i] == 0x25CF ? 0x2022 : shown[i] == 0x266A || shown[i] == 0x266B ? '#' : shown[i];
		// capitals as tall as Segoe's, 0.7 of the size asked for
		HXUIFONT font = 0;
		if (FAILED(XuiCreateFont(L"xbox", faces[f].px * 0.7f / per_point, XUI_FONT_STYLE_NORMAL, 0, &font)) || !font)
			return false;
		XUIFontMetrics metrics;
		XuiGetFontMetrics(font, &metrics);
		const int drawn_line = static_cast<int>(metrics.fLineHeight + 0.5f);
		const int line = (faces[f].px * 5 + 3) / 4;
		std::vector<Glyph> glyphs;
		if (!baker.Draw(font, faces[f].px * 3 / 2 + 8, drawn_line + faces[f].px / 4 + 4, shown, glyphs)) {
			XuiReleaseFont(font);
			return false;
		}
		std::vector<Glyph> capital;
		if (!baker.Draw(font, faces[f].px * 3 / 2 + 8, drawn_line + faces[f].px / 4 + 4, std::vector<unsigned>(1, 'H'),
				capital)) {
			XuiReleaseFont(font);
			return false;
		}
		const int shift = static_cast<int>(faces[f].px * 0.379f + 0.5f) - capital[0].dy; // Segoe UI's capital top
		const float bars = Width(font, L"||");
		for (size_t i = 0; i < glyphs.size(); ++i) {
			const std::wstring many = L"|" + std::wstring(16, static_cast<wchar_t>(glyphs[i].code)) + L"|";
			glyphs[i].advance = static_cast<int>(std::max(0.0f, Width(font, many) - bars) / 16 + 0.5f);
			if (glyphs[i].w)
				glyphs[i].dy += shift;
			if (faces[f].thicken)
				Thicken(glyphs[i], faces[f].thicken);
			glyphs[i].code = codes[i];
		}
		XuiReleaseFont(font);
		Sheet(glyphs, line, out[f]);
	}
	return true;
}

} // namespace

bool Bake(IDirect3DDevice9 *device, const D3DPRESENT_PARAMETERS &present, const Face *faces, int count,
	std::vector<unsigned char> *out)
{
	// The console's own copy; a copy beside the program only stands in for it in the emulator, which has no flash.
	MountFlash();
	const wchar_t *locator = 0;
	if (Exists("flash:\\SegoeXbox-Light.xtt"))
		locator = L"file://flash:/SegoeXbox-Light.xtt";
	else if (Exists("game:\\SegoeXbox-Light.xtt"))
		locator = L"file://game:/SegoeXbox-Light.xtt";
	if (!locator) {
		Log("font: the console font is not there");
		return false;
	}
	D3DPRESENT_PARAMETERS copy_of = present;
	HXUIDC dc = 0;
	HRESULT started = XuiRenderInitShared(device, &copy_of, XuiD3DXTextureLoader);
	if (SUCCEEDED(started))
		started = XuiRenderCreateDC(&dc);
	XUIInitParams params = { 0 };
	XUI_INIT_PARAMS(params);
	if (SUCCEEDED(started))
		started = XuiInit(&params); // the font renderer comes with XUI's runtime
	if (FAILED(started)) {
		Log("font: XUI did not start (%08lX)", started);
		return false;
	}
	TypefaceDescriptor face = { 0 };
	face.szTypeface = L"xbox";
	face.szLocator = locator;
	IDirect3DTexture9 *copy = 0;
	const HRESULT registered = XuiRegisterTypeface(&face, TRUE);
	bool ok = SUCCEEDED(registered) &&
		SUCCEEDED(device->CreateTexture(kWidth, kHeight, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &copy, 0));
	if (ok) {
		Baker baker(device, dc, copy);
		ok = BakeAll(baker, faces, count, out);
		copy->Release();
	}
	XuiUninit();
	XuiRenderDestroyDC(dc);
	XuiRenderUninit();
	Log(ok ? "font: sheets made from the console's SegoeXbox-Light" : "font: could not use the console font");
	return ok;
}

} // namespace font
