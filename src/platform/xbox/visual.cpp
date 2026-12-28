#include <xtl.h>
#include <d3dx9.h>
#include <xgraphics.h>
#include <math.h>

#include "jukebox.h"
#include "log.h"
#include "visual.h"

namespace visual {

const Preset kList[kPresets] = {
	{ "MilkDrop", "Tunnel of Echoes", 0, 0, 1, 0.965f, 0.55f, 0 },
	{ "MilkDrop", "Liquid Kaleidoscope", 1, 0, 3, 0.955f, 0.85f, 0 },
	{ "MilkDrop", "Solar Bloom", 2, 0, 2, 0.958f, 0.08f, 0 },
	{ "MilkDrop", "Starfield Drift", 3, 0, 4, 0.950f, 0.60f, 0 },
	{ "Geiss", "Amber Vortex", 4, 1, 0, 0.970f, 0, 0 },
	{ "Geiss", "Blue Smoke", 5, 1, 1, 0.975f, 0, 1 },
	{ "Geiss", "Green Ripple", 6, 1, 5, 0.962f, 0, 2 },
	{ "Geiss", "Violet Folds", 7, 1, 2, 0.968f, 0, 3 },
};

} // namespace visual

namespace {

// The feedback picture. It and the 1920x1080 back buffer fit the graphics chip's 10 MB together.
const int kW = 640, kH = 360;

const char kShaders[] =
	"struct V { float4 position : POSITION; float2 uv : TEXCOORD0; };\n"
	"V vs(float2 p : POSITION) { V v; v.position = float4(p, 0, 1); v.uv = float2(p.x, -p.y) * 0.5 + 0.5; return v; }\n"
	"sampler image : register(s0);\n"
	// c0: time, bass, mid, crossover. c1: decay now, decay before, warp now, warp before.
	"float4 a : register(c0); float4 b : register(c1); float4 colour : register(c2);\n"
	"float2 turn(float2 c, float w) { float s, k; sincos(w, s, k); return float2(k * c.x - s * c.y, s * c.x + k * c.y); }\n"
	// y points up here, as in the drawings these were made from
	"float2 warp(float id, float2 c) { float t = a.x, bass = a.y, mid = a.z; float r = length(c), g = atan2(c.y, c.x + 0.00001);\n"
	"  float2 o = c;\n"
	"  if (id < 0.5) o = turn(c * (0.955 - 0.03 * bass), 0.012 * sin(t * 0.3) + 0.02 * mid);\n"
	"  else if (id < 1.5) { o = c * 0.985; o += 0.009 * float2(sin(o.y * 9 + t * 1.3), cos(o.x * 8 - t)) * (1 + 2 * bass); }\n"
	"  else if (id < 2.5) { g += 0.02 * sin(r * 9 - t * 2); r *= 0.972 - 0.02 * bass; o = r * float2(cos(g), sin(g)); }\n"
	"  else if (id < 3.5) { o = c * (0.94 - 0.025 * bass); o.x += 0.004 * sin(t * 0.5); o.y += 0.003 * cos(t * 0.37); }\n"
	"  else if (id < 4.5) { g += (0.035 + 0.05 * bass) * (1 - r); r *= 0.985; o = r * float2(cos(g), sin(g)); }\n"
	"  else if (id < 5.5) { o.y -= 0.006 + 0.01 * bass; o.x += 0.006 * sin(o.y * 11 + t) + 0.003 * sin(o.y * 27 - t * 2); o *= 0.996; }\n"
	"  else if (id < 6.5) { r += 0.012 * sin(r * 26 - t * 4) * (0.4 + bass) - 0.006; o = r * float2(cos(g), sin(g)); }\n"
	"  else { o.x += 0.011 * sin(c.y * 6 + t * 0.7); o.y += 0.011 * sin(c.x * 7 - t * 0.9); o *= 0.98 - 0.012 * bass; }\n"
	"  return o; }\n"
	"float4 ps_warp(float2 uv : TEXCOORD0) : COLOR0 { float2 k = float2(1.7778, -1); float2 c = (uv - 0.5) * k;\n"
	"  float2 q = lerp(warp(b.w, c), warp(b.z, c), a.w) / k + 0.5; float2 px = float2(1.0 / 640, 1.0 / 360);\n"
	"  float3 col = tex2D(image, q).rgb * 0.6 + (tex2D(image, q + float2(px.x, 0)).rgb + tex2D(image, q - float2(px.x, 0)).rgb\n"
	"    + tex2D(image, q + float2(0, px.y)).rgb + tex2D(image, q - float2(0, px.y)).rgb) * 0.1;\n"
	"  return float4(max(col * lerp(b.y, b.x, a.w) - 0.004, 0), 1); }\n"
	// c0: mode now, mode before, crossover, dim. c1: palette now, palette before.
	"float3 ramp(float p, float x) { x = saturate(x); float3 lo = float3(0.02, 0, 0.03), m, n, o;\n"
	"  if (p < 0.5) { m = float3(0.55, 0.08, 0.02); n = float3(0.95, 0.62, 0.08); o = float3(1, 0.97, 0.8); }\n"
	"  else if (p < 1.5) { m = float3(0.03, 0.12, 0.42); n = float3(0.1, 0.6, 0.9); o = float3(0.9, 0.98, 1); }\n"
	"  else if (p < 2.5) { m = float3(0, 0.26, 0.18); n = float3(0.35, 0.85, 0.3); o = float3(0.95, 1, 0.75); }\n"
	"  else { m = float3(0.24, 0.02, 0.36); n = float3(0.85, 0.2, 0.7); o = float3(1, 0.85, 0.95); }\n"
	"  return x < 0.33 ? lerp(lo, m, x * 3) : x < 0.66 ? lerp(m, n, (x - 0.33) * 3) : lerp(n, o, (x - 0.66) * 3); }\n"
	"float3 look(float mode, float p, float3 col, float2 uv) {\n"
	"  float3 echo = tex2D(image, (uv - 0.5) * 0.86 + 0.5).rgb;\n"
	"  return mode < 0.5 ? col + echo.brg * 0.16 : ramp(p, pow(abs(dot(col, 0.45)), 0.85)); }\n"
	"float4 ps_show(float2 uv : TEXCOORD0) : COLOR0 { float3 col = tex2D(image, uv).rgb;\n"
	"  float3 o = lerp(look(a.y, b.y, col, uv), look(a.x, b.x, col, uv), a.z);\n"
	"  float2 d = uv - 0.5; o *= 1 - 0.35 * dot(d, d); return float4(o * a.w, 1); }\n"
	"float4 ps_flat() : COLOR0 { return colour; }\n";

IDirect3DDevice9 *g_device;
IDirect3DVertexDeclaration9 *g_declaration;
IDirect3DVertexShader9 *g_vs;
IDirect3DPixelShader9 *g_warp, *g_show, *g_flat;
IDirect3DSurface9 *g_surface;
IDirect3DTexture9 *g_pictures[2]; // last frame's and this one's
int g_front;
bool g_ready;

int g_preset, g_before;
float g_mix = 1, g_time, g_average = 0.3f, g_bass, g_mid;

struct Point {
	float x, y; // -1 to 1, y up
};

const float kAspect = 1.7778f;

IDirect3DPixelShader9 *Compile(const char *entry)
{
	ID3DXBuffer *code = 0, *errors = 0;
	IDirect3DPixelShader9 *shader = 0;
	if (FAILED(D3DXCompileShader(kShaders, sizeof kShaders - 1, 0, 0, entry, "ps_3_0", 0, &code, &errors, 0))) {
		Log("visual: %s: %s", entry, errors ? static_cast<const char *>(errors->GetBufferPointer()) : "not compiled");
		return 0;
	}
	g_device->CreatePixelShader(static_cast<const DWORD *>(code->GetBufferPointer()), &shader);
	code->Release();
	return shader;
}

void Constants(int reg, float x, float y, float z, float w)
{
	const float c[4] = { x, y, z, w };
	g_device->SetPixelShaderConstantF(reg, c, 1);
}

void Screen()
{
	static const Point quad[4] = { { -1, 1 }, { 1, 1 }, { 1, -1 }, { -1, -1 } };
	g_device->DrawPrimitiveUP(D3DPT_QUADLIST, 1, quad, sizeof(Point));
}

// A line, three pixels thick.
void Line(const Point *points, int count)
{
	static Point moved[520];
	for (int pass = -1; pass <= 1; ++pass) {
		const float off = pass * 0.0035f;
		for (int i = 0; i < count; ++i) {
			moved[i].x = points[i].x + off * 0.56f;
			moved[i].y = points[i].y + off;
		}
		g_device->DrawPrimitiveUP(D3DPT_LINESTRIP, count - 1, moved, sizeof(Point));
	}
}

void Colour(float r, float g, float b)
{
	Constants(2, r, g, b, 1);
}

void Hsl(float h, float brightness, float *rgb)
{
	for (int i = 0; i < 3; ++i) {
		const float n = i == 0 ? 0.0f : i == 1 ? 8.0f : 4.0f;
		const float k = fmodf(n + h * 12, 12.0f);
		float v = k - 3 < 9 - k ? k - 3 : 9 - k;
		v = v > 1 ? 1 : v < -1 ? -1 : v;
		rgb[i] = (0.5f - 0.5f * v) * brightness;
	}
}

void Shapes(int shape, float t, const float *wave, const float *bands, float bass, const float *col)
{
	const int n = 192;
	static Point a[260], b[260];
	// the quiet parts of a song still move the line
	const struct Sample {
		const float *w;
		float operator()(int i) const { return w[(i * 2) % jukebox::kWave]; }
	} s = { wave };
	Colour(col[0], col[1], col[2]);
	if (shape == 0) { // a slowly turning line
		const float angle = sinf(t * 0.4f) * 0.5f, c = cosf(angle), k = sinf(angle);
		for (int i = 0; i < n; ++i) {
			const float u = i / float(n - 1) * 1.6f - 0.8f, v = s(i) * 0.55f;
			a[i].x = u * c - v * k;
			a[i].y = u * k * kAspect + v * c;
		}
		Line(a, n);
	} else if (shape == 1) { // a ring
		for (int i = 0; i <= n; ++i) {
			const float angle = i / float(n) * 6.2831853f + t * 0.5f, r = 0.34f + 0.22f * bass + s(i % n) * 0.22f;
			a[i].x = cosf(angle) * r / kAspect * 1.2f;
			a[i].y = sinf(angle) * r * 1.2f;
		}
		Line(a, n + 1);
	} else if (shape == 2) { // two waves
		for (int i = 0; i < n; ++i) {
			const float u = i / float(n - 1) * 2 - 1;
			a[i].x = b[i].x = u;
			a[i].y = 0.34f + s(i) * 0.3f + 0.12f * sinf(t * 0.7f);
			b[i].y = -0.34f - s((i + 40) % n) * 0.3f - 0.12f * sinf(t * 0.7f);
		}
		Line(a, n);
		Colour(col[2], col[0], col[1]);
		Line(b, n);
	} else if (shape == 3) { // three hexagons circling
		for (int k = 0; k < 3; ++k) {
			const float cx = cosf(t * 0.6f + k * 2.094f) * 0.34f, cy = sinf(t * 0.83f + k * 2.094f) * 0.45f;
			const float r = 0.08f + bands[4 + k * 30] * 0.2f;
			for (int i = 0; i <= 6; ++i) {
				const float angle = i / 6.0f * 6.2831853f + t * (k + 1) * 0.7f;
				a[i].x = cx + cosf(angle) * r / kAspect;
				a[i].y = cy + sinf(angle) * r;
			}
			Colour(col[k], col[(k + 1) % 3], col[(k + 2) % 3]);
			Line(a, 7);
		}
	} else if (shape == 4) { // stars, and a short wave in the middle
		static Point stars[180 * 4];
		for (int i = 0; i < 180; ++i) {
			const float angle = i * 2.39996f + t * 0.15f;
			const float r = 0.08f + ((i * 37) % 100) / 100.0f * 0.55f + bands[i] * 0.25f;
			const float x = cosf(angle) * r / kAspect, y = sinf(angle) * r, w = 2.0f / kW, h = 2.0f / kH;
			Point *q = stars + i * 4;
			q[0].x = x - w; q[0].y = y + h;
			q[1].x = x + w; q[1].y = y + h;
			q[2].x = x + w; q[2].y = y - h;
			q[3].x = x - w; q[3].y = y - h;
		}
		g_device->DrawPrimitiveUP(D3DPT_QUADLIST, 180, stars, sizeof(Point));
		for (int i = 0; i < n; ++i) {
			a[i].x = (i / float(n - 1) - 0.5f) * 0.7f;
			a[i].y = s(i) * 0.25f;
		}
		Line(a, n);
	} else { // a spiral
		for (int i = 0; i < n; ++i) {
			const float u = i / float(n), angle = u * 18 + t * 1.2f, r = u * 0.75f + s(i) * 0.12f;
			a[i].x = cosf(angle) * r / kAspect;
			a[i].y = sinf(angle) * r;
		}
		Line(a, n);
	}
}

} // namespace

