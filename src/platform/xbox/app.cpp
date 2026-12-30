#include <xtl.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <vector>

#include "app.h"
#include "jukebox.h"
#include "visual.h"
#include "log.h"
#include "pictures.h"
#include "plex.h"
#include "ui.h"
#include "sfx.h"
#include "views.h"
#include "work.h"

namespace {

enum Screen { kBusy, kWelcome, kLink, kProfiles, kPin, kServers, kHome };

plex::Api g_apis[4]; // one per worker thread
Screen g_screen = kBusy;
std::string g_busy = "Starting\xE2\x80\xA6";
std::string g_error;
unsigned g_frame;
unsigned g_ticket; // answers to requests made before the person moved on are ignored

std::string g_client_id, g_account_token, g_server_token, g_profile_token, g_base, g_server_id, g_profile_uuid;
std::string g_pin_id, g_code;
DWORD g_next_poll, g_code_made;
bool g_polling;

std::vector<plex::Profile> g_profiles;
std::vector<plex::Server> g_servers;
int g_choice;         // welcome, profiles, servers
std::string g_digits; // PIN being typed
int g_key;            // PIN pad position
DWORD g_shake;
std::vector<ViewPtr> g_views; // the signed-in screens; the last is shown
bool g_exit;                  // the Exit to Dashboard entry was chosen
int g_menu = -1;              // rail entry, -1 when the rail is closed
int g_current;                // the rail entry that is showing

// Animation: how far the rail is open, the screen's entrance, and the time of the last frame.
float g_rail_open, g_enter = 1.0f;
int g_enter_from;             // pixels the entering screen starts to the side of its place
const View *g_drawn_view;
size_t g_drawn_depth;
Screen g_drawn_screen = kBusy;
DWORD g_drawn_at;
std::string g_toast;
DWORD g_toast_until;

// Text typed with the console's keyboard.
XOVERLAPPED g_keyboard;
wchar_t g_typed[256];
int g_typing; // 0 none, 1 email, 2 password
std::string g_email;
DWORD g_controller;

// --- settings -------------------------------------------------------------------------------------------------------

#define kSettings DataPath("settings.txt")

void Save()
{
	FILE *file = 0;
	if (fopen_s(&file, kSettings.c_str(), "wb") != 0 || !file) {
		Log("app: settings could not be saved");
		return;
	}
	fprintf(file, "client=%s\naccount=%s\nprofile=%s\nprofiletoken=%s\nserver=%s\n", g_client_id.c_str(),
		g_account_token.c_str(), g_profile_uuid.c_str(), g_profile_token.c_str(), g_server_id.c_str());
	fclose(file);
}

void Load()
{
	FILE *file = 0;
	if (fopen_s(&file, kSettings.c_str(), "rb") == 0 && file) {
		char line[1024];
		while (fgets(line, sizeof line, file)) {
			std::string text = line;
			while (!text.empty() && (text[text.size() - 1] == '\n' || text[text.size() - 1] == '\r'))
				text.erase(text.size() - 1);
			const size_t equals = text.find('=');
			if (equals == std::string::npos)
				continue;
			const std::string key = text.substr(0, equals), value = text.substr(equals + 1);
			if (key == "client")
				g_client_id = value;
			else if (key == "account")
				g_account_token = value;
			else if (key == "profile")
				g_profile_uuid = value;
			else if (key == "profiletoken")
				g_profile_token = value;
			else if (key == "server")
				g_server_id = value;
		}
		fclose(file);
	}
	if (g_client_id.empty()) { // made once, then kept: Plex treats each new one as a new device
		unsigned char random[12];
		XNetRandom(random, sizeof random);
		char hex[25] = {};
		for (int i = 0; i < 12; ++i)
			sprintf_s(hex + i * 2, 3, "%02x", random[i]);
		g_client_id = std::string("plexbox-") + hex;
		Save();
	}
}

// --- moving between screens ------------------------------------------------------------------------------------------

void Show(Screen screen)
{
	g_screen = screen;
	Log("app: screen %d", static_cast<int>(screen));
}

void Busy(const std::string &what)
{
	g_busy = what;
	++g_ticket;
	Show(kBusy);
}

void Welcome(const std::string &error)
{
	g_error = error;
	g_choice = 0;
	++g_ticket;
	if (!error.empty())
		Log("app: %s", error.c_str());
	Show(kWelcome);
}

void EnterHome();

void ReachServer(const plex::Server &server)
{
	Busy("Connecting to " + server.name + "\xE2\x80\xA6");
	const unsigned ticket = g_ticket;
	work::Post(0, [=](int worker) -> work::Done {
		std::string base, error;
		const bool ok = g_apis[worker].Reach(server, base, error);
		return [=]() {
			if (ticket != g_ticket)
				return;
			if (!ok) {
				Welcome(server.name + " did not answer: " + error);
				return;
			}
			g_base = base;
			g_server_token = server.token.empty() ? g_profile_token : server.token;
			g_server_id = server.id;
			Save();
			EnterHome();
		};
	});
}

void LoadServers()
{
	Busy("Finding your server\xE2\x80\xA6");
	const unsigned ticket = g_ticket;
	const std::string token = g_profile_token;
	work::Post(0, [=](int worker) -> work::Done {
		std::vector<plex::Server> servers;
		std::string error;
		const bool ok = g_apis[worker].Servers(token, servers, error);
		return [=]() {
			if (ticket != g_ticket)
				return;
			if (!ok || servers.empty()) {
				Welcome(ok ? "This account has no Plex server" : "Could not list servers: " + error);
				return;
			}
			g_servers = servers;
			for (size_t i = 0; i < servers.size(); ++i) {
				if (servers[i].id == g_server_id || servers.size() == 1) {
					ReachServer(servers[i]);
					return;
				}
			}
			g_choice = 0;
			Show(kServers);
		};
	});
}

void EnterHome()
{
	Busy("Loading your library\xE2\x80\xA6");
	const unsigned ticket = g_ticket;
	const std::string base = g_base, token = g_server_token;
	work::Post(0, [=](int worker) -> work::Done {
		std::vector<plex::Section> sections;
		std::string error;
		const bool ok = g_apis[worker].Sections(base, token, sections, error);
		return [=]() {
			if (ticket != g_ticket)
				return;
			if (!ok) {
				Welcome("Could not load the library: " + error);
				return;
			}
			g_session.base = base;
			g_session.token = token;
			g_session.sections = sections;
			g_menu = -1;
			g_current = 0;
			g_views.assign(1, MakeHome());
			Show(kHome);
		};
	});
}

void SwitchTo(const plex::Profile &profile, const std::string &pin)
{
	const Screen from = g_screen;
	Busy("Switching to " + profile.title + "\xE2\x80\xA6");
	const unsigned ticket = g_ticket;
	const std::string account = g_account_token, uuid = profile.uuid;
	work::Post(0, [=](int worker) -> work::Done {
		std::string token, error;
		int status = 0;
		const bool ok = g_apis[worker].Switch(account, uuid, pin, token, status, error);
		return [=]() {
			if (ticket != g_ticket)
				return;
			if (!ok) {
				g_error = error;
				g_digits.clear();
				g_shake = GetTickCount();
				Log("app: switch failed, %d", status);
				Show(from == kPin ? kPin : kProfiles);
				return;
			}
			g_profile_uuid = uuid;
			g_profile_token = token;
			pictures::Clear();
			Save();
			LoadServers();
		};
	});
}

void LoadProfiles()
{
	Busy("Loading profiles\xE2\x80\xA6");
	const unsigned ticket = g_ticket;
	const std::string account = g_account_token;
	work::Post(0, [=](int worker) -> work::Done {
		std::vector<plex::Profile> profiles;
		std::string error;
		const bool ok = g_apis[worker].Profiles(account, profiles, error);
		return [=]() {
			if (ticket != g_ticket)
				return;
			if (!ok) {
				Welcome("Could not load profiles: " + error);
				return;
			}
			g_profiles = profiles;
			g_error.clear();
			g_choice = 0;
			for (size_t i = 0; i < profiles.size(); ++i)
				if (profiles[i].uuid == g_profile_uuid)
					g_choice = static_cast<int>(i);
			if (profiles.size() <= 1) { // no Plex Home: the account is the only person
				g_profile_token = account;
				LoadServers();
				return;
			}
			Show(kProfiles);
		};
	});
}

void SignedIn(const std::string &token)
{
	Log("app: signed in");
	g_account_token = token;
	g_profile_token.clear();
	g_profile_uuid.clear();
	Save();
	LoadProfiles();
}

void NewCode()
{
	Busy("Getting a code\xE2\x80\xA6");
	const unsigned ticket = g_ticket;
	work::Post(0, [=](int worker) -> work::Done {
		std::string id, code, error;
		const bool ok = g_apis[worker].CreatePin(id, code, error);
		return [=]() {
			if (ticket != g_ticket)
				return;
			if (!ok) {
				Welcome("Could not reach plex.tv: " + error);
				return;
			}
			g_pin_id = id;
			g_code = code;
			g_code_made = GetTickCount();
			g_next_poll = g_code_made + 3000;
			g_polling = false;
			Log("app: link code %s", code.c_str()); // short-lived, and useless without the account
			Show(kLink);
		};
	});
}

void PollCode()
{
	if (g_polling || GetTickCount() < g_next_poll)
		return;
	if (GetTickCount() - g_code_made > 14 * 60 * 1000) {
		NewCode();
		return;
	}
	g_polling = true;
	const unsigned ticket = g_ticket;
	const std::string id = g_pin_id;
	work::Post(0, [=](int worker) -> work::Done {
		std::string token, error;
		const bool ok = g_apis[worker].CheckPin(id, token, error);
		return [=]() {
			if (ticket != g_ticket)
				return;
			g_polling = false;
			g_next_poll = GetTickCount() + 3000;
			if (ok && !token.empty())
				SignedIn(token);
		};
	});
}

// --- the console's keyboard ------------------------------------------------------------------------------------------

std::string Utf8(const wchar_t *wide)
{
	char out[768] = {};
	WideCharToMultiByte(CP_UTF8, 0, wide, -1, out, sizeof out - 1, 0, 0);
	return out;
}

void Ask(int what)
{
	memset(&g_keyboard, 0, sizeof g_keyboard);
	g_typed[0] = 0;
	const DWORD result = XShowKeyboardUI(g_controller, what == 2 ? VKBD_LATIN_PASSWORD : VKBD_LATIN_EMAIL, L"",
		what == 2 ? L"Password" : L"Email or username", L"Your plex.tv sign-in", g_typed, 255, &g_keyboard);
	if (result == ERROR_IO_PENDING)
		g_typing = what;
	else
		Welcome("The keyboard could not be opened");
}

void CheckKeyboard()
{
	if (!g_typing || !XHasOverlappedIoCompleted(&g_keyboard))
		return;
	const int what = g_typing;
	g_typing = 0;
	if (XGetOverlappedExtendedError(&g_keyboard) != ERROR_SUCCESS || !g_typed[0])
		return; // cancelled
	const std::string text = Utf8(g_typed);
	SecureZeroMemory(g_typed, sizeof g_typed);
	if (what == 1) {
		g_email = text;
		Ask(2);
		return;
	}
	Busy("Signing in to plex.tv\xE2\x80\xA6");
	const unsigned ticket = g_ticket;
	const std::string email = g_email;
	work::Post(0, [=](int worker) -> work::Done {
		std::string token, error;
		const bool ok = g_apis[worker].SignIn(email, text, token, error);
		return [=]() {
			if (ticket != g_ticket)
				return;
			if (ok)
				SignedIn(token);
			else
				Welcome("Sign in failed: " + error);
		};
	});
}

// --- input -----------------------------------------------------------------------------------------------------------


// The rail's entries: Home, the libraries, Search, Settings.
std::vector<std::string> RailNames()
{
	std::vector<std::string> names(1, "Home");
	for (size_t i = 0; i < g_session.sections.size() && i < 6; ++i)
		names.push_back(g_session.sections[i].title);
	names.push_back("Search");
	names.push_back("Settings");
	return names;
}

ui::IconCode RailIcon(int entry, const std::vector<std::string> &names)
{
	const int count = static_cast<int>(names.size());
	if (entry == 0)
		return ui::kIconHome;
	if (entry == count - 2)
		return ui::kIconSearch;
	if (entry == count - 1)
		return ui::kIconSettings;
	if (g_session.sections[entry - 1].type == "show")
		return ui::kIconTv;
	if (g_session.sections[entry - 1].type == "artist")
		return ui::kIconMusicVideo;
	return names[entry].find("Music") != std::string::npos ? ui::kIconMusicVideo : ui::kIconMovie;
}

void Choose(int entry)
{
	g_current = entry;
	const int count = static_cast<int>(RailNames().size());
	if (entry == 0)
		nav::Root(MakeHome());
	else if (entry == count - 2)
		nav::Root(MakeSearch());
	else if (entry == count - 1)
		nav::Root(MakeSettings());
	else if (g_session.sections[entry - 1].type == "artist")
		nav::Root(MakeMusic(g_session.sections[entry - 1]));
	else
		nav::Root(MakeLibrary(g_session.sections[entry - 1]));
}

const int kRailPlaying = -1, kRailExit = -2;

// The menu from top to bottom, as indexes into RailNames() or the two above. While there is music, Now Playing sits
// under the last music library (or above Search if there is none). g_menu is a place in this list; g_current an index.
std::vector<int> RailOrder()
{
	const int count = static_cast<int>(RailNames().size());
	std::vector<int> order;
	for (int i = 0; i < count; ++i)
		order.push_back(i);
	if (jukebox::Active()) {
		int after = count - 3; // the last library
		for (int i = 1; i <= count - 3; ++i)
			if (g_session.sections[i - 1].type == "artist")
				after = i;
		order.insert(order.begin() + after + 1, kRailPlaying);
	}
	order.push_back(kRailExit);
	return order;
}

int RailPlace(const std::vector<int> &order, int entry)
{
	for (size_t i = 0; i < order.size(); ++i)
		if (order[i] == entry)
			return static_cast<int>(i);
	return 0;
}

void OpenNowPlaying()
{
	g_menu = -1;
	if (!jukebox::Active() || g_views.back()->IsNowPlaying())
		return;
	for (size_t i = g_views.size(); i-- > 1;) // one Now Playing at most, on top
		if (g_views[i]->IsNowPlaying())
			g_views.erase(g_views.begin() + i);
	nav::Push(MakeNowPlaying());
}

void UpdateViews(WORD pressed)
{
	const ViewPtr view = g_views.back(); // kept alive if it replaces itself
	if ((pressed & XINPUT_GAMEPAD_START) && jukebox::Active()) {
		OpenNowPlaying();
		return;
	}
	if (g_menu >= 0) {
		const std::vector<int> order = RailOrder();
		const int last = static_cast<int>(order.size()) - 1;
		g_menu = Clamp(g_menu, 0, last); // the music may have ended
		const int before = g_menu;
		if (pressed & XINPUT_GAMEPAD_DPAD_UP)
			g_menu = Clamp(g_menu - 1, 0, last);
		if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
			g_menu = Clamp(g_menu + 1, 0, last);
		if (g_menu != before)
			sfx::Play("btn_Focus");
		if (pressed & (XINPUT_GAMEPAD_DPAD_RIGHT | XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_BACK))
			g_menu = -1;
		if (pressed & XINPUT_GAMEPAD_A) {
			sfx::Play("btn_selectG");
			const int entry = order[g_menu];
			g_menu = -1;
			if (entry == kRailExit)
				g_exit = true;
			else if (entry == kRailPlaying)
				OpenNowPlaying();
			else
				Choose(entry);
		}
		return;
	}
	// Y: straight to search, from anywhere but the player and search itself
	const int search = static_cast<int>(RailNames().size()) - 2;
	if ((pressed & XINPUT_GAMEPAD_Y) && !view->OwnHints() && !view->HasMenu() && g_current != search) {
		Choose(search);
		return;
	}
	// Back opens the side menu; so does Left at a screen's left edge. B is only ever Back or Close.
	if (view->HasRail() && !view->HasMenu() &&
		((pressed & XINPUT_GAMEPAD_BACK) || ((pressed & XINPUT_GAMEPAD_DPAD_LEFT) && view->AtLeftEdge()))) {
		g_menu = RailPlace(RailOrder(), g_current);
		return;
	}
	const size_t depth = g_views.size();
	const View *top = view.get();
	const int cursor = view->Cursor();
	const bool menu = view->HasMenu();
	view->Update(pressed);
	if (view->OwnHints() || (g_views.size() == depth && g_views.back().get() != top))
		return;
	if (g_views.size() != depth || g_views.back().get() != top)
		return; // nav::Push and Pop play their own
	const bool arrow = (pressed & (XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN | XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_DPAD_RIGHT)) != 0;
	if (arrow && view->Cursor() != cursor) {
		if (view->Typing())
			sfx::Play("dash_vk_focus");
		else if (view->PlainMoves())
			sfx::Play("btn_Focus");
		else if (pressed & XINPUT_GAMEPAD_DPAD_UP)
			sfx::Play("dash_snd_channelup");
		else if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
			sfx::Play("dash_snd_channeldown");
		else
			sfx::Play("dash_slot_roll_on");
	} else if (view->OwnSounds()) {
		return;
	} else if ((pressed & XINPUT_GAMEPAD_A) && !view->Typing()) {
		sfx::Play("snd_buttonselect");
	} else if ((pressed & XINPUT_GAMEPAD_B) && menu && !view->HasMenu()) {
		sfx::Play("snd_buttonback");
	}
}

void UpdatePin(WORD pressed)
{
	int column = g_key % 3, row = g_key / 3;
	if (pressed & XINPUT_GAMEPAD_DPAD_LEFT)
		column = Clamp(column - 1, 0, 2);
	if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT)
		column = Clamp(column + 1, 0, 2);
	if (pressed & XINPUT_GAMEPAD_DPAD_UP)
		row = Clamp(row - 1, 0, 3);
	if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
		row = Clamp(row + 1, 0, 3);
	g_key = row * 3 + column;
	if (pressed & XINPUT_GAMEPAD_B) {
		g_error.clear();
		Show(kProfiles);
		return;
	}
	if ((pressed & XINPUT_GAMEPAD_X) && !g_digits.empty())
		g_digits.erase(g_digits.size() - 1);
	if (!(pressed & XINPUT_GAMEPAD_A))
		return;
	if (g_key == 9) { // delete
		if (!g_digits.empty())
			g_digits.erase(g_digits.size() - 1);
	} else if (g_key != 11 && g_digits.size() < 4) {
		g_digits += g_key == 10 ? '0' : static_cast<char>('1' + g_key);
		g_error.clear();
		if (g_digits.size() == 4)
			SwitchTo(g_profiles[g_choice], g_digits);
	}
}

