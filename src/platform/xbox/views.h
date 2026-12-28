// What the signed-in screens share: the view stack, the side rail, cards and buttons.
#pragma once
#include <xtl.h>
#include <memory>
#include <string>
#include <vector>

#include "pictures.h"
#include "plex.h"
#include "ui.h"
#include "work.h"

// The mock-up's colours: a Material 3 dark scheme seeded from the amber accent.
const D3DCOLOR kAccent = 0xFFF0A81C;
const D3DCOLOR kAccentInk = 0xFF2B1D00;
const D3DCOLOR kBackground = 0xFF111318;
const D3DCOLOR kPanel = 0xFF1D1F25;
const D3DCOLOR kPanel2 = 0xFF2B2D34;
const D3DCOLOR kSecContainer = 0xFF52432A; // the current place in the menu, a chosen sort
const D3DCOLOR kOnSecContainer = 0xFFFBDFAE;
const D3DCOLOR kText = 0xFFE3E2E8;
const D3DCOLOR kSoft = 0xFFC9CAD3;
const D3DCOLOR kDim = 0xFFA2A5B1;
const D3DCOLOR kWarn = 0xFFFFB4AB;
const int kCardRadius = 16;

const int kPosterW = 236, kPosterH = 354, kWideW = 420, kWideH = 236;
const int kBackdropW = 1420, kBackdropH = 800;
const int kLeft = 176; // where content starts, right of the closed rail

// The server in use. Set on the drawing thread; worker jobs get copies.
struct Session {
	std::string base, token, client_id;
	std::vector<plex::Section> sections;
	plex::Api *apis; // one per worker thread
};
extern Session g_session;

// Every button down this frame, not only the new presses (for press and hold).
extern WORD g_held;

// The triggers as buttons, in bits XInput leaves unused.
const WORD kLeftTrigger = 0x0400, kRightTrigger = 0x0800;

// A button on the controller and what it does here.
struct Hint {
	char button; // A, B, X or Y; K Back, S Start, L LB and RB, T LT and RT
	const char *label;
};

struct View {
	// The hints shown bottom left. B is filled in by the app if the view leaves it out.
	virtual void Hints(std::vector<Hint> &hints) const
	{
		const Hint select = { 'A', "Select" };
		hints.push_back(select);
	}
	virtual bool OwnHints() const { return false; } // the player draws its own, with its controls
	virtual int Cursor() const { return 0; }        // changes whenever the highlight moves; drives the move sounds
	virtual bool PlainMoves() const { return false; } // buttons and lists: the plain Focus sound in every direction
	virtual bool Typing() const { return false; }   // the highlight is on an on-screen keyboard
	virtual bool HasMenu() const { return false; }  // a pop-up menu of its own is open: Back does not open the side menu
	virtual void Update(WORD pressed) = 0;
	virtual void Draw() = 0;
	// Views reached from the rail show it, and Back, or Left at their left edge, opens it.
	virtual bool HasRail() const { return false; }
	virtual bool IsNowPlaying() const { return false; }
	virtual bool OwnSounds() const { return false; } // plays its own for A and B (A acts when let go)
	virtual bool AtLeftEdge() const { return true; }
	virtual ~View() {}
};
typedef std::shared_ptr<View> ViewPtr;

namespace nav {
void Push(const ViewPtr &view); // B comes back from it
void Root(const ViewPtr &view); // replaces everything: a rail destination
void Pop();
void SwitchProfile();
void ChooseServer();
void SignOut();
} // namespace nav

ViewPtr MakeHome();
ViewPtr MakeLibrary(const plex::Section &section);
ViewPtr MakeDetails(const plex::Item &item);
ViewPtr MakeShow(const std::string &show_key, const std::string &season_key);
ViewPtr MakeSearch();
ViewPtr MakeSettings();
ViewPtr MakePlayer(const plex::Item &item, int start_ms);
ViewPtr MakeMusic(const plex::Section &section);
ViewPtr MakeAlbum(const plex::Music &album); // or a playlist
ViewPtr MakeArtist(const plex::Music &artist);
ViewPtr MakeNowPlaying();
// The right view for a chosen card.
void Open(const plex::Item &item);
void Toast(const std::string &text);

int Clamp(int value, int low, int high);
// Moves a scroll position towards where it should be, ending exactly there; the result is a whole pixel.
int Ease(float &position, int target);
void Centred(ui::Font font, int y, D3DCOLOR colour, const std::string &text, int centre = 960);
// icon: a ui::IconCode before the label, or 0.
void Button(int x, int y, int w, int h, const std::string &label, bool focused, bool selected = false, int icon = 0);
const int kIconRoom = 54; // what an icon and its gap add to a label's width
void Focus(int x, int y, int w, int h, int radius, const std::string &id); // the ring and glow behind a focused box
// Round coloured controller buttons with their labels, from x, centred on y.
void DrawHints(int x, int y, const std::vector<Hint> &hints);
// Moves t towards 0 or 1 over `ms`, given the time since the last frame.
void Approach(float &t, bool up, DWORD elapsed, int ms);
D3DCOLOR Mix(D3DCOLOR a, D3DCOLOR b, float t); // a at 0, b at 1, each channel
float EaseOut(float t);
// A pop-up menu: rows as tall and round as the buttons, a panel round enough to hug them.
int PopMenuHeight(int rows);
// icons (optional): a ui::IconCode for each row, shown before its text.
void PopMenu(int x, int y, int w, const std::vector<std::string> &rows, int focused,
	const std::vector<int> *icons = 0);
// A poster or landscape card with its two lines of text. Not scaled when focused, so artwork stays 1:1.
void Card(const plex::Item &item, bool wide, int x, int y, bool focused);
// Hides what has scrolled left under the side icons, from y for h pixels.
void RailShade(int y, int h);
// The fading artwork behind home and detail screens.
void Backdrop(const std::string &path);
// The small player in the bottom bar, while there is music.
void DrawMiniPlayer();
bool WantsNowPlaying(); // a music screen started a song and the player should open (asked once)