namespace visual {

bool Init(IDirect3DDevice9 *device)
{
	g_device = device;
	const D3DVERTEXELEMENT9 elements[] = { { 0, 0, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
		D3DDECL_END() };
	ID3DXBuffer *code = 0;
	if (FAILED(device->CreateVertexDeclaration(elements, &g_declaration)) ||
		FAILED(D3DXCompileShader(kShaders, sizeof kShaders - 1, 0, 0, "vs", "vs_3_0", 0, &code, 0, 0)))
		return false;
	device->CreateVertexShader(static_cast<const DWORD *>(code->GetBufferPointer()), &g_vs);
	code->Release();
	g_warp = Compile("ps_warp");
	g_show = Compile("ps_show");
	g_flat = Compile("ps_flat");
	// The surface goes after the back buffer in the graphics chip's own memory, so neither disturbs the other.
	D3DSURFACE_PARAMETERS place = {};
	place.Base = XGSurfaceSize(1920, 1080, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE);
	if (!g_warp || !g_show || !g_flat ||
		FAILED(device->CreateRenderTarget(kW, kH, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &g_surface, &place)))
		return false;
	for (int i = 0; i < 2; ++i) {
		if (FAILED(device->CreateTexture(kW, kH, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_pictures[i], 0)))
			return false;
	}
	g_ready = true;
	return true;
}

void Set(int preset)
{
	preset = ((preset % kPresets) + kPresets) % kPresets;
	if (preset == g_preset)
		return;
	g_before = g_preset;
	g_preset = preset;
	g_mix = 0;
}

int Current() { return g_preset; }

void Draw(float seconds, bool still, float dim)
{
	if (!g_ready)
		return;
	static float wave[jukebox::kWave], bands[jukebox::kBands];
	jukebox::Analyse(wave, bands);
	float low = 0, middle = 0;
	for (int i = 1; i < 6; ++i) // below about 500 Hz
		low += bands[i];
	for (int i = 12; i < 48; ++i)
		middle += bands[i];
	low /= 5;
	middle /= 36;
	g_average += (low - g_average) * 0.04f;
	float beat = (low - g_average) * 3 + low * 0.35f;
	beat = beat < 0 ? 0 : beat > 1 ? 1 : beat;
	g_bass += (beat - g_bass) * 0.5f;
	g_mid += (middle - g_mid) * 0.3f;
	g_time += still ? seconds * 0.15f : seconds;
	g_mix = g_mix + seconds / 2 < 1 ? g_mix + seconds / 2 : 1;

	const Preset &p = kList[g_preset], &o = kList[g_before];
	IDirect3DSurface9 *screen = 0;
	g_device->GetRenderTarget(0, &screen);
	g_device->SetRenderTarget(0, g_surface);
	static bool cleared;
	if (!cleared) { // the two pictures start as whatever was in memory
		cleared = true;
		g_device->Clear(0, 0, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
		for (int i = 0; i < 2; ++i)
			g_device->Resolve(D3DRESOLVE_RENDERTARGET0, 0, g_pictures[i], 0, 0, 0, 0, 1.0f, 0, 0);
	}
	g_device->SetVertexDeclaration(g_declaration);
	g_device->SetVertexShader(g_vs);
	g_device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
	g_device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
	g_device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
	g_device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
	g_device->SetPixelShader(g_warp);
	g_device->SetTexture(0, g_pictures[g_front]);
	Constants(0, g_time, g_bass, g_mid, g_mix);
	Constants(1, p.decay, o.decay, static_cast<float>(p.warp), static_cast<float>(o.warp));
	Screen();
	g_device->SetTexture(0, 0);

	g_device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE); // the sound, added on
	g_device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
	g_device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
	g_device->SetPixelShader(g_flat);
	float col[3];
	if (p.mode) {
		col[0] = col[1] = col[2] = 0.55f + 0.4f * g_bass;
	} else {
		Hsl(fmodf(p.hue + g_time * 0.025f + g_mid * 0.15f, 1.0f), 0.6f + 0.5f * g_bass, col);
	}
	Shapes(p.shape, g_time, wave, bands, g_bass, col);

	g_front = 1 - g_front;
	g_device->Resolve(D3DRESOLVE_RENDERTARGET0, 0, g_pictures[g_front], 0, 0, 0, 0, 1.0f, 0, 0);
	g_device->SetRenderTarget(0, screen);
	screen->Release();
	g_device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
	g_device->SetPixelShader(g_show);
	g_device->SetTexture(0, g_pictures[g_front]);
	Constants(0, static_cast<float>(p.mode), static_cast<float>(o.mode), g_mix, dim);
	Constants(1, static_cast<float>(p.palette), static_cast<float>(o.palette), 0, 0);
	Screen();
	g_device->SetTexture(0, 0);
}

} // namespace visual