// --- drawing ---------------------------------------------------------------------------------------------------------

void Mark(int centre, int y)
{
	if (ui::Logo(ui::kLogoLarge, centre - 150, y - 12))
		return;
	const int width = ui::Width(ui::kSemi36, "PlexBOX");
	int x = centre - width / 2;
	x += ui::Text(ui::kSemi36, x, y, kText, "Plex");
	ui::Text(ui::kSemi36, x, y, kAccent, "BOX");
}

void DrawBusy()
{
	Mark(960, 390);
	ui::Spinner(960, 520);
	Centred(ui::kRegular28, 600, kDim, g_busy);
}

void DrawWelcome()
{
	Mark(960, 250);
	Centred(ui::kSemi64, 330, kText, "Sign in to plex.tv");
	Centred(ui::kRegular28, 430, kDim, "Sign in once. Your server is found for you.");
	Button(530, 540, 860, 100, "Use a code on your phone or computer", g_choice == 0);
	Button(530, 668, 860, 100, "Type email and password", g_choice == 1);
	if (!g_error.empty())
		ui::Paragraph(ui::kRegular28, 530, 820, 860, 3, 40, 0xFFFF8A7A, g_error);
}

void DrawLink()
{
	Mark(960, 190);
	Centred(ui::kSemi64, 270, kText, "Link this Xbox");
	Centred(ui::kRegular28, 372, kDim, "On your phone or computer go to plex.tv/link and enter:");
	ui::Rect(580, 450, 760, 230, kPanel, 24);
	const int gap = 34; // the code, letter-spaced
	int width = -gap;
	for (size_t i = 0; i < g_code.size(); ++i)
		width += ui::Width(ui::kBold150, g_code.substr(i, 1)) + gap;
	int x = 960 - width / 2;
	for (size_t i = 0; i < g_code.size(); ++i)
		x += ui::Text(ui::kBold150, x, 450 + (230 - ui::LineHeight(ui::kBold150)) / 2, kText, g_code.substr(i, 1)) + gap;
	ui::Spinner(960, 760);
	Centred(ui::kRegular28, 830, kDim, "Waiting for you\xE2\x80\xA6");
}

