#include <xtl.h>
#include <math.h>

#include "views.h"

int Clamp(int value, int low, int high)
{
	return value < low ? low : value > high ? high : value;
}

int Ease(float &position, int target)
{
	position += (target - position) * 0.22f;
	if (fabsf(target - position) < 1.0f)
		position = static_cast<float>(target);
	return static_cast<int>(floorf(position + 0.5f));
}

void Centred(ui::Font font, int y, D3DCOLOR colour, const std::string &text, int centre)
{
	ui::Text(font, centre - ui::Width(font, text) / 2, y, colour, text);
}

void Focus(int x, int y, int w, int h, int radius, const std::string &id)
{
	// Breathes from solid to 40% and back, once every 4 seconds. Every new thing it lands on starts at solid.
	static std::string last_id;
	static DWORD began, last_call;
	const DWORD now = GetTickCount();
	if (id != last_id || now - last_call > 150) {
		last_id = id;
		began = now;
	}
	last_call = now;
	const float phase = (now - began) * (6.2831853f / 4000.0f);
	const float level = 0.40f + 0.60f * (0.5f + 0.5f * cosf(phase));
	const D3DCOLOR glow = static_cast<D3DCOLOR>(0xB0 * level) << 24 | 0x00F0A81C;
	const D3DCOLOR ring = static_cast<D3DCOLOR>(255 * level) << 24 | 0x00F0A81C;
	ui::Glow(x - 5, y - 5, w + 10, h + 10, radius + 4, 34, glow);
	ui::Rect(x - 5, y - 5, w + 10, h + 10, ring, radius + 4);
}

void DrawHints(int x, int y, const std::vector<Hint> &hints)
{
	for (size_t i = 0; i < hints.size(); ++i) {
		if (hints[i].button == 'K' || hints[i].button == 'S') { // BACK and START
			ui::Cap(hints[i].button == 'K', x, y);
			x += 60; // the 48x48 picture box, and 12 to the words
			x += ui::Text(ui::kRegular24, x, y - ui::CapMiddle(ui::kRegular24), kSoft, hints[i].label) + 34;
			continue;
		}
		// The bumpers and triggers: grey key caps with their names.
		const char *const caps = hints[i].button == 'L' ? "LB RB" : hints[i].button == 'T' ? "LT RT" : 0;
		if (caps) {
			const std::string names(caps);
			for (size_t at = 0; at < names.size();) {
				size_t end = names.find(' ', at);
				if (end == std::string::npos)
					end = names.size();
				const std::string name = names.substr(at, end - at);
				const int w = ui::Width(ui::kRegular24, name) + 20;
				ui::Rect(x, y - 17, w, 34, 0xFF4A4D57, 10);
				ui::Text(ui::kRegular24, x + 10, y - ui::CapMiddle(ui::kRegular24), 0xFFFFFFFF, name);
				x += w + 8;
				at = end + 1;
			}
			x += 4;
			x += ui::Text(ui::kRegular24, x, y - ui::CapMiddle(ui::kRegular24), kSoft, hints[i].label) + 34;
			continue;
		}
		const D3DCOLOR colour = hints[i].button == 'A' ? 0xFF6CB733 : hints[i].button == 'B' ? 0xFFB73333
			: hints[i].button == 'X' ? 0xFF2369A0 : 0xFFE8A602;
		if (!ui::PadButton(hints[i].button, x + 24, y)) {
			ui::Rect(x + 7, y - 17, 35, 35, colour, 17); // the fitted circle inside the 48x48 box
			const std::string letter(1, hints[i].button);
			Centred(ui::kSemi30, y - ui::CapMiddle(ui::kSemi30), 0xFFFFFFFF, letter, x + 24);
		}
		x += 60; // the 48x48 picture, and 12 to the words
		x += ui::Text(ui::kRegular24, x, y - ui::CapMiddle(ui::kRegular24), kSoft, hints[i].label) + 34;
	}
}

void Approach(float &t, bool up, DWORD elapsed, int ms)
{
	const float step = static_cast<float>(elapsed < 100 ? elapsed : 100) / ms;
	t += up ? step : -step;
	t = t < 0 ? 0.0f : t > 1 ? 1.0f : t;
}

D3DCOLOR Mix(D3DCOLOR a, D3DCOLOR b, float t)
{
	D3DCOLOR out = 0;
	for (int shift = 0; shift < 32; shift += 8) {
		const float from = static_cast<float>((a >> shift) & 0xFF), to = static_cast<float>((b >> shift) & 0xFF);
		out |= static_cast<D3DCOLOR>(from + (to - from) * t + 0.5f) << shift;
	}
	return out;
}

float EaseOut(float t)
{
	return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
}

