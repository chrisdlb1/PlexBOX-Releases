#include <xtl.h>
#include <d3dx9.h>
#include <xgraphics.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <vector>

#include "log.h"
#include "ui.h"

namespace {

const char kShaders[] =
	"struct V { float4 position : POSITION; float2 uv : TEXCOORD0; float2 local : TEXCOORD1; };\n"
	"V vs(float2 pixel : POSITION, float2 uv : TEXCOORD0, float2 local : TEXCOORD1) {\n"
	"  V v; v.position = float4(pixel.x / 960 - 1, 1 - pixel.y / 540, 0, 1); v.uv = uv; v.local = local; return v; }\n"
	"float4 colour : register(c0); float4 shape : register(c1); float4 colour2 : register(c2);\n"
	"sampler image : register(s0);\n"
	// distance to the edge of a rounded box centred on local's origin; shape = half width, half height, radius, extra
	"float box(float2 p) { float2 q = abs(p) - shape.xy + shape.z;\n"
	"  return length(max(q, 0)) + min(max(q.x, q.y), 0) - shape.z; }\n"
	"float4 ps_box(float2 local : TEXCOORD1) : COLOR0 {\n"
	"  return float4(colour.rgb, colour.a * saturate(0.5 - box(local))); }\n"
	"float4 ps_ring(float2 local : TEXCOORD1) : COLOR0 { float d = box(local);\n"
	"  return float4(colour.rgb, colour.a * saturate(0.5 - d) * saturate(0.5 + d + shape.w)); }\n"
	"float4 ps_glow(float2 local : TEXCOORD1) : COLOR0 { float d = box(local);\n"
	"  float f = saturate(1 - d / shape.w); return float4(colour.rgb, colour.a * f * f * saturate(d + 0.5)); }\n"
	"float4 ps_gradient(float2 uv : TEXCOORD0) : COLOR0 { return lerp(colour, colour2, uv.x); }\n"
	"float4 ps_image(float2 uv : TEXCOORD0, float2 local : TEXCOORD1) : COLOR0 {\n"
	"  float4 t = tex2D(image, uv); return float4(t.rgb * colour.rgb, colour.a * saturate(0.5 - box(local))); }\n"
	"float4 ps_sprite(float2 uv : TEXCOORD0) : COLOR0 { return tex2D(image, uv) * colour; }\n"
	"sampler blue : register(s1); sampler red : register(s2);\n"
	"float4 ps_video(float2 uv : TEXCOORD0) : COLOR0 {\n"
	"  float l = 1.164384 * (tex2D(image, uv).r - 16.0 / 255);\n"
	"  float cb = tex2D(blue, uv).r - 128.0 / 255, cr = tex2D(red, uv).r - 128.0 / 255;\n"
	"  return float4(l + 1.792741 * cr, l - 0.213249 * cb - 0.532909 * cr, l + 2.112402 * cb, 1); }\n"
	"float4 ps_blur(float2 uv : TEXCOORD0) : COLOR0 { float3 sum = 0;\n"
	"  for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x)\n"
	"    sum += tex2D(image, uv + (float2(x, y) - 1.5) * 0.045).rgb;\n"
	"  return float4(sum / 16 * colour.rgb, colour.a); }\n"
	"float4 ps_flag(float2 local : TEXCOORD1) : COLOR0 {\n"
	"  float d = ((shape.x - local.x) + (local.y + shape.y) - shape.w) * 0.7071;\n"
	"  return float4(colour.rgb, colour.a * saturate(0.5 - box(local)) * saturate(0.5 - d)); }\n"
	"float4 ps_glyph(float2 uv : TEXCOORD0) : COLOR0 { return float4(colour.rgb, colour.a * tex2D(image, uv).a); }\n";

enum Shader { kBox, kRing, kGlow, kGradient, kImage, kGlyph, kSprite, kVideo, kFlag, kBlur, kShaderCount };
const char *const kShaderNames[kShaderCount] = { "ps_box", "ps_ring", "ps_glow", "ps_gradient", "ps_image", "ps_glyph", "ps_sprite", "ps_video", "ps_flag", "ps_blur" };

struct Vertex {
	float x, y, u, v, lx, ly;
};

struct Glyph {
	unsigned short code, x, y, w, h;
	short dx, dy, advance;
};

struct Face {
	int line, sheet_w, sheet_h;
	std::vector<Glyph> glyphs;
	std::vector<unsigned char> sheet; // kept for drawing subtitles
	IDirect3DTexture9 *texture;
};

IDirect3DDevice9 *g_device;
IDirect3DVertexDeclaration9 *g_declaration;
IDirect3DVertexShader9 *g_vertex_shader;
IDirect3DPixelShader9 *g_pixel_shaders[kShaderCount];
Face g_faces[ui::kFontCount];
std::vector<Vertex> g_run;
float g_alpha = 1.0f;
int g_dx, g_dy;
IDirect3DTexture9 *g_ring; // the system's loading ring, or 0
IDirect3DTexture9 *g_cap[2]; // the BACK and START pictures, or 0
IDirect3DTexture9 *g_pad[4]; // the A, B, X and Y button pictures, or 0
IDirect3DTexture9 *g_logo[3]; // the X mark, the side bar's wordmark and the sign-in screens' larger one, or 0

// The console's own spinner is loadingRing.png in the shared resources of the running system module. It is read from
// there each time, so none of Microsoft's artwork is part of this app.
void LoadRing()
{
	const HMODULE xam = GetModuleHandleA("xam.xex");
	void *data = 0;
	DWORD size = 0;
	if (!xam || !XGetModuleSection(xam, "shrdres", &data, &size) || size < 32 || memcmp(data, "XUIZ", 4) != 0) {
		Log("ui: no system artwork");
		return;
	}
	const unsigned char *bytes = static_cast<const unsigned char *>(data);
	// the header is 22 bytes; the offset at 16 and each entry's own offset count from after it
	const DWORD base = 22 + *reinterpret_cast<const DWORD *>(bytes + 16);
	static const char name[] = "loadingRing.png";
	const DWORD length = sizeof name - 1;
	// each entry: length of the picture (4 bytes), where it is (4), length of the name (1), the name
	for (DWORD at = 32; at + length <= size && at < base + 64; ++at) {
		if (memcmp(bytes + at, name, length) != 0 || bytes[at - 1] != length)
			continue;
		DWORD entry[2];
		memcpy(entry, bytes + at - 9, 8);
		if (base + entry[1] + entry[0] > size)
			break;
		const std::vector<unsigned char> png(bytes + base + entry[1], bytes + base + entry[1] + entry[0]);
		const HRESULT result = D3DXCreateTextureFromFileInMemoryEx(g_device, &png[0], entry[0], D3DX_DEFAULT_NONPOW2,
			D3DX_DEFAULT_NONPOW2, 1, 0, D3DFMT_LIN_A8R8G8B8, D3DPOOL_DEFAULT, D3DX_FILTER_NONE, D3DX_FILTER_NONE, 0, 0, 0,
			&g_ring);
		Log("ui: system spinner, %u bytes, 0x%08X", static_cast<unsigned>(entry[0]), static_cast<unsigned>(result));
		return;
	}
	Log("ui: system spinner not found");
}

// A picture file from the app's folder as a texture of its own size, or 0.
IDirect3DTexture9 *LoadPicture(const char *path)
{
	FILE *file = 0;
	if (fopen_s(&file, path, "rb") != 0 || !file)
		return 0;
	std::vector<unsigned char> png(1 << 16);
	png.resize(fread(&png[0], 1, png.size(), file));
	fclose(file);
	IDirect3DTexture9 *texture = 0;
	if (png.empty() || FAILED(D3DXCreateTextureFromFileInMemoryEx(g_device, &png[0], static_cast<UINT>(png.size()),
			D3DX_DEFAULT_NONPOW2, D3DX_DEFAULT_NONPOW2, 1, 0, D3DFMT_LIN_A8R8G8B8, D3DPOOL_DEFAULT, D3DX_FILTER_NONE,
			D3DX_FILTER_NONE, 0, 0, 0, &texture))) {
		Log("ui: %s not loaded", path);
		return 0;
	}
	return texture;
}

bool LoadFace(Face &face, const char *name)
{
	char path[64];
	sprintf_s(path, "game:\\fonts\\%s.fnt", name);
	FILE *file = 0;
	if (fopen_s(&file, path, "rb") != 0 || !file)
		return false;
	// The file is big-endian, as the console is.
	char magic[4];
	unsigned short head[4];
	bool ok = fread(magic, 1, 4, file) == 4 && memcmp(magic, "PBF1", 4) == 0 && fread(head, 2, 4, file) == 4;
	std::vector<unsigned char> sheet;
	if (ok) {
		face.line = head[0];
		face.sheet_w = head[1];
		face.sheet_h = head[2];
		face.glyphs.resize(head[3]);
		sheet.resize(face.sheet_w * face.sheet_h);
		ok = fread(&face.glyphs[0], sizeof(Glyph), head[3], file) == head[3] &&
			fread(&sheet[0], 1, sheet.size(), file) == sheet.size();
	}
	fclose(file);
	if (!ok || FAILED(g_device->CreateTexture(face.sheet_w, face.sheet_h, 1, 0, D3DFMT_LIN_A8, D3DPOOL_DEFAULT,
			&face.texture, 0)))
		return false;
	D3DLOCKED_RECT locked;
	face.texture->LockRect(0, &locked, 0, 0);
	for (int y = 0; y < face.sheet_h; ++y)
		memcpy(static_cast<unsigned char *>(locked.pBits) + y * locked.Pitch, &sheet[y * face.sheet_w], face.sheet_w);
	face.texture->UnlockRect(0);
	face.sheet.swap(sheet);
	return true;
}

const Glyph &Find(const Face &face, unsigned code);

// How much of the glyph's ink is at (x, y), in its own pixels from its top left corner.
float Ink(const Face &face, const Glyph &g, float x, float y)
{
	if (x < 0 || y < 0 || x >= g.w || y >= g.h)
		return 0;
	return face.sheet[(g.y + static_cast<int>(y)) * face.sheet_w + g.x + static_cast<int>(x)] / 255.0f;
}

// A button hint of our own, 48x48: the circle and the letter in the colours of the console's own hints, fitted to
// Legend_A/B/X/Y as in tools/make_buttons.py (in 32x32 units: centre 16.25, 16.375, radius 11.7, letter 12.5 tall),
// the letter's ink box in the middle of the circle, and a hard 1 px shadow above and to the left in a darker shade
// of the circle.
IDirect3DTexture9 *MakeButton(char letter, D3DCOLOR colour)
{
	const int size = 48, across = 8; // samples across a pixel
	const float unit = size / 32.0f;
	const float cx = 16.25f * unit, cy = 16.375f * unit, radius = 11.7f * unit, tall = 12.5f * unit; // the letter's height
	const Face &face = g_faces[ui::kBold150];
	const Glyph &g = Find(face, letter);
	IDirect3DTexture9 *texture = 0;
	if (!g.h || FAILED(g_device->CreateTexture(size, size, 1, 0, D3DFMT_LIN_A8R8G8B8, D3DPOOL_DEFAULT, &texture, 0)))
		return 0;
	const float scale = tall / g.h, left = cx - g.w * scale / 2, top = cy - tall / 2;
	const float base[3] = { static_cast<float>((colour >> 16) & 255), static_cast<float>((colour >> 8) & 255),
		static_cast<float>(colour & 255) };
	D3DLOCKED_RECT locked;
	texture->LockRect(0, &locked, 0, 0);
	for (int y = 0; y < size; ++y) {
		DWORD *row = reinterpret_cast<DWORD *>(static_cast<unsigned char *>(locked.pBits) + y * locked.Pitch);
		for (int x = 0; x < size; ++x) {
			float sum[3] = { 0, 0, 0 };
			int inside = 0;
			for (int j = 0; j < across; ++j)
				for (int i = 0; i < across; ++i) {
					const float px = x + (i + 0.5f) / across, py = y + (j + 0.5f) / across;
					const float dx = px - cx, dy = py - cy;
					if (dx * dx + dy * dy > radius * radius)
						continue;
					++inside;
					const float white = Ink(face, g, (px - left) / scale, (py - top) / scale);
					const float shade = Ink(face, g, (px + 1 - left) / scale, (py + 1 - top) / scale);
					for (int c = 0; c < 3; ++c) {
						const float under = base[c] * (1 - 0.45f * shade);
						sum[c] += under + (245 - under) * white;
					}
				}
			// clear pixels keep the circle's colour, so that filtering leaves no dark fringe
			DWORD pixel = (inside * 255 / (across * across)) << 24;
			for (int c = 0; c < 3; ++c)
				pixel |= static_cast<DWORD>((inside ? sum[c] / inside : base[c]) + 0.5f) << (16 - 8 * c);
			row[x] = pixel;
		}
	}
	texture->UnlockRect(0);
	return texture;
}

// The BACK and START hints, shaped like the console's own: a white pill, 36x30, with a dark triangle pointing left or
// right. That is the pill's ink inside the 48x48 hint picture box, centred in it (see Cap).
IDirect3DTexture9 *MakeCap(bool left)
{
	const int wide = 36, tall = 30, across = 8;
	IDirect3DTexture9 *texture = 0;
	if (FAILED(g_device->CreateTexture(wide, tall, 1, 0, D3DFMT_LIN_A8R8G8B8, D3DPOOL_DEFAULT, &texture, 0)))
		return 0;
	D3DLOCKED_RECT locked;
	texture->LockRect(0, &locked, 0, 0);
	for (int y = 0; y < tall; ++y) {
		DWORD *row = reinterpret_cast<DWORD *>(static_cast<unsigned char *>(locked.pBits) + y * locked.Pitch);
		for (int x = 0; x < wide; ++x) {
			int inside = 0, dark = 0;
			for (int j = 0; j < across; ++j)
				for (int i = 0; i < across; ++i) {
					const float px = x + (i + 0.5f) / across - wide / 2.0f, py = y + (j + 0.5f) / across - tall / 2.0f;
					const float side = (wide - tall) / 2.0f; // half of the straight part between the round ends
					const float dx = fabsf(px) > side ? fabsf(px) - side : 0;
					if (dx * dx + py * py > tall * tall / 4.0f)
						continue;
					++inside;
					const float along = (left ? px : -px) + 9.0f; // from the triangle's tip
					if (along >= 0 && along <= 15 && fabsf(py) <= along * 8.625f / 15)
						++dark;
				}
			DWORD pixel = (inside * 255 / (across * across)) << 24;
			for (int at = 0; at <= 16; at += 8) {
				const int white = 0xF5, ink = (0x17191F >> at) & 255;
				pixel |= (inside ? (dark * ink + (inside - dark) * white + inside / 2) / inside : white) << at;
			}
			row[x] = pixel;
		}
	}
	texture->UnlockRect(0);
	return texture;
}

// The A, B, X and Y hints: pictures beside the program if it has them, else our own.
void LoadPad()
{
	g_cap[0] = MakeCap(true);
	g_cap[1] = MakeCap(false);
	const char letters[4] = { 'a', 'b', 'x', 'y' };
	const D3DCOLOR colours[4] = { 0xFF6CB733, 0xFFB73333, 0xFF2369A0, 0xFFE8A602 }; // sampled from Legend_A/B/X/Y
	for (int i = 0; i < 4; ++i) {
		char path[64];
		sprintf_s(path, "game:\\buttons\\%c.png", letters[i]);
		g_pad[i] = LoadPicture(path);
		if (!g_pad[i])
			g_pad[i] = MakeButton(static_cast<char>(toupper(letters[i])), colours[i]);
	}
}

const Glyph &Find(const Face &face, unsigned code)
{
	size_t low = 0, high = face.glyphs.size();
	while (low < high) { // the glyphs are in code order
		const size_t middle = (low + high) / 2;
		if (face.glyphs[middle].code < code)
			low = middle + 1;
		else
			high = middle;
	}
	if (low < face.glyphs.size() && face.glyphs[low].code == code)
		return face.glyphs[low];
	return face.glyphs[0]; // the space
}

unsigned NextCode(const char *&at)
{
	const unsigned char first = static_cast<unsigned char>(*at++);
	int more = first >= 0xF0 ? 3 : first >= 0xE0 ? 2 : first >= 0xC0 ? 1 : 0;
	unsigned code = more == 0 ? first : first & (0x3F >> more);
	while (more-- > 0 && (*at & 0xC0) == 0x80)
		code = (code << 6) | (*at++ & 0x3F);
	return code;
}

void Constant(int reg, D3DCOLOR colour)
{
	const float c[4] = { ((colour >> 16) & 255) / 255.0f, ((colour >> 8) & 255) / 255.0f, (colour & 255) / 255.0f,
		(colour >> 24) / 255.0f * g_alpha };
	g_device->SetPixelShaderConstantF(reg, c, 1);
}

// A quad covering the box grown by `grow`, with local coordinates from the box's centre and uv across the quad.
void Quad(Shader shader, int x, int y, int w, int h, int grow, int radius, float extra, float u0, float v0, float u1,
	float v1)
{
	const float shape[4] = { w * 0.5f, h * 0.5f, static_cast<float>(radius), extra };
	x += g_dx;
	y += g_dy;
	g_device->SetPixelShader(g_pixel_shaders[shader]);
	g_device->SetPixelShaderConstantF(1, shape, 1);
	const float left = static_cast<float>(x - grow), right = static_cast<float>(x + w + grow);
	const float top = static_cast<float>(y - grow), bottom = static_cast<float>(y + h + grow);
	const float lx = w * 0.5f + grow, ly = h * 0.5f + grow;
	const Vertex v[4] = { { left, top, u0, v0, -lx, -ly }, { right, top, u1, v0, lx, -ly },
		{ right, bottom, u1, v1, lx, ly }, { left, bottom, u0, v1, -lx, ly } };
	g_device->DrawPrimitiveUP(D3DPT_QUADLIST, 1, v, sizeof(Vertex));
}

const int kCaptionW = 1664, kCaptionH = 384, kEdge = 3, kCaptionLines = 6;
IDirect3DTexture9 *g_captions[3]; // in turn, so the one the graphics chip may still be reading is left alone
int g_caption, g_caption_w, g_caption_h;
std::string g_caption_text;

// Words onto lines no wider than the texture.
std::vector<std::string> Wrap(const std::string &text, int width)
{
	std::vector<std::string> lines;
	size_t at = 0;
	while (at < text.size() && static_cast<int>(lines.size()) < kCaptionLines) {
		size_t end = text.find('\n', at);
		if (end == std::string::npos)
			end = text.size();
		size_t fit = end;
		while (ui::Width(ui::kSemi48, text.substr(at, fit - at)) > width) {
			const size_t space = text.rfind(' ', fit - 1);
			if (space == std::string::npos || space <= at)
				break;
			fit = space;
		}
		lines.push_back(text.substr(at, fit - at));
		at = fit < text.size() ? fit + 1 : fit;
	}
	return lines;
}

// Builds the picture of a subtitle: each letter, and under it the same letter spread outwards in black.
void Compose(const std::string &text)
{
	const DWORD began = GetTickCount();
	const Face &face = g_faces[ui::kSemi48];
	const std::vector<std::string> lines = Wrap(text, 1500);
	int widest = 0;
	for (size_t i = 0; i < lines.size(); ++i) {
		const int w = ui::Width(ui::kSemi48, lines[i]);
		widest = w > widest ? w : widest;
	}
	const int w = widest + 2 * kEdge + 8 < kCaptionW ? widest + 2 * kEdge + 8 : kCaptionW;
	int h = static_cast<int>(lines.size()) * face.line + 2 * kEdge;
	h = h < kCaptionH ? h : kCaptionH;
	std::vector<unsigned char> fill(w * h), edge(w * h);
	for (size_t i = 0; i < lines.size(); ++i) {
		int pen = (w - ui::Width(ui::kSemi48, lines[i])) / 2;
		const int top = kEdge + static_cast<int>(i) * face.line;
		for (const char *at = lines[i].c_str(); *at;) {
			const Glyph &g = Find(face, NextCode(at));
			for (int gy = 0; gy < g.h; ++gy)
				for (int gx = 0; gx < g.w; ++gx) {
					const unsigned char a = face.sheet[(g.y + gy) * face.sheet_w + g.x + gx];
					const int x = pen + g.dx + gx, y = top + g.dy + gy;
					if (!a || x < 0 || x >= w || y < 0 || y >= h)
						continue;
					if (a > fill[y * w + x])
						fill[y * w + x] = a;
					for (int dy = -kEdge; dy <= kEdge; ++dy)
						for (int dx = -kEdge; dx <= kEdge; ++dx)
							if (dx * dx + dy * dy <= kEdge * kEdge + 1 && x + dx >= 0 && x + dx < w && y + dy >= 0 &&
								y + dy < h && a > edge[(y + dy) * w + x + dx])
								edge[(y + dy) * w + x + dx] = a;
				}
			pen += g.advance;
		}
	}
	g_caption = (g_caption + 1) % 3;
	D3DLOCKED_RECT locked;
	g_captions[g_caption]->LockRect(0, &locked, 0, 0);
	std::vector<DWORD> row(w);
	for (int y = 0; y < h; ++y) {
		for (int x = 0; x < w; ++x) { // white over black, as one colour with its opacity
			const unsigned white = fill[y * w + x], black = edge[y * w + x];
			const unsigned alpha = white + black * (255 - white) / 255;
			const unsigned shade = alpha ? white * 255 / alpha : 0;
			row[x] = alpha << 24 | shade * 0x010101;
		}
		memcpy(static_cast<unsigned char *>(locked.pBits) + y * locked.Pitch, &row[0], w * sizeof(DWORD));
	}
	g_captions[g_caption]->UnlockRect(0);
	g_caption_w = w;
	g_caption_h = h;
	Log("ui: subtitle %dx%d prepared in %u ms", w, h, static_cast<unsigned>(GetTickCount() - began));
}

} // namespace