D3DCOLOR Colour(const std::string &name)
{
	static const D3DCOLOR colours[] = { 0xFF5B6CFF, 0xFFE0567A, 0xFF2BA98B, 0xFFB56CE0, 0xFFD9822B, 0xFF3A8FD0 };
	unsigned sum = 0;
	for (size_t i = 0; i < name.size(); ++i)
		sum = sum * 31 + static_cast<unsigned char>(name[i]);
	return colours[sum % 6];
}

void Avatar(const plex::Profile &p, int x, int y, int size)
{
	ui::Rect(x, y, size, size, Colour(p.title), size / 2);
	IDirect3DTexture9 *picture = 0;
	if (p.thumb.compare(0, 8, "https://") == 0)
		picture = pictures::Get("", "", p.thumb, size, size);
	if (picture) {
		ui::Image(x, y, size, size, picture, size / 2);
	} else if (!p.title.empty()) {
		std::string initial = p.title.substr(0, 1);
		if (initial[0] >= 'a' && initial[0] <= 'z')
			initial[0] -= 32;
		Centred(ui::kBold96, y + (size - ui::LineHeight(ui::kBold96)) / 2, 0xFFFFFFFF, initial, x + size / 2);
	}
}

void DrawProfiles()
{
	Mark(960, 190);
	Centred(ui::kSemi64, 270, kText, "Who\xE2\x80\x99s watching?");
	const int count = static_cast<int>(g_profiles.size());
	const int size = 220, step = 284;
	const int shown = count < 6 ? count : 6;
	const int first = Clamp(g_choice - 5, 0, count - shown);
	int x = 960 - (shown * step - (step - size)) / 2;
	for (int i = first; i < first + shown; ++i, x += step) {
		const plex::Profile &p = g_profiles[i];
		const bool focused = i == g_choice;
		if (focused) {
			ui::Glow(x - 7, 443, size + 14, size + 14, size / 2 + 7, 44, 0xA0F0A81C);
			ui::Rect(x - 7, 443, size + 14, size + 14, kAccent, size / 2 + 7);
		}
		Avatar(p, x, 450, size);
		Centred(ui::kSemi30, 700, focused ? kText : kDim, p.title, x + size / 2);
		if (p.has_pin)
			Centred(ui::kRegular24, 745, kDim, "PIN", x + size / 2);
	}
	if (!g_error.empty())
		Centred(ui::kRegular28, 850, 0xFFFF8A7A, g_error);
}