void Button(int x, int y, int w, int h, const std::string &label, bool focused, bool selected, int icon)
{
	const int radius = (w < h ? w : h) / 2; // a pill, or a circle for a key
	if (focused) {
		ui::Glow(x, y, w, h, radius, 30, 0x90F0A81C);
		ui::Rect(x, y, w, h, kAccent, radius);
	} else {
		ui::Rect(x, y, w, h, selected ? kSecContainer : kPanel2, radius);
	}
	const D3DCOLOR ink = focused ? kAccentInk : selected ? kOnSecContainer : kText;
	const int top = y + (h - ui::LineHeight(ui::kSemi30)) / 2;
	if (!icon) {
		Centred(ui::kSemi30, top, ink, label, x + w / 2);
		return;
	}
	if (label.empty()) { // an icon on its own sits in the middle
		ui::Icon(x + w / 2, y + h / 2, ink, static_cast<ui::IconCode>(icon));
		return;
	}
	const int width = ui::Width(ui::kSemi30, label);
	const int left = x + (w - kIconRoom - width) / 2;
	ui::Icon(left + 20, y + h / 2, ink, static_cast<ui::IconCode>(icon));
	ui::Text(ui::kSemi30, left + kIconRoom, top, ink, label);
}

int PopMenuHeight(int rows)
{
	return rows * 76 + (rows - 1) * 8 + 24;
}

void PopMenu(int x, int y, int w, const std::vector<std::string> &rows, int focused, const std::vector<int> *icons)
{
	ui::Glow(x, y, w, PopMenuHeight(static_cast<int>(rows.size())), 50, 30, 0xA0000000);
	ui::Rect(x, y, w, PopMenuHeight(static_cast<int>(rows.size())), 0xF4000000 | (kPanel2 & 0x00FFFFFF), 50);
	for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
		const int top = y + 12 + i * 84;
		if (i == focused)
			ui::Rect(x + 12, top, w - 24, 76, kSecContainer, 38);
		const D3DCOLOR ink = i == focused ? kOnSecContainer : kText;
		if (icons && i < static_cast<int>(icons->size()) && (*icons)[i])
			ui::Icon(x + 12 + 48, top + 38, ink, static_cast<ui::IconCode>((*icons)[i]));
		const int text = icons ? 112 : 40;
		ui::Text(ui::kRegular28, x + text, top + (76 - ui::LineHeight(ui::kRegular28)) / 2, ink, rows[i], w - text - 40);
	}
}

void Card(const plex::Item &item, bool wide, int x, int y, bool focused)
{
	const bool music = item.type == "artist" || item.type == "album"; // square artwork
	const int w = wide ? kWideW : kPosterW, h = wide ? kWideH : music ? kPosterW : kPosterH;
	if (x + w < 0 || x > 1920 || y + h + 90 < 0 || y > 1080)
		return;
	if (focused)
		Focus(x, y, w, h, kCardRadius, item.key);
	ui::Rect(x, y, w, h, kPanel, kCardRadius);
	D3DCOLOR tint;
	IDirect3DTexture9 *art = pictures::Get(g_session.base, g_session.token, wide ? item.wide : item.poster, w, h, &tint);
	if (art)
		ui::Image(x, y, w, h, art, kCardRadius, tint);
	else
		ui::Paragraph(ui::kRegular24, x + 16, y + 16, w - 32, 4, 32, kDim, item.title);
	if (!item.watched && item.progress <= 0 && (item.type == "movie" || item.type == "show" || item.type == "episode"))
		ui::Corner(x, y, w, h, kCardRadius, 44, kAccent); // the unwatched flag, as in the mock-up
	if (item.progress > 0) {
		ui::Rect(x + 14, y + h - 22, w - 28, 8, 0xC0000000, 4);
		ui::Rect(x + 14, y + h - 22, (w - 28) * item.progress / 100, 8, kAccent, 4);
	}
	ui::Text(ui::kRegular24, x, y + h + 14, focused ? kText : kSoft, item.title, w);
	ui::Text(ui::kRegular24, x, y + h + 46, kDim, item.subtitle, w);
}

void RailShade(int y, int h)
{
	ui::Rect(0, y, 112, h, kBackground);
	ui::Gradient(112, y, 56, h, kBackground, kBackground & 0x00FFFFFF, true);
}

void Backdrop(const std::string &path)
{
	D3DCOLOR tint;
	IDirect3DTexture9 *art = pictures::Get(g_session.base, g_session.token, path, kBackdropW, kBackdropH, &tint);
	if (art)
		ui::Image(1920 - kBackdropW, 0, kBackdropW, kBackdropH, art, 0, tint);
	ui::Gradient(1920 - kBackdropW, 0, 760, kBackdropH, kBackground, kBackground & 0x00FFFFFF, true);
	ui::Gradient(1920 - kBackdropW, kBackdropH - 500, kBackdropW, 500, kBackground & 0x00FFFFFF, kBackground, false);
}

void Open(const plex::Item &item)
{
	if (item.type == "artist" || item.type == "album") {
		plex::Music m;
		m.type = item.type;
		m.key = item.key;
		m.title = item.title;
		m.thumb = item.poster;
		if (item.type == "album") {
			m.artist = item.subtitle;
			m.artist_key = item.show_key;
		}
		nav::Push(item.type == "artist" ? MakeArtist(m) : MakeAlbum(m));
		return;
	}
	if (item.type == "show")
		nav::Push(MakeShow(item.key, ""));
	else if (item.type == "season")
		nav::Push(MakeShow("", item.key));
	else
		nav::Push(MakeDetails(item));
}