namespace ui {

bool Init(IDirect3DDevice9 *device)
{
	g_device = device;
	const D3DVERTEXELEMENT9 elements[] = {
		{ 0, 0, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
		{ 0, 8, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0 },
		{ 0, 16, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 1 },
		D3DDECL_END()
	};
	if (FAILED(device->CreateVertexDeclaration(elements, &g_declaration)))
		return false;
	ID3DXBuffer *code = 0;
	if (FAILED(D3DXCompileShader(kShaders, sizeof kShaders - 1, 0, 0, "vs", "vs_3_0", 0, &code, 0, 0)))
		return false;
	device->CreateVertexShader(static_cast<const DWORD *>(code->GetBufferPointer()), &g_vertex_shader);
	code->Release();
	for (int i = 0; i < kShaderCount; ++i) {
		if (FAILED(D3DXCompileShader(kShaders, sizeof kShaders - 1, 0, 0, kShaderNames[i], "ps_3_0", 0, &code, 0, 0)))
			return false;
		device->CreatePixelShader(static_cast<const DWORD *>(code->GetBufferPointer()), &g_pixel_shaders[i]);
		code->Release();
	}
	const char *const names[kFontCount] = { "regular24", "regular28", "semi30", "semi36", "semi48", "semi64", "bold96", "bold150",
		"icons40" };
	for (int i = 0; i < kFontCount; ++i) {
		if (!LoadFace(g_faces[i], names[i])) {
			Log("ui: font %s missing or unreadable", names[i]);
			return false;
		}
	}
	for (int i = 0; i < 3; ++i)
		if (FAILED(device->CreateTexture(kCaptionW, kCaptionH, 1, 0, D3DFMT_LIN_A8R8G8B8, D3DPOOL_DEFAULT,
				&g_captions[i], 0)))
			return false;
	LoadRing();
	LoadPad();
	g_logo[0] = LoadPicture("game:\\logo\\mark.png");
	g_logo[1] = LoadPicture("game:\\logo\\wordmark.png");
	g_logo[2] = LoadPicture("game:\\logo\\wordmark_large.png");
	return true;
}

void Begin()
{
	g_device->SetRenderState(D3DRS_HALFPIXELOFFSET, TRUE);
	g_device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
	g_device->SetRenderState(D3DRS_ZENABLE, FALSE);
	g_device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
	g_device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
	g_device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	g_device->SetVertexDeclaration(g_declaration);
	g_device->SetVertexShader(g_vertex_shader);
	g_device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
	g_device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
	g_device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
	g_device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
}

void Layer(float alpha, int dx, int dy)
{
	g_alpha = alpha;
	g_dx = dx;
	g_dy = dy;
}

void ClipTop(int y)
{
	const RECT area = { 0, y, 1920, 1080 };
	g_device->SetScissorRect(&area);
	g_device->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
}

void Unclip()
{
	g_device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
}

void Rect(int x, int y, int w, int h, D3DCOLOR colour, int radius)
{
	Constant(0, colour);
	Quad(kBox, x, y, w, h, 0, radius, 0, 0, 0, 1, 1);
}

void Ring(int x, int y, int w, int h, int radius, int thickness, D3DCOLOR colour)
{
	Constant(0, colour);
	Quad(kRing, x, y, w, h, 0, radius, static_cast<float>(thickness), 0, 0, 1, 1);
}

void Glow(int x, int y, int w, int h, int radius, int size, D3DCOLOR colour)
{
	Constant(0, colour);
	Quad(kGlow, x, y, w, h, size, radius, static_cast<float>(size), 0, 0, 1, 1);
}

void Gradient(int x, int y, int w, int h, D3DCOLOR from, D3DCOLOR to, bool left_to_right)
{
	Constant(0, from);
	Constant(2, to);
	if (left_to_right) {
		Quad(kGradient, x, y, w, h, 0, 0, 0, 0, 0, 1, 1);
		return;
	}
	// the shader runs along u, so u goes down the quad here
	const float l = static_cast<float>(x + g_dx), r = static_cast<float>(x + g_dx + w);
	const float t = static_cast<float>(y + g_dy), b = static_cast<float>(y + g_dy + h);
	const Vertex v[4] = { { l, t, 0, 0, 0, 0 }, { r, t, 0, 0, 0, 0 }, { r, b, 1, 0, 0, 0 }, { l, b, 1, 0, 0, 0 } };
	g_device->SetPixelShader(g_pixel_shaders[kGradient]);
	g_device->DrawPrimitiveUP(D3DPT_QUADLIST, 1, v, sizeof(Vertex));
}

void Corner(int x, int y, int w, int h, int radius, int size, D3DCOLOR colour)
{
	Constant(0, colour);
	const float shape[4] = { w * 0.5f, h * 0.5f, static_cast<float>(radius), static_cast<float>(size) };
	g_device->SetPixelShaderConstantF(1, shape, 1);
	const float l = static_cast<float>(x + w - size + g_dx), r = static_cast<float>(x + w + g_dx);
	const float t = static_cast<float>(y + g_dy), b = static_cast<float>(y + size + g_dy);
	const float hw = w * 0.5f, hh = h * 0.5f, s = static_cast<float>(size);
	const Vertex v[4] = { { l, t, 0, 0, hw - s, -hh }, { r, t, 0, 0, hw, -hh }, { r, b, 0, 0, hw, -hh + s },
		{ l, b, 0, 0, hw - s, -hh + s } };
	g_device->SetPixelShader(g_pixel_shaders[kFlag]);
	g_device->DrawPrimitiveUP(D3DPT_QUADLIST, 1, v, sizeof(Vertex));
}

void Image(int x, int y, int w, int h, IDirect3DTexture9 *texture, int radius, D3DCOLOR tint)
{
	D3DSURFACE_DESC size;
	texture->GetLevelDesc(0, &size);
	const int tw = static_cast<int>(size.Width), th = static_cast<int>(size.Height);
	if (w > tw) {
		x += (w - tw) / 2;
		w = tw;
	}
	if (h > th) {
		y += (h - th) / 2;
		h = th;
	}
	const int left = (tw - w) / 2, top = (th - h) / 2;
	Constant(0, tint);
	g_device->SetTexture(0, texture);
	Quad(kImage, x, y, w, h, 0, radius, 0, static_cast<float>(left) / tw, static_cast<float>(top) / th,
		static_cast<float>(left + w) / tw, static_cast<float>(top + h) / th);
	g_device->SetTexture(0, 0);
}

void Blurred(int x, int y, int w, int h, IDirect3DTexture9 *texture, D3DCOLOR tint)
{
	Constant(0, tint);
	g_device->SetTexture(0, texture);
	g_device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
	g_device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
	Quad(kBlur, x, y, w, h, 0, 0, 0, 0, 0, 1, 1);
	g_device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
	g_device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
	g_device->SetTexture(0, 0);
}

bool Logo(LogoKind kind, int x, int y)
{
	IDirect3DTexture9 *texture = g_logo[kind];
	if (!texture)
		return false;
	D3DSURFACE_DESC size;
	texture->GetLevelDesc(0, &size);
	Constant(0, 0xFFFFFFFF);
	g_device->SetTexture(0, texture);
	Quad(kSprite, x, y, static_cast<int>(size.Width), static_cast<int>(size.Height), 0, 0, 0, 0, 0, 1, 1);
	g_device->SetTexture(0, 0);
	return true;
}

void Cap(bool back, int x, int cy)
{
	Constant(0, 0xFFFFFFFF);
	g_device->SetTexture(0, g_cap[back ? 0 : 1]);
	Quad(kSprite, x + 6, cy - 15, 36, 30, 0, 0, 0, 0, 0, 1, 1); // centred in the 48x48 hint picture box from x
	g_device->SetTexture(0, 0);
}

bool PadButton(char button, int cx, int cy)
{
	const int index = button == 'A' ? 0 : button == 'B' ? 1 : button == 'X' ? 2 : 3;
	if (!g_pad[index])
		return false;
	Constant(0, 0xFFFFFFFF);
	g_device->SetTexture(0, g_pad[index]);
	Quad(kSprite, cx - 24, cy - 24, 48, 48, 0, 0, 0, 0, 0, 1, 1);
	g_device->SetTexture(0, 0);
	return true;
}

int Width(Font font, const std::string &text)
{
	const Face &face = g_faces[font];
	int width = 0;
	for (const char *at = text.c_str(); *at;)
		width += Find(face, NextCode(at)).advance;
	return width;
}

int CapMiddle(Font font)
{
	const Glyph &g = Find(g_faces[font], 'H');
	return g.dy + g.h / 2;
}

int LineHeight(Font font)
{
	return g_faces[font].line;
}

int Text(Font font, int x, int y, D3DCOLOR colour, const std::string &text, int max_width)
{
	const Face &face = g_faces[font];
	const bool cut = max_width > 0 && Width(font, text) > max_width;
	const int limit = cut ? max_width - Find(face, 0x2026).advance : 0;
	g_run.clear();
	int pen = x; // measured in the caller's coordinates; the layer shifts each glyph
	const char *at = text.c_str();
	bool dots = false;
	for (;;) {
		unsigned code;
		if (*at) {
			code = NextCode(at);
			if (cut && !dots && pen + Find(face, code).advance - x > limit) {
				code = 0x2026;
				dots = true;
				at = "";
			}
		} else {
			break;
		}
		const Glyph &g = Find(face, code);
		if (g.w) {
			const float l = static_cast<float>(pen + g.dx + g_dx), t = static_cast<float>(y + g.dy + g_dy);
			const float r = l + g.w, b = t + g.h;
			const float u0 = static_cast<float>(g.x) / face.sheet_w, v0 = static_cast<float>(g.y) / face.sheet_h;
			const float u1 = static_cast<float>(g.x + g.w) / face.sheet_w,
				v1 = static_cast<float>(g.y + g.h) / face.sheet_h;
			const Vertex quad[4] = { { l, t, u0, v0, 0, 0 }, { r, t, u1, v0, 0, 0 }, { r, b, u1, v1, 0, 0 },
				{ l, b, u0, v1, 0, 0 } };
			g_run.insert(g_run.end(), quad, quad + 4);
		}
		pen += g.advance;
	}
	if (!g_run.empty()) {
		Constant(0, colour);
		g_device->SetPixelShader(g_pixel_shaders[kGlyph]);
		g_device->SetTexture(0, face.texture);
		g_device->DrawPrimitiveUP(D3DPT_QUADLIST, static_cast<UINT>(g_run.size() / 4), &g_run[0], sizeof(Vertex));
		g_device->SetTexture(0, 0);
	}
	return pen - x;
}

void Icon(int cx, int cy, D3DCOLOR colour, IconCode code)
{
	const Face &face = g_faces[kIcons];
	const Glyph &g = Find(face, code);
	const float l = static_cast<float>(cx + g_dx - g.w / 2), t = static_cast<float>(cy + g_dy - g.h / 2);
	const float r = l + g.w, b = t + g.h;
	const float u0 = static_cast<float>(g.x) / face.sheet_w, v0 = static_cast<float>(g.y) / face.sheet_h;
	const float u1 = static_cast<float>(g.x + g.w) / face.sheet_w, v1 = static_cast<float>(g.y + g.h) / face.sheet_h;
	const Vertex quad[4] = { { l, t, u0, v0, 0, 0 }, { r, t, u1, v0, 0, 0 }, { r, b, u1, v1, 0, 0 }, { l, b, u0, v1, 0, 0 } };
	Constant(0, colour);
	g_device->SetPixelShader(g_pixel_shaders[kGlyph]);
	g_device->SetTexture(0, face.texture);
	g_device->DrawPrimitiveUP(D3DPT_QUADLIST, 1, quad, sizeof(Vertex));
	g_device->SetTexture(0, 0);
}

void Spinner(int cx, int cy)
{
	const float angle = (GetTickCount() % 1100) * (6.2831853f / 1100.0f); // clockwise, the bright end leading
	const float c = cosf(angle), s = sinf(angle);
	const float half = 41.5f; // 15% larger than the first 36
	cx += g_dx;
	cy += g_dy;
	const float corners[4][4] = { { -half, -half, 0, 0 }, { half, -half, 1, 0 }, { half, half, 1, 1 }, { -half, half, 0, 1 } };
	Vertex quad[4];
	for (int i = 0; i < 4; ++i) {
		const float x = corners[i][0], y = corners[i][1];
		const Vertex v = { cx + x * c - y * s, cy + x * s + y * c, corners[i][2], corners[i][3], 0, 0 };
		quad[i] = v;
	}
	if (!g_ring)
		return;
	Constant(0, 0xFFFFFFFF);
	g_device->SetPixelShader(g_pixel_shaders[kSprite]);
	g_device->SetTexture(0, g_ring);
	// turning needs smoothing between pixels
	g_device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
	g_device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
	g_device->DrawPrimitiveUP(D3DPT_QUADLIST, 1, quad, sizeof(Vertex));
	g_device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
	g_device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
	g_device->SetTexture(0, 0);
}

void Video(int x, int y, int w, int h, D3DBaseTexture *luma, D3DBaseTexture *blue, D3DBaseTexture *red, float u0,
	float v0, float u1, float v1, bool smooth)
{
	D3DBaseTexture *const planes[3] = { luma, blue, red };
	for (int i = 0; i < 3; ++i) {
		g_device->SetTexture(i, planes[i]);
		// brightness is shown 1:1; the colour planes are half size and smoothed
		const D3DTEXTUREFILTERTYPE filter = i == 0 && !smooth ? D3DTEXF_POINT : D3DTEXF_LINEAR;
		g_device->SetSamplerState(i, D3DSAMP_MINFILTER, filter);
		g_device->SetSamplerState(i, D3DSAMP_MAGFILTER, filter);
		g_device->SetSamplerState(i, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
		g_device->SetSamplerState(i, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
	}
	const float l = static_cast<float>(x), r = static_cast<float>(x + w);
	const float t = static_cast<float>(y), b = static_cast<float>(y + h);
	const Vertex quad[4] = { { l, t, u0, v0, 0, 0 }, { r, t, u1, v0, 0, 0 }, { r, b, u1, v1, 0, 0 }, { l, b, u0, v1, 0, 0 } };
	g_device->SetPixelShader(g_pixel_shaders[kVideo]);
	g_device->DrawPrimitiveUP(D3DPT_QUADLIST, 1, quad, sizeof(Vertex));
	for (int i = 0; i < 3; ++i)
		g_device->SetTexture(i, 0);
}

void Caption(const std::string &text, int bottom)
{
	if (text.empty())
		return;
	if (text != g_caption_text) {
		g_caption_text = text;
		Compose(text);
	}
	Constant(0, 0xFFFFFFFF);
	g_device->SetTexture(0, g_captions[g_caption]);
	Quad(kSprite, (1920 - g_caption_w) / 2, bottom - g_caption_h, g_caption_w, g_caption_h, 0, 0, 0, 0, 0,
		static_cast<float>(g_caption_w) / kCaptionW, static_cast<float>(g_caption_h) / kCaptionH);
	g_device->SetTexture(0, 0);
}

void Paragraph(Font font, int x, int y, int width, int max_lines, int line_step, D3DCOLOR colour,
	const std::string &text)
{
	size_t at = 0;
	for (int line = 0; line < max_lines && at < text.size(); ++line) {
		while (at < text.size() && (text[at] == ' ' || text[at] == '\n' || text[at] == '\r'))
			++at;
		if (line == max_lines - 1) {
			Text(font, x, y + line * line_step, colour, text.substr(at), width);
			return;
		}
		size_t end = at, fit = at;
		while (end < text.size()) {
			size_t next = text.find_first_of(" \n", end + 1);
			if (next == std::string::npos)
				next = text.size();
			if (Width(font, text.substr(at, next - at)) > width)
				break;
			fit = end = next;
			if (end < text.size() && text[end] == '\n')
				break;
		}
		if (fit == at) // one word wider than the line
			fit = text.size();
		Text(font, x, y + line * line_step, colour, text.substr(at, fit - at), width);
		at = fit;
	}
}

} // namespace ui