void DrawPin()
{
	const plex::Profile &p = g_profiles[g_choice];
	const DWORD since = GetTickCount() - g_shake;
	const int shake = since < 350 ? ((since / 70) % 2 ? 24 : -24) : 0;
	Centred(ui::kSemi36, 150, kText, "Enter the PIN for " + p.title);
	for (int i = 0; i < 4; ++i) {
		const int x = 960 - (4 * 34 + 3 * 30) / 2 + i * 64 + shake;
		if (i < static_cast<int>(g_digits.size()))
			ui::Rect(x, 240, 34, 34, kAccent, 17);
		else
			ui::Ring(x, 240, 34, 34, 17, 4, kDim);
	}
	static const char *const keys[12] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "Delete", "0", "" };
	for (int i = 0; i < 12; ++i) {
		if (keys[i][0])
			Button(690 + (i % 3) * 186, 340 + (i / 3) * 122, 168, 104, keys[i], i == g_key);
	}
	if (!g_error.empty())
		Centred(ui::kRegular28, 860, 0xFFFF8A7A, g_error);
}

void DrawServers()
{
	Mark(960, 190);
	Centred(ui::kSemi64, 270, kText, "Choose your server");
	const int count = static_cast<int>(g_servers.size());
	const int first = Clamp(g_choice - 3, 0, count > 4 ? count - 4 : 0);
	for (int i = first; i < count && i < first + 4; ++i)
		Button(530, 420 + (i - first) * 128, 860, 100, g_servers[i].name, i == g_choice);
}

// The closed rail and the open menu are the same icons: opening moves each one (and its label) to its place in the menu
// while the panel grows behind them. `open` runs 0 (closed) to 1 (open).
void DrawRail()
{
	const std::vector<std::string> real = RailNames(); // RailIcon counts from the end of these, so it gets them as they are
	const std::vector<int> order = RailOrder();
	const int count = static_cast<int>(order.size());
	std::vector<std::string> names;
	for (int i = 0; i < count; ++i)
		names.push_back(order[i] == kRailExit ? "Exit to Dashboard" : order[i] == kRailPlaying ? "Now Playing" : real[order[i]]);
	const int here_place = RailPlace(order, g_current);
	const float t = EaseOut(g_rail_open);
	static int shown = 0; // where the menu's highlight was, so it stays there while the menu closes
	if (g_menu >= 0)
		shown = g_menu;
	else if (g_rail_open <= 0)
		shown = here_place;
	const int sel = Clamp(shown, 0, count - 1);
	const int top = 540 - count * 46;
	// the open menu's entries are centred up and down, but stay below the logo
	int first = (1080 - (count * 96 - 16)) / 2;
	if (first < 112)
		first = 112;
	if (t > 0) {
		ui::Rect(0, 0, 1920, 1080, static_cast<D3DCOLOR>(0xAA * t) << 24);
		ui::Rect(0, 0, static_cast<int>(144 + 316 * t + 0.5f), 1080, (static_cast<D3DCOLOR>(0xFF * t) << 24) | (kPanel & 0x00FFFFFF));
		ui::Layer(t, 0, 0);
		if (!ui::Logo(ui::kLogoWordmark, 40, 34))
			ui::Text(ui::kSemi30, 40, 46, kDim, "PlexBOX", 380);
		ui::Layer(1, 0, 0);
	}
	if (t < 1) { // the closed rail has room for the X only
		ui::Layer(1 - t, 0, 0);
		ui::Logo(ui::kLogoMark, 50, 24);
		ui::Layer(1, 0, 0);
	}
	const int closed_y = top + here_place * 92, open_y = first + sel * 96;
	if (t > 0 && sel != here_place) { // the place you are, behind the highlight
		ui::Layer(t, 0, 0);
		ui::Rect(24, first + here_place * 96, 412, 80, kSecContainer, 16);
		ui::Layer(1, 0, 0);
	}
	{
		const int y0 = closed_y + 8, y1 = open_y;
		const int w = static_cast<int>(84 + 328 * t + 0.5f), h = static_cast<int>(46 + 34 * t + 0.5f);
		ui::Rect(static_cast<int>(30 - 6 * t + 0.5f), static_cast<int>(y0 + (y1 - y0) * t + 0.5f), w, h,
			Mix(kSecContainer, kAccent, t), static_cast<int>(23 - 7 * t + 0.5f));
	}
	for (int i = 0; i < count; ++i) {
		const bool focused = i == sel, here = i == here_place;
		const D3DCOLOR closed_ink = here ? kOnSecContainer : kSoft;
		const D3DCOLOR open_ink = focused ? kAccentInk : here ? kOnSecContainer : kSoft;
		const D3DCOLOR ink = Mix(closed_ink, open_ink, t);
		const int cx = static_cast<int>(72 + 4 * t + 0.5f);
		const int cy = static_cast<int>((top + i * 92 + 31) + ((first + i * 96 + 40) - (top + i * 92 + 31)) * t + 0.5f);
		ui::Icon(cx, cy, ink, order[i] == kRailExit ? ui::kIconExit : order[i] == kRailPlaying ? ui::kIconAlbum
			: RailIcon(order[i], real));
		if (t < 1) { // the small label under the icon fades out as the full one slides in beside it
			ui::Layer(1 - t, static_cast<int>(52 * t), 0);
			std::string small = order[i] == kRailExit ? "Exit" : order[i] == kRailPlaying ? "Playing" : names[i];
			if (ui::Width(ui::kRegular24, small) > 136 && small.find(' ') != std::string::npos)
				small = small.substr(0, small.find(' ')); // "Music Videos" is "Music" under its icon
			const int w = ui::Width(ui::kRegular24, small);
			ui::Text(ui::kRegular24, 72 - (w < 136 ? w : 136) / 2, top + i * 92 + 56, here ? kText : kDim, small, 136);
			ui::Layer(1, 0, 0);
		}
		if (t > 0) {
			ui::Layer(t, static_cast<int>((t - 1.0f) * 40), 0);
			ui::Text(ui::kSemi30, 124, first + i * 96 + (80 - ui::LineHeight(ui::kSemi30)) / 2, open_ink, names[i], 300);
			ui::Layer(1, 0, 0);
		}
	}
}

// The flat bar the hints sit on; what scrolls past stops at its edge.
void DrawBar()
{
	ui::Gradient(0, 1002, 1920, 12, 0x00000000, 0xAA000000, false);
	ui::Rect(0, 1014, 1920, 66, kPanel);
	ui::Rect(0, 1014, 1920, 1, 0x14FFFFFF);
}

void DrawViews(DWORD elapsed)
{
	const ViewPtr view = g_views.back();
	if (view.get() != g_drawn_view) { // a new screen slides and fades in; coming back slides the other way
		g_enter = 0;
		g_enter_from = g_views.size() < g_drawn_depth ? -60 : 60;
		g_drawn_view = view.get();
	}
	g_drawn_depth = g_views.size();
	Approach(g_enter, true, elapsed, 260);
	Approach(g_rail_open, g_menu >= 0, elapsed, 180);

	if (g_enter < 1 && !view->OwnHints())
		ui::Layer(EaseOut(g_enter), static_cast<int>((1 - EaseOut(g_enter)) * g_enter_from), 0);
	view->Draw();
	ui::Layer(1, 0, 0);
	if (view->OwnHints())
		return; // the player: no menu over the video
	if (view->HasRail())
		DrawRail();
	std::vector<Hint> hints;
	if (g_rail_open > 0) { // the side menu is open: its one hint, on top of it
		const Hint choose = { 'A', "Select" }, close = { 'B', "Close Menu" };
		hints.push_back(choose);
		hints.push_back(close);
		DrawBar();
		DrawMiniPlayer();
		DrawHints(40, 1044, hints);
		return;
	}
	if (view->HasMenu()) { // a pop-up menu is open: only choosing and closing it
		const Hint choose = { 'A', "Select" }, close = { 'B', "Close" };
		hints.push_back(choose);
		hints.push_back(close);
		DrawBar();
		DrawMiniPlayer();
		DrawHints(40, 1044, hints);
		return;
	}
	view->Hints(hints);
	bool has_back = false;
	for (size_t i = 0; i < hints.size(); ++i)
		has_back = has_back || hints[i].button == 'B';
	const Hint back = { 'B', "Back" };
	if (!has_back && g_views.size() > 1) // the first screen has no B hint
		hints.push_back(back);
	const Hint menu = { 'K', "Menu" };
	if (view->HasRail() && !view->HasMenu())
		hints.push_back(menu);
	const Hint find = { 'Y', "Search" };
	if (g_current != static_cast<int>(RailNames().size()) - 2)
		hints.push_back(find);
	DrawBar();
	DrawMiniPlayer();
	DrawHints(40, 1044, hints);
}

// The hints on the sign-in screens.
void DrawAuthHints()
{
	std::vector<Hint> hints;
	const Hint select = { 'A', "Select" }, back = { 'B', "Back" }, erase = { 'X', "Delete" };
	if (g_screen == kWelcome || g_screen == kProfiles || g_screen == kPin || g_screen == kServers)
		hints.push_back(select);
	if (g_screen == kWelcome) {
		const Hint leave = { 'B', "Exit to Dashboard" };
		hints.push_back(leave);
	}
	if (g_screen == kLink || g_screen == kPin)
		hints.push_back(back);
	if (g_screen == kPin)
		hints.push_back(erase);
	DrawHints(40, 1044, hints);
}

} // namespace

Session g_session;

void Toast(const std::string &text)
{
	g_toast = text;
	g_toast_until = GetTickCount() + 2500;
}

namespace nav {

void Push(const ViewPtr &view)
{
	sfx::Play("dash_btn_Select");
	g_views.push_back(view);
}
void Root(const ViewPtr &view) { g_views.assign(1, view); }
void Pop()
{
	if (g_views.size() > 1) {
		sfx::Play("dash_btn_Back");
		g_views.pop_back();
	}
}
void SwitchProfile()
{
	jukebox::Stop();
	g_error.clear();
	LoadProfiles();
}
void ChooseServer()
{
	jukebox::Stop();
	g_server_id.clear();
	pictures::Clear();
	LoadServers();
}
void SignOut()
{
	jukebox::Stop();
	g_account_token.clear();
	g_profile_token.clear();
	g_server_id.clear();
	pictures::Clear();
	Save();
	Welcome("");
}

} // namespace nav

namespace app {

void Init(IDirect3DDevice9 *device)
{
	work::Start();
	Load();
	for (int i = 0; i < 4; ++i)
		g_apis[i].SetClientId(g_client_id);
	pictures::Init(device, g_apis);
	if (!visual::Init(device))
		Log("app: the visualiser could not be set up");
	g_session.apis = g_apis;
	g_session.client_id = g_client_id;
	if (g_account_token.empty())
		Welcome("");
	else if (!g_profile_token.empty())
		LoadServers();
	else
		LoadProfiles();
}

void Update(WORD pressed, DWORD controller)
{
	g_controller = controller;
	work::Pump(8); // pictures arrive already decoded, so filing them is cheap
	CheckKeyboard();
	if (g_typing)
		return;
	switch (g_screen) {
	case kWelcome:
		if (pressed & (XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN))
			g_choice = (pressed & XINPUT_GAMEPAD_DPAD_DOWN) ? 1 : 0;
		if (pressed & XINPUT_GAMEPAD_B)
			g_exit = true;
		else if (pressed & XINPUT_GAMEPAD_A) {
			g_error.clear();
			if (g_choice == 0)
				NewCode();
			else
				Ask(1);
		}
		break;
	case kLink:
		if (pressed & XINPUT_GAMEPAD_B)
			Welcome("");
		else
			PollCode();
		break;
	case kProfiles:
		if (pressed & XINPUT_GAMEPAD_DPAD_LEFT)
			g_choice = Clamp(g_choice - 1, 0, static_cast<int>(g_profiles.size()) - 1);
		if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT)
			g_choice = Clamp(g_choice + 1, 0, static_cast<int>(g_profiles.size()) - 1);
		if (pressed & XINPUT_GAMEPAD_A) {
			g_error.clear();
			if (g_profiles[g_choice].has_pin) {
				g_digits.clear();
				g_key = 0;
				Show(kPin);
			} else {
				SwitchTo(g_profiles[g_choice], "");
			}
		}
		break;
	case kPin:
		UpdatePin(pressed);
		break;
	case kServers:
		if (pressed & XINPUT_GAMEPAD_DPAD_UP)
			g_choice = Clamp(g_choice - 1, 0, static_cast<int>(g_servers.size()) - 1);
		if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
			g_choice = Clamp(g_choice + 1, 0, static_cast<int>(g_servers.size()) - 1);
		if (pressed & XINPUT_GAMEPAD_A)
			ReachServer(g_servers[g_choice]);
		break;
	case kHome:
		jukebox::Update();
		UpdateViews(pressed);
		if (WantsNowPlaying())
			OpenNowPlaying();
		break;
	default:
		break;
	}
}

bool WantsExit()
{
	return g_exit;
}

void Draw()
{
	++g_frame;
	pictures::NextFrame();
	const DWORD now = GetTickCount();
	const DWORD elapsed = now - g_drawn_at;
	g_drawn_at = now;
	if (g_screen != g_drawn_screen) {
		if (g_screen != kHome) {
			g_enter = 0;
			g_drawn_view = 0;
		}
		g_drawn_screen = g_screen;
	}
	if (g_screen != kHome) {
		Approach(g_enter, true, elapsed, 260);
		ui::Layer(EaseOut(g_enter), 0, static_cast<int>((1 - EaseOut(g_enter)) * 30));
	}
	switch (g_screen) {
	case kBusy: DrawBusy(); break;
	case kWelcome: DrawWelcome(); break;
	case kLink: DrawLink(); break;
	case kProfiles: DrawProfiles(); break;
	case kPin: DrawPin(); break;
	case kServers: DrawServers(); break;
	case kHome: DrawViews(elapsed); break;
	}
	ui::Layer(1, 0, 0);
	if (g_screen != kHome)
		DrawAuthHints();
	if (now < g_toast_until) { // over everything, the player included
		const int w = ui::Width(ui::kRegular28, g_toast) + 56; // a Material snackbar, bottom left, above the hints
		ui::Glow(40, 920, w, 72, 12, 24, 0xB0000000);
		ui::Rect(40, 920, w, 72, kText, 12);
		ui::Text(ui::kRegular28, 68, 920 + (72 - ui::LineHeight(ui::kRegular28)) / 2, 0xFF2F3036, g_toast);
	}
}

} // namespace app
