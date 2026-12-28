// The music screens: the library, an album or playlist, an artist, Now Playing, and the small player in the bottom bar.
// Layout as in mockup/music/index.html.
#include <xtl.h>
#include <math.h>
#include <stdio.h>
#include <functional>
#include <vector>

#include "jukebox.h"
#include "log.h"
#include "sfx.h"
#include "views.h"
#include "visual.h"

namespace {

typedef std::vector<plex::Music> Songs;

// ---- lists from the server -------------------------------------------------------------------------------------------

struct List {
	std::string path, error;
	Songs items;
	int total, page; // total: -1 until the first page is in
	bool asked, capped, played_only;
	List() : total(-1), page(60), asked(false), capped(false), played_only(false) {}
};
typedef std::shared_ptr<List> ListPtr;

ListPtr NewList(const std::string &path, int page = 60, bool capped = false)
{
	ListPtr list(new List);
	list->path = path;
	list->page = page;
	list->capped = capped; // one page only
	return list;
}

void Load(const ListPtr &list)
{
	if (list->asked || (list->total >= 0 && static_cast<int>(list->items.size()) >= list->total) || !list->error.empty())
		return;
	list->asked = true;
	const std::string base = g_session.base, token = g_session.token, path = list->path;
	const int start = static_cast<int>(list->items.size()), count = list->page;
	work::Post(0, [=](int worker) -> work::Done {
		Songs items;
		std::string error;
		int total = 0;
		const bool ok = g_session.apis[worker].MusicList(base, token, path, start, count, items, total, error);
		return [=]() {
			list->asked = false;
			if (!ok) {
				list->error = "Could not load: " + error;
				return;
			}
			for (size_t i = 0; i < items.size(); ++i)
				if (!list->played_only || items[i].played)
					list->items.push_back(items[i]);
			const int here = static_cast<int>(list->items.size());
			list->total = list->capped || items.empty() || total < here ? here : total;
			Log("music: %d of %d listed", here, list->total);
		};
	});
}

// More of the list when the highlight nears its end.
void Near(const ListPtr &list, int at)
{
	if (at + 18 >= static_cast<int>(list->items.size()))
		Load(list);
}

std::string SongsPath(const plex::Music &m)
{
	if (m.type == "playlist")
		return "/playlists/" + m.key + "/items";
	return "/library/metadata/" + m.key + (m.type == "artist" ? "/allLeaves" : "/children");
}

// All the songs of an artist, album or playlist (up to 500), then `then`.
void WithSongs(const plex::Music &m, const std::function<void(const Songs &)> &then)
{
	const std::string base = g_session.base, token = g_session.token, path = SongsPath(m);
	work::Post(0, [=](int worker) -> work::Done {
		Songs items;
		std::string error;
		int total = 0;
		const bool ok = g_session.apis[worker].MusicList(base, token, path, 0, 500, items, total, error);
		return [=]() {
			if (ok && !items.empty())
				then(items);
			else
				Toast(ok ? "There are no songs here" : "Could not load: " + error);
		};
	});
}

// ---- drawing ---------------------------------------------------------------------------------------------------------

std::string Clock(int ms)
{
	char text[16];
	sprintf_s(text, "%d:%02d", ms / 60000, (ms / 1000) % 60);
	return text;
}

std::string Number(int n, const char *what)
{
	char text[48];
	sprintf_s(text, "%d %s%s", n, what, n == 1 ? "" : "s");
	return text;
}

const char *const kDot = "  \xC2\xB7  ";

void Add(std::string &line, const std::string &part)
{
	if (!part.empty())
		line += (line.empty() ? "" : kDot) + part;
}

std::string Under(const plex::Music &m) // the second line of a card
{
	if (m.type == "album")
		return m.artist;
	if (m.type == "playlist")
		return Number(m.count, "song");
	return m.genre;
}

void Art(const std::string &thumb, int x, int y, int size, int radius)
{
	ui::Rect(x, y, size, size, kPanel, radius);
	D3DCOLOR tint;
	IDirect3DTexture9 *art = thumb.empty() ? 0 : pictures::Get(g_session.base, g_session.token, thumb, size, size, &tint);
	if (art)
		ui::Image(x, y, size, size, art, radius, tint);
}

void MusicCard(const plex::Music &m, int x, int y, int size, bool focused)
{
	const bool round = m.type == "artist";
	const int radius = round ? size / 2 : kCardRadius;
	if (focused)
		Focus(x, y, size, size, radius, m.key);
	Art(m.thumb, x, y, size, radius);
	const std::string under = Under(m);
	if (round) {
		const int w = ui::Width(ui::kRegular24, m.title);
		ui::Text(ui::kRegular24, w < size ? x + (size - w) / 2 : x, y + size + 14, focused ? kText : kSoft, m.title, size);
		const int u = ui::Width(ui::kRegular24, under);
		ui::Text(ui::kRegular24, u < size ? x + (size - u) / 2 : x, y + size + 46, kDim, under, size);
		return;
	}
	ui::Text(ui::kRegular24, x, y + size + 14, focused ? kText : kSoft, m.title, size);
	ui::Text(ui::kRegular24, x, y + size + 46, kDim, under, size);
}

// Three bars that move while the song sounds.
void Bars(int x, int y, bool moving)
{
	static const float speed[3] = { 0.0070f, 0.0104f, 0.0087f };
	const DWORD now = GetTickCount();
	for (int i = 0; i < 3; ++i) {
		const int h = moving ? 8 + static_cast<int>(20 * fabsf(sinf(now * speed[i] + i * 2.0f))) : 10;
		ui::Rect(x + i * 10, y + 28 - h, 6, h, kAccent, 3);
	}
}

// Rows of songs. thumb: with the album art (and names), else with the track number. selected -1: none.
void SongRows(const Songs &songs, int x, int y, int w, int rows, int selected, int &first, bool thumb)
{
	const int count = static_cast<int>(songs.size());
	if (selected >= 0) {
		if (selected < first)
			first = selected;
		if (selected > first + rows - 2)
			first = selected - rows + 2;
	}
	first = Clamp(first, 0, count > rows ? count - rows : 0);
	const plex::Music *now = jukebox::Current();
	for (int i = first; i < count && i < first + rows; ++i) {
		const plex::Music &m = songs[i];
		const int top = y + (i - first) * 78;
		const bool on = now && now->key == m.key;
		if (i == selected) {
			Focus(x, top, w, 74, 20, m.key);
			ui::Rect(x, top, w, 74, kPanel2, 20);
		}
		if (thumb) {
			Art(m.thumb, x + 14, top + 8, 58, 8);
		} else if (!on) {
			char number[16];
			sprintf_s(number, "%d", m.index);
			ui::Text(ui::kRegular28, x + 30, top + (74 - ui::LineHeight(ui::kRegular28)) / 2, kDim, number);
		}
		if (on) {
			if (thumb)
				ui::Rect(x + 14, top + 8, 58, 58, 0x90000000, 8);
			Bars(x + 28, top + 22, !jukebox::Paused());
		}
		ui::Text(ui::kRegular28, x + 96, top + (thumb ? 6 : (74 - ui::LineHeight(ui::kRegular28)) / 2), on ? kAccent : kText,
			m.title, w - 260);
		if (thumb) {
			std::string from = m.artist;
			Add(from, m.album);
			ui::Text(ui::kRegular24, x + 96, top + 40, kDim, from, w - 260);
		}
		const std::string length = Clock(m.duration_ms);
		ui::Text(ui::kRegular24, x + w - 28 - ui::Width(ui::kRegular24, length), top + (74 - ui::LineHeight(ui::kRegular24)) / 2,
			kDim, length);
	}
}

// Artwork, far out of focus, to the right of a screen's heading.
void Glow(const std::string &thumb)
{
	D3DCOLOR tint;
	IDirect3DTexture9 *art = thumb.empty() ? 0 : pictures::Get(g_session.base, g_session.token, thumb, 48, 48, &tint);
	if (art)
		ui::Blurred(920, 0, 1000, 800, art, 0x80FFFFFF);
	ui::Gradient(920, 0, 600, 800, kBackground, kBackground & 0x00FFFFFF, true);
	ui::Gradient(920, 320, 1000, 480, kBackground & 0x00FFFFFF, kBackground, false);
}

// ---- hold A, and the pop-up menu --------------------------------------------------------------------------------------

// 1 when A is let go quickly, 2 once it has been held half a second.
struct Hold {
	bool waiting;
	DWORD since;
	Hold() : waiting(false), since(0) {}
	int Update(WORD pressed)
	{
		if (pressed & XINPUT_GAMEPAD_A) {
			waiting = true;
			since = GetTickCount();
		}
		if (!waiting)
			return 0;
		if (!(g_held & XINPUT_GAMEPAD_A)) {
			waiting = false;
			return 1;
		}
		if (GetTickCount() - since >= 500) {
			waiting = false;
			return 2;
		}
		return 0;
	}
};

struct Popup {
	std::vector<std::string> rows;
	std::vector<int> icons;
	std::vector<std::function<void()> > actions;
	int at;
	bool open;
	Popup() : at(0), open(false) {}
	void Start()
	{
		rows.clear();
		icons.clear();
		actions.clear();
		at = 0;
		open = true;
		sfx::Play("snd_buttonselect");
	}
	void Row(int icon, const std::string &name, const std::function<void()> &action)
	{
		icons.push_back(icon);
		rows.push_back(name);
		actions.push_back(action);
	}
	void Update(WORD pressed)
	{
		const int last = static_cast<int>(rows.size()) - 1, before = at;
		if (pressed & XINPUT_GAMEPAD_DPAD_UP)
			at = Clamp(at - 1, 0, last);
		if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
			at = Clamp(at + 1, 0, last);
		if (at != before)
			sfx::Play("btn_Focus");
		if (pressed & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_BACK)) {
			open = false;
			sfx::Play("snd_buttonback");
		} else if (pressed & XINPUT_GAMEPAD_A) {
			open = false;
			const std::function<void()> action = actions[at]; // it may replace this menu
			action();
		}
	}
	void Draw() const
	{
		if (!open)
			return;
		const int h = PopMenuHeight(static_cast<int>(rows.size()));
		ui::Rect(0, 0, 1920, 1014, 0x90000000);
		PopMenu(670, (1014 - h) / 2, 580, rows, at, &icons);
	}
};

void ShowPlayer();

void SongMenu(Popup &menu, const plex::Music &m)
{
	menu.Start();
	menu.Row(ui::kIconPlay, "Play now", [m]() { jukebox::Play(Songs(1, m), 0, false); });
	menu.Row(ui::kIconNext, "Play next", [m]() {
		jukebox::PlayNext(m);
		Toast("Playing next: " + m.title);
	});
	menu.Row(ui::kIconQueue, "Add to queue", [m]() {
		jukebox::Add(Songs(1, m));
		Toast("Added to the queue");
	});
	if (!m.album_key.empty())
		menu.Row(ui::kIconAlbum, "Go to album", [m]() {
			plex::Music album;
			album.type = "album";
			album.key = m.album_key;
			album.title = m.album;
			album.artist = m.artist;
			album.artist_key = m.artist_key;
			album.thumb = m.thumb;
			nav::Push(MakeAlbum(album));
		});
	if (!m.artist_key.empty())
		menu.Row(ui::kIconPerson, "Go to artist", [m]() {
			plex::Music artist;
			artist.type = "artist";
			artist.key = m.artist_key;
			artist.title = m.artist;
			nav::Push(MakeArtist(artist));
		});
}

void PlayAll(const plex::Music &m, bool shuffle)
{
	WithSongs(m, [shuffle](const Songs &songs) {
		jukebox::Play(songs, 0, shuffle);
		ShowPlayer();
	});
}

void CollectionMenu(Popup &menu, const plex::Music &m)
{
	menu.Start();
	menu.Row(ui::kIconPlay, "Play", [m]() { PlayAll(m, false); });
	menu.Row(ui::kIconShuffle, "Shuffle", [m]() { PlayAll(m, true); });
	menu.Row(ui::kIconQueue, "Add to queue", [m]() {
		WithSongs(m, [](const Songs &songs) {
			jukebox::Add(songs);
			Toast("Added to the queue");
		});
	});
	if (m.type == "album" && !m.artist_key.empty())
		menu.Row(ui::kIconPerson, "Go to artist", [m]() {
			plex::Music artist;
			artist.type = "artist";
			artist.key = m.artist_key;
			artist.title = m.artist;
			nav::Push(MakeArtist(artist));
		});
}

void OpenMusic(const plex::Music &m)
{
	nav::Push(m.type == "artist" ? MakeArtist(m) : MakeAlbum(m));
}

// ---- the library ------------------------------------------------------------------------------------------------------

enum { kForYou, kArtists, kAlbums, kPlaylists, kSongs, kTabs };
const char *const kTabNames[kTabs] = { "For you", "Artists", "Albums", "Playlists", "Songs" };
const char *const kRowNames[4] = { "Recently Played", "Recently Added", "Your Playlists", "Artists" };
const int kRowStep = 440, kCard = 260, kCardStep = 288;

class MusicView : public View {
public:
	explicit MusicView(const plex::Section &section) : tab_(kForYou), row_(0), selected_(0), first_(0), in_chips_(false),
		slide_(0), grid_scroll_(0)
	{
		const std::string all = "/library/sections/" + section.key + "/all?type=";
		rows_[0] = NewList(all + "9&sort=lastViewedAt:desc", 30, true);
		rows_[0]->played_only = true;
		rows_[1] = NewList(all + "9&sort=addedAt:desc", 30, true);
		rows_[2] = NewList("/playlists?playlistType=audio");
		rows_[3] = NewList(all + "8&sort=titleSort");
		albums_ = NewList(all + "9&sort=titleSort");
		songs_ = NewList(all + "10&sort=titleSort");
		for (int i = 0; i < 4; ++i) {
			Load(rows_[i]);
			column_[i] = 0;
			across_[i] = 0;
		}
	}

	bool HasRail() const { return true; }
	bool HasMenu() const { return menu_.open; }
	bool OwnSounds() const { return true; }
	int Cursor() const { return in_chips_ ? 100000 + tab_ : tab_ == kForYou ? row_ * 10000 + column_[row_] : selected_; }
	bool PlainMoves() const { return in_chips_ || tab_ == kSongs; }
	bool AtLeftEdge() const
	{
		if (in_chips_)
			return tab_ == 0;
		if (tab_ == kForYou)
			return column_[row_] == 0;
		return tab_ == kSongs || selected_ % 6 == 0;
	}
	void Hints(std::vector<Hint> &hints) const
	{
		const Hint select = { 'A', "Select" }, tabs = { 'L', "Tabs" };
		hints.push_back(select);
		hints.push_back(tabs);
	}

	void Update(WORD pressed)
	{
		if (menu_.open) {
			menu_.Update(pressed);
			return;
		}
		if (pressed & (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER)) {
			Tab(tab_ + ((pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER) ? 1 : -1));
			in_chips_ = false;
			return;
		}
		if (in_chips_) {
			if (pressed & XINPUT_GAMEPAD_DPAD_LEFT)
				Tab(tab_ - 1);
			if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT)
				Tab(tab_ + 1);
			if (pressed & (XINPUT_GAMEPAD_DPAD_DOWN | XINPUT_GAMEPAD_A))
				in_chips_ = false;
			return;
		}
		const int held = hold_.Update(pressed);
		if (tab_ == kForYou) {
			if (pressed & XINPUT_GAMEPAD_DPAD_UP) {
				const int up = Step(row_, -1);
				if (up == row_)
					in_chips_ = true;
				row_ = up;
			}
			if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
				row_ = Step(row_, 1);
			if (pressed & XINPUT_GAMEPAD_DPAD_LEFT)
				column_[row_] = column_[row_] > 0 ? column_[row_] - 1 : 0;
			if ((pressed & XINPUT_GAMEPAD_DPAD_RIGHT) && column_[row_] + 1 < static_cast<int>(rows_[row_]->items.size()))
				++column_[row_];
			Near(rows_[row_], column_[row_]);
			if (held && column_[row_] < static_cast<int>(rows_[row_]->items.size())) {
				const plex::Music m = rows_[row_]->items[column_[row_]];
				if (held == 1)
					OpenMusic(m);
				else
					CollectionMenu(menu_, m);
			}
			return;
		}
		const ListPtr list = Shown();
		const int count = static_cast<int>(list->items.size()), columns = tab_ == kSongs ? 1 : 6;
		if (pressed & XINPUT_GAMEPAD_DPAD_UP) {
			if (selected_ < columns)
				in_chips_ = true;
			else
				selected_ -= columns;
		}
		if (!count)
			return;
		if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
			selected_ = selected_ + columns < count ? selected_ + columns : count - 1;
		if (columns > 1 && (pressed & XINPUT_GAMEPAD_DPAD_LEFT))
			selected_ = Clamp(selected_ - 1, 0, count - 1);
		if (columns > 1 && (pressed & XINPUT_GAMEPAD_DPAD_RIGHT))
			selected_ = Clamp(selected_ + 1, 0, count - 1);
		selected_ = Clamp(selected_, 0, count - 1);
		Near(list, selected_);
		if (!held)
			return;
		const plex::Music m = list->items[selected_];
		if (tab_ == kSongs) {
			if (held == 1) {
				jukebox::Play(list->items, selected_, false);
				ShowPlayer();
			} else {
				SongMenu(menu_, m);
			}
		} else if (held == 1) {
			OpenMusic(m);
		} else {
			CollectionMenu(menu_, m);
		}
	}

	void Draw()
	{
		for (int i = 0; i < 2; ++i) // an empty row is passed over once its list is known
			if (row_ == i && rows_[i]->total == 0)
				row_ = Step(i, 1);
		if (tab_ == kForYou)
			DrawRows();
		else
			DrawList();
		// the tabs, over anything scrolled up under them
		if (tab_ != kForYou)
			ui::Rect(150, 0, 1770, 122, kBackground);
		int x = kLeft;
		for (int i = 0; i < kTabs; ++i) {
			const int w = ui::Width(ui::kSemi30, kTabNames[i]) + 56;
			Button(x, 40, w, 62, kTabNames[i], in_chips_ && tab_ == i, tab_ == i);
			x += w + 18;
		}
		menu_.Draw();
	}

private:
	void Tab(int tab)
	{
		tab = Clamp(tab, 0, kTabs - 1);
		if (tab == tab_)
			return;
		tab_ = tab;
		selected_ = first_ = 0;
		grid_scroll_ = 0;
		if (tab_ != kForYou)
			Load(Shown());
		sfx::Play("btn_Focus");
	}
	ListPtr Shown() const
	{
		return tab_ == kArtists ? rows_[3] : tab_ == kAlbums ? albums_ : tab_ == kPlaylists ? rows_[2] : songs_;
	}
	// The next row with something in it, or the same one.
	int Step(int from, int way) const
	{
		for (int i = from + way; i >= 0 && i < 4; i += way)
			if (rows_[i]->total != 0)
				return i;
		return from;
	}

	void DrawRows()
	{
		const Songs &current = rows_[row_]->items;
		if (column_[row_] < static_cast<int>(current.size())) {
			const plex::Music &m = current[column_[row_]];
			Glow(m.thumb);
			ui::Text(ui::kSemi64, kLeft, 130, kText, m.title, 1100);
			std::string line;
			if (m.type == "album") {
				Add(line, m.artist);
				if (m.year) {
					char year[16];
					sprintf_s(year, "%d", m.year);
					Add(line, year);
				}
				Add(line, m.genre);
			} else if (m.type == "playlist") {
				Add(line, "Playlist");
				Add(line, Number(m.count, "song"));
			} else {
				Add(line, m.genre);
			}
			ui::Text(ui::kRegular28, kLeft, 218, kDim, line, 1100);
		} else if (!rows_[row_]->error.empty()) {
			Centred(ui::kSemi36, 560, kText, rows_[row_]->error);
		} else {
			ui::Spinner(960, 600);
		}
		// every row is placed by how many shown rows are above it
		int before = 0;
		for (int i = 0; i < row_; ++i)
			before += rows_[i]->total != 0;
		const int offset = Ease(slide_, before * kRowStep);
		ui::ClipTop(282);
		int place = 0;
		for (int i = 0; i < 4; ++i) {
			if (rows_[i]->total == 0)
				continue;
			const int y = 308 + place++ * kRowStep - offset;
			if (i < row_ || y > 1014)
				continue;
			const Songs &items = rows_[i]->items;
			const int across = Ease(across_[i], column_[i] >= 5 ? (column_[i] - 4) * kCardStep : 0);
			ui::Text(ui::kSemi36, kLeft, y, i == row_ && !in_chips_ ? kText : kDim, kRowNames[i]);
			for (int c = 0; c < static_cast<int>(items.size()); ++c) {
				const int x = kLeft + c * kCardStep - across;
				if (x + kCard > 150 && x < 1920)
					MusicCard(items[c], x, y + 62, kCard, !in_chips_ && i == row_ && c == column_[i]);
			}
		}
		ui::Unclip();
		RailShade(354, 660);
	}

	void DrawList()
	{
		const ListPtr list = Shown();
		const int count = static_cast<int>(list->items.size());
		if (!count) {
			if (list->total < 0 && list->error.empty())
				ui::Spinner(960, 560);
			else
				Centred(ui::kSemi36, 540, kText, list->error.empty() ? "Nothing here" : list->error);
			return;
		}
		if (tab_ == kSongs) {
			SongRows(list->items, kLeft, 134, 1696, 11, in_chips_ ? -1 : selected_, first_, true);
			return;
		}
		const int row = selected_ / 6;
		const int offset = Ease(grid_scroll_, (row > 0 ? row - 1 : 0) * 360);
		for (int i = 0; i < count; ++i) {
			const int x = kLeft + (i % 6) * kCardStep, y = 140 + (i / 6) * 360 - offset;
			if (y > -300 && y < 1014)
				MusicCard(list->items[i], x, y, kCard, !in_chips_ && i == selected_);
		}
	}

	ListPtr rows_[4], albums_, songs_;
	int tab_, row_, column_[4], selected_, first_;
	bool in_chips_;
	float slide_, across_[4], grid_scroll_;
	Hold hold_;
	Popup menu_;
};

// ---- an album or playlist ---------------------------------------------------------------------------------------------

class AlbumView : public View {
public:
	explicit AlbumView(const plex::Music &m) : m_(m), songs_(NewList(SongsPath(m), 200)), button_(0), selected_(0), first_(0),
		in_list_(false)
	{
		Load(songs_);
	}

	bool HasRail() const { return true; }
	bool HasMenu() const { return menu_.open; }
	bool OwnSounds() const { return true; }
	int Cursor() const { return in_list_ ? 1000 + selected_ : button_; }
	bool PlainMoves() const { return true; }
	bool AtLeftEdge() const { return in_list_ || button_ == 0; }

	void Update(WORD pressed)
	{
		if (menu_.open) {
			menu_.Update(pressed);
			return;
		}
		const int count = static_cast<int>(songs_->items.size());
		const int held = hold_.Update(pressed);
		if (!in_list_) {
			if (pressed & XINPUT_GAMEPAD_DPAD_LEFT)
				button_ = Clamp(button_ - 1, 0, 2);
			if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT)
				button_ = Clamp(button_ + 1, 0, 2);
			if ((pressed & XINPUT_GAMEPAD_DPAD_DOWN) && count)
				in_list_ = true;
			if (held) {
				if (button_ == 2)
					CollectionMenu(menu_, m_);
				else
					PlayAll(m_, button_ == 1);
			}
		} else {
			if (pressed & XINPUT_GAMEPAD_DPAD_UP) {
				if (selected_ == 0)
					in_list_ = false;
				else
					--selected_;
			}
			if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
				selected_ = Clamp(selected_ + 1, 0, count - 1);
			Near(songs_, selected_);
			if (held && selected_ < count) {
				const plex::Music m = songs_->items[selected_];
				if (held == 1) {
					jukebox::Play(songs_->items, selected_, false);
					ShowPlayer();
				} else {
					SongMenu(menu_, m);
				}
			}
		}
		if (pressed & XINPUT_GAMEPAD_B)
			nav::Pop();
	}

	void Draw()
	{
		Glow(m_.thumb);
		Art(m_.thumb, kLeft, 96, 500, 20);
		ui::Text(ui::kSemi64, 740, 96, kText, m_.title, 1100);
		ui::Text(ui::kSemi30, 740, 184, kAccent, m_.type == "playlist" ? "Playlist" : m_.artist, 900);
		std::string line;
		if (m_.year) {
			char year[16];
			sprintf_s(year, "%d", m_.year);
			Add(line, year);
		}
		Add(line, m_.genre);
		const Songs &songs = songs_->items;
		if (songs_->total >= 0) {
			int ms = 0;
			for (size_t i = 0; i < songs.size(); ++i)
				ms += songs[i].duration_ms;
			Add(line, Number(songs_->total, "song"));
			if (static_cast<int>(songs.size()) == songs_->total)
				Add(line, Number((ms + 30000) / 60000, "min"));
		}
		ui::Text(ui::kRegular28, 740, 232, kDim, line, 1100);
		Button(740, 294, 200, 76, "Play", !in_list_ && button_ == 0, false, ui::kIconPlay);
		Button(960, 294, 240, 76, "Shuffle", !in_list_ && button_ == 1, false, ui::kIconShuffle);
		Button(1220, 294, 96, 76, "", !in_list_ && button_ == 2, false, ui::kIconMore);
		if (songs_->total < 0 && songs_->error.empty())
			ui::Spinner(1290, 640);
		else if (!songs_->error.empty())
			ui::Text(ui::kRegular28, 740, 420, kWarn, songs_->error, 1100);
		else
			SongRows(songs, 740, 402, 1110, 7, in_list_ ? selected_ : -1, first_, m_.type == "playlist");
		menu_.Draw();
	}

private:
	plex::Music m_;
	ListPtr songs_;
	int button_, selected_, first_;
	bool in_list_;
	Hold hold_;
	Popup menu_;
};

// ---- an artist --------------------------------------------------------------------------------------------------------

class ArtistView : public View {
public:
	explicit ArtistView(const plex::Music &m) : m_(m), albums_(NewList("/library/metadata/" + m.key + "/children", 200)),
		songs_(NewList("/library/metadata/" + m.key + "/allLeaves", 200)), area_(0), button_(0), album_(0), selected_(0),
		first_(0), across_(0)
	{
		Load(albums_);
		Load(songs_);
	}

	bool HasRail() const { return true; }
	bool HasMenu() const { return menu_.open; }
	bool OwnSounds() const { return true; }
	int Cursor() const { return area_ * 10000 + (area_ == 0 ? button_ : area_ == 1 ? album_ : selected_); }
	bool PlainMoves() const { return area_ != 1; }
	bool AtLeftEdge() const { return area_ == 2 || (area_ == 1 ? album_ == 0 : button_ == 0); }

	void Update(WORD pressed)
	{
		if (menu_.open) {
			menu_.Update(pressed);
			return;
		}
		const int albums = static_cast<int>(albums_->items.size()), songs = static_cast<int>(songs_->items.size());
		const int held = hold_.Update(pressed);
		if (area_ == 0) {
			if (pressed & XINPUT_GAMEPAD_DPAD_LEFT)
				button_ = 0;
			if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT)
				button_ = 1;
			if (held)
				PlayAll(m_, button_ == 1);
			if ((pressed & XINPUT_GAMEPAD_DPAD_DOWN) && albums)
				area_ = 1;
		} else if (area_ == 1) {
			if (pressed & XINPUT_GAMEPAD_DPAD_LEFT)
				album_ = Clamp(album_ - 1, 0, albums - 1);
			if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT)
				album_ = Clamp(album_ + 1, 0, albums - 1);
			if (held && album_ < albums) {
				const plex::Music m = albums_->items[album_];
				if (held == 1)
					OpenMusic(m);
				else
					CollectionMenu(menu_, m);
			}
			if (pressed & XINPUT_GAMEPAD_DPAD_UP)
				area_ = 0;
			else if ((pressed & XINPUT_GAMEPAD_DPAD_DOWN) && songs)
				area_ = 2;
		} else {
			if (pressed & XINPUT_GAMEPAD_DPAD_UP) {
				if (selected_ == 0)
					area_ = 1;
				else
					--selected_;
			}
			if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
				selected_ = Clamp(selected_ + 1, 0, songs - 1);
			Near(songs_, selected_);
			if (held && selected_ < songs) {
				const plex::Music m = songs_->items[selected_];
				if (held == 1) {
					jukebox::Play(songs_->items, selected_, false);
					ShowPlayer();
				} else {
					SongMenu(menu_, m);
				}
			}
		}
		if (pressed & XINPUT_GAMEPAD_B)
			nav::Pop();
	}

	void Draw()
	{
		const Songs &albums = albums_->items;
		Glow(!albums.empty() ? albums[0].thumb : m_.thumb);
		Art(m_.thumb, kLeft, 60, 240, 120);
		ui::Text(ui::kSemi64, 466, 80, kText, m_.title, 1300);
		std::string line;
		Add(line, m_.genre);
		if (albums_->total >= 0)
			Add(line, Number(albums_->total, "album"));
		ui::Text(ui::kRegular28, 466, 164, kDim, line, 1300);
		Button(466, 218, 200, 76, "Play", area_ == 0 && button_ == 0, false, ui::kIconPlay);
		Button(686, 218, 240, 76, "Shuffle", area_ == 0 && button_ == 1, false, ui::kIconShuffle);
		ui::Text(ui::kSemi36, kLeft, 326, kText, "Albums");
		const int across = Ease(across_, album_ >= 6 ? (album_ - 5) * kCardStep : 0);
		for (int i = 0; i < static_cast<int>(albums.size()); ++i) {
			const int x = kLeft + i * kCardStep - across;
			if (x + 220 <= 150 || x >= 1920)
				continue;
			const bool focused = area_ == 1 && i == album_;
			if (focused)
				Focus(x, 390, 220, 220, kCardRadius, albums[i].key);
			Art(albums[i].thumb, x, 390, 220, kCardRadius);
			ui::Text(ui::kRegular24, x, 622, focused ? kText : kSoft, albums[i].title, 220);
			char year[16] = {};
			if (albums[i].year)
				sprintf_s(year, "%d", albums[i].year);
			ui::Text(ui::kRegular24, x, 654, kDim, year);
		}
		RailShade(380, 310);
		ui::Text(ui::kSemi36, kLeft, 698, kText, "Songs");
		SongRows(songs_->items, kLeft, 756, 1100, 3, area_ == 2 ? selected_ : -1, first_, true);
		menu_.Draw();
	}

private:
	plex::Music m_;
	ListPtr albums_, songs_;
	int area_, button_, album_, selected_, first_;
	float across_;
	Hold hold_;
	Popup menu_;
};

// ---- Now Playing ------------------------------------------------------------------------------------------------------

int g_change_every = 30; // seconds; 0 never
bool g_song_names = true;

enum { kToggle, kShuffleButton, kPrevious, kPlay, kNext, kRepeatButton, kMoreButton, kControls };
const int kControlX[kControls] = { 140, 712, 828, 960, 1092, 1208, 1780 };
const int kControlR[kControls] = { 44, 40, 44, 56, 44, 40, 44 };

class NowPlayingView : public View {
public:
	NowPlayingView() : visual_(true), focus_(kPlay), in_queue_(false), queue_at_(0), queue_first_(0), panel_(false),
		panel_at_(0), since_change_(0), shown_(0), panel_in_(0)
	{
		drawn_at_ = GetTickCount();
		card_until_ = drawn_at_ + 5000;
		Wake();
		XEnableScreenSaver(FALSE); // the picture moves; the console must not dim it
	}
	~NowPlayingView() { XEnableScreenSaver(TRUE); }

	bool OwnHints() const { return true; }
	bool IsNowPlaying() const { return true; }
	bool HasMenu() const { return menu_.open || panel_; }

	void Update(WORD pressed)
	{
		if (!jukebox::Active()) {
			nav::Pop(); // the queue ran out
			return;
		}
		if (!pressed)
			return;
		if (menu_.open) {
			menu_.Update(pressed);
			return;
		}
		if (panel_) {
			Panel(pressed);
			return;
		}
		if (pressed & (kLeftTrigger | kRightTrigger)) {
			jukebox::Skip((pressed & kLeftTrigger) ? -1 : 1);
			return;
		}
		if (pressed & (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER)) {
			Visual(true);
			Preset(visual::Current() + ((pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER) ? 1 : -1));
			return;
		}
		if (pressed & XINPUT_GAMEPAD_B) {
			nav::Pop();
			return;
		}
		if (pressed & XINPUT_GAMEPAD_Y) {
			Visual(!visual_);
			return;
		}
		if (pressed & XINPUT_GAMEPAD_BACK) { // the menu
			if (visual_) {
				panel_ = true;
				panel_at_ = visual::Current();
				sfx::Play("snd_buttonselect");
			} else {
				PlayerMenu();
			}
			return;
		}
		const bool asleep = visual_ && !Awake();
		Wake();
		if (asleep)
			return; // the first press only brings the controls up
		if (in_queue_) {
			const int left = Following();
			if (pressed & XINPUT_GAMEPAD_DPAD_UP)
				queue_at_ = Clamp(queue_at_ - 1, 0, left - 1);
			if (pressed & XINPUT_GAMEPAD_DPAD_DOWN) {
				if (queue_at_ >= left - 1)
					in_queue_ = false;
				else
					++queue_at_;
			}
			if (pressed & XINPUT_GAMEPAD_DPAD_LEFT)
				in_queue_ = false;
			if ((pressed & XINPUT_GAMEPAD_A) && queue_at_ < left) {
				jukebox::Jump(jukebox::Index() + 1 + queue_at_);
				in_queue_ = false;
				queue_at_ = 0;
			}
			return;
		}
		const int before = focus_;
		if (pressed & XINPUT_GAMEPAD_DPAD_LEFT)
			focus_ = Clamp(focus_ - 1, 0, kControls - 1);
		if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT)
			focus_ = Clamp(focus_ + 1, 0, kControls - 1);
		if (focus_ != before)
			sfx::Play("btn_Focus");
		if ((pressed & XINPUT_GAMEPAD_DPAD_UP) && !visual_ && Following() > 0) {
			in_queue_ = true;
			queue_at_ = queue_first_ = 0;
		}
		if (pressed & XINPUT_GAMEPAD_A) {
			switch (focus_) {
			case kToggle: Visual(!visual_); break;
			case kShuffleButton: jukebox::SetShuffle(!jukebox::Shuffle()); break;
			case kPrevious: jukebox::Skip(-1); break;
			case kPlay: jukebox::Toggle(); break;
			case kNext: jukebox::Skip(1); break;
			case kRepeatButton: jukebox::SetRepeat(!jukebox::Repeat()); break;
			case kMoreButton: PlayerMenu(); break;
			}
		}
	}

	void Draw()
	{
		const DWORD now = GetTickCount();
		const DWORD elapsed = now - drawn_at_;
		drawn_at_ = now;
		const plex::Music *song = jukebox::Current();
		if (!song)
			return;
		if (song->key != song_) {
			song_ = song->key;
			card_until_ = now + 5000;
		}
		if (visual_) {
			if (g_change_every && !panel_ && !jukebox::Paused()) {
				since_change_ += elapsed / 1000.0f;
				if (since_change_ > g_change_every)
					Preset(visual::Current() + 1);
			}
			visual::Draw((elapsed < 100 ? elapsed : 100) / 1000.0f, jukebox::Paused(), panel_ ? 0.85f : 1.0f);
			ui::Begin(); // it changed the drawing states
			DrawVisual(*song, now, elapsed);
		} else {
			DrawArtwork(*song);
		}
		if (jukebox::Loading())
			ui::Spinner(960, visual_ ? 540 : 420);
		Approach(panel_in_, panel_, elapsed, 220);
		if (panel_in_ > 0)
			DrawPanel();
		menu_.Draw();
	}

private:
	void Wake() { awake_until_ = GetTickCount() + 6000; }
	bool Awake() const { return static_cast<int>(awake_until_ - GetTickCount()) > 0; }
	int Following() const
	{
		const int left = static_cast<int>(jukebox::Queue().size()) - jukebox::Index() - 1;
		return left < 5 ? left : 5;
	}
	void Visual(bool on)
	{
		visual_ = on;
		in_queue_ = false;
		label_until_ = GetTickCount() + 4000;
		Wake();
		sfx::Play("btn_Focus");
	}
	void Preset(int preset)
	{
		visual::Set(preset);
		since_change_ = 0;
		label_until_ = GetTickCount() + 4000;
	}

	void PlayerMenu()
	{
		const plex::Music m = *jukebox::Current();
		menu_.Start();
		menu_.Row(ui::kIconVisual, "Visualisations", [this]() {
			Visual(true);
			panel_ = true;
			panel_at_ = visual::Current();
		});
		if (!m.album_key.empty())
			menu_.Row(ui::kIconAlbum, "Go to album", [m]() {
				plex::Music album;
				album.type = "album";
				album.key = m.album_key;
				album.title = m.album;
				album.artist = m.artist;
				album.artist_key = m.artist_key;
				album.thumb = m.thumb;
				nav::Push(MakeAlbum(album));
			});
		if (!m.artist_key.empty())
			menu_.Row(ui::kIconPerson, "Go to artist", [m]() {
				plex::Music artist;
				artist.type = "artist";
				artist.key = m.artist_key;
				artist.title = m.artist;
				nav::Push(MakeArtist(artist));
			});
		menu_.Row(ui::kIconExit, "Stop music", []() {
			jukebox::Stop();
			nav::Pop();
		});
	}

	// The list of visualisations down the right side; moving through it shows each one.
	void Panel(WORD pressed)
	{
		const int last = visual::kPresets + 1, before = panel_at_;
		if (pressed & XINPUT_GAMEPAD_DPAD_UP)
			panel_at_ = Clamp(panel_at_ - 1, 0, last);
		if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
			panel_at_ = Clamp(panel_at_ + 1, 0, last);
		if (panel_at_ != before) {
			sfx::Play("btn_Focus");
			if (panel_at_ < visual::kPresets)
				Preset(panel_at_);
		}
		if (pressed & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_BACK)) {
			panel_ = false;
			Wake();
		} else if (pressed & XINPUT_GAMEPAD_A) {
			if (panel_at_ < visual::kPresets) {
				Preset(panel_at_);
				panel_ = false;
				Wake();
			} else if (panel_at_ == visual::kPresets) {
				g_change_every = g_change_every == 0 ? 15 : g_change_every == 15 ? 30 : g_change_every == 30 ? 60 : 0;
				since_change_ = 0;
			} else {
				g_song_names = !g_song_names;
			}
		}
	}

	void DrawPanel()
	{
		const int x = 1360 + static_cast<int>((1 - EaseOut(panel_in_)) * 560);
		ui::Rect(x, 0, 560, 1080, 0xEE000000 | (kPanel & 0x00FFFFFF));
		ui::Text(ui::kSemi36, x + 40, 36, kText, "Visualisations");
		int y = 96;
		for (int i = 0; i < visual::kPresets + 2; ++i) {
			const char *head = i == 0 ? "MILKDROP" : i == 4 ? "GEISS" : i == visual::kPresets ? "OPTIONS" : 0;
			if (head) {
				ui::Text(ui::kRegular24, x + 40, y + 10, kAccent, head);
				y += 44;
			}
			const bool focused = i == panel_at_;
			if (focused)
				ui::Rect(x + 20, y, 520, 66, kSecContainer, 33);
			const D3DCOLOR ink = focused ? kOnSecContainer : kText;
			const int text = y + (66 - ui::LineHeight(ui::kRegular28)) / 2;
			if (i < visual::kPresets) {
				ui::Text(ui::kRegular28, x + 48, text, ink, visual::kList[i].name);
				if (i == visual::Current())
					ui::Icon(x + 500, y + 33, kAccent, ui::kIconWatched);
			} else {
				char value[24];
				if (i == visual::kPresets) {
					if (g_change_every)
						sprintf_s(value, "every %d s", g_change_every);
					else
						strcpy_s(value, "Off");
				} else {
					strcpy_s(value, g_song_names ? "On" : "Off");
				}
				ui::Text(ui::kRegular28, x + 48, text, ink, i == visual::kPresets ? "Change by itself" : "Show song names");
				ui::Text(ui::kRegular24, x + 510 - ui::Width(ui::kRegular24, value), y + 19, kDim, value);
			}
			y += 70;
		}
		const Hint select = { 'A', "Select" }, close = { 'B', "Close" };
		std::vector<Hint> hints;
		hints.push_back(select);
		hints.push_back(close);
		DrawHints(96, 1044, hints);
	}

	void DrawControls()
	{
		const plex::Music &m = *jukebox::Current();
		const int duration = m.duration_ms > 0 ? m.duration_ms : 1;
		const int position = Clamp(jukebox::PositionMs(), 0, duration);
		const int filled = static_cast<int>(1728.0 * position / duration);
		ui::Rect(96, 852, 1728, 12, 0x40FFFFFF, 6);
		ui::Rect(96, 852, filled, 12, kAccent, 6);
		ui::Rect(96 + filled - 14, 844, 28, 28, kText, 14);
		ui::Text(ui::kRegular28, 96, 884, kText, Clock(position));
		const std::string left = "-" + Clock(duration - position);
		ui::Text(ui::kRegular28, 1824 - ui::Width(ui::kRegular28, left), 884, kText, left);
		for (int i = 0; i < kControls; ++i) {
			const int cx = kControlX[i], r = kControlR[i];
			const bool focused = focus_ == i && !menu_.open && !in_queue_, big = i == kPlay;
			const bool on = (i == kShuffleButton && jukebox::Shuffle()) || (i == kRepeatButton && jukebox::Repeat());
			const int radius = big ? 36 : r;
			if (focused)
				ui::Glow(cx - r, 966 - r, r * 2, r * 2, radius, 22, 0x90F0A81C);
			ui::Rect(cx - r, 966 - r, r * 2, r * 2, focused ? kAccent : big || on ? kSecContainer : 0x30FFFFFF, radius);
			ui::IconCode icon = ui::kIconMore;
			switch (i) {
			case kToggle: icon = visual_ ? ui::kIconQueue : ui::kIconVisual; break; // what it changes to
			case kShuffleButton: icon = ui::kIconShuffle; break;
			case kPrevious: icon = ui::kIconPrevious; break;
			case kPlay: icon = jukebox::Paused() ? ui::kIconPlay : ui::kIconPause; break;
			case kNext: icon = ui::kIconNext; break;
			case kRepeatButton: icon = ui::kIconRepeat; break;
			}
			ui::Icon(cx, 966, focused ? kAccentInk : on ? kOnSecContainer : kText, icon);
		}
	}

	void DrawKeys(bool visual)
	{
		std::vector<Hint> hints;
		const Hint select = { 'A', "Select" }, back = { 'B', "Back" }, menu = { 'K', visual ? "Visualisations" : "Menu" },
			change = { 'Y', visual ? "Playlist" : "Visualiser" }, presets = { 'L', "Preset" }, track = { 'T', "Track" };
		hints.push_back(select);
		hints.push_back(back);
		hints.push_back(menu);
		hints.push_back(change);
		if (visual)
			hints.push_back(presets);
		hints.push_back(track);
		DrawHints(96, 1044, hints);
	}

	void DrawArtwork(const plex::Music &m)
	{
		ui::Rect(0, 0, 1920, 1080, kBackground);
		D3DCOLOR tint;
		IDirect3DTexture9 *small = m.thumb.empty() ? 0 : pictures::Get(g_session.base, g_session.token, m.thumb, 48, 48, &tint);
		if (small)
			ui::Blurred(0, 0, 1920, 1080, small, 0xFF707070);
		ui::Gradient(0, 560, 1920, 520, 0x00000000, 0xD0000000, false);
		Art(m.thumb, kLeft, 96, 600, 24);
		ui::Text(ui::kSemi64, 850, 96, kText, m.title, 980);
		ui::Text(ui::kSemi30, 850, 184, kAccent, m.artist, 980);
		ui::Text(ui::kRegular24, 850, 230, kSoft, m.album, 980);
		ui::Text(ui::kSemi36, 850, 290, kText, "Up next");
		const Songs &queue = jukebox::Queue();
		const int following = Following();
		if (following > 0) {
			const Songs next(queue.begin() + jukebox::Index() + 1, queue.begin() + jukebox::Index() + 1 + following);
			SongRows(next, 850, 348, 980, 5, in_queue_ ? queue_at_ : -1, queue_first_, true);
		} else {
			in_queue_ = false;
			ui::Text(ui::kRegular28, 850, 356, kDim, "End of the queue");
		}
		static float wave[jukebox::kWave], bands[jukebox::kBands];
		jukebox::Analyse(wave, bands);
		for (int i = 0; i < 96; ++i) {
			const int band = 1 + static_cast<int>(powf(i / 96.0f, 1.6f) * 220);
			const int h = 4 + static_cast<int>(bands[band] * 66);
			ui::Rect(96 + i * 18, 836 - h, 11, h, static_cast<D3DCOLOR>(90 + h * 2) << 24 | (kAccent & 0x00FFFFFF));
		}
		DrawControls();
		DrawKeys(false);
	}

	void DrawVisual(const plex::Music &m, DWORD now, DWORD elapsed)
	{
		Approach(shown_, Awake() && !panel_, elapsed, 500);
		if (shown_ > 0) {
			ui::Layer(shown_, 0, 0);
			ui::Gradient(0, 0, 1920, 200, 0xB0000000, 0x00000000, false);
			ui::Gradient(0, 560, 1920, 520, 0x00000000, 0xEE000000, false);
			Art(m.thumb, 96, 656, 160, 16);
			ui::Text(ui::kSemi64, 288, 672, kText, m.title, 1300);
			std::string from = m.artist;
			Add(from, m.album);
			ui::Text(ui::kRegular28, 288, 764, kSoft, from, 1300);
			DrawControls();
			DrawKeys(true);
			ui::Layer(1, 0, 0);
		} else if (g_song_names && !panel_ && static_cast<int>(card_until_ - now) > 0) {
			Art(m.thumb, 96, 880, 130, 14);
			ui::Text(ui::kSemi36, 252, 898, 0xFFFFFFFF, m.title, 740);
			ui::Text(ui::kRegular28, 252, 952, 0xC0FFFFFF, m.artist, 740);
		}
		if (!panel_ && (Awake() || static_cast<int>(label_until_ - now) > 0)) {
			const visual::Preset &p = visual::kList[visual::Current()];
			std::string label = p.engine;
			Add(label, p.name);
			const int w = ui::Width(ui::kRegular28, label) + 64;
			ui::Rect(1824 - w, 54, w, 64, 0xA0000000, 32);
			ui::Text(ui::kRegular28, 1856 - w, 54 + (64 - ui::LineHeight(ui::kRegular28)) / 2, kText, label);
		}
	}

	bool visual_; // the visualiser, else the artwork and the queue
	int focus_;
	bool in_queue_;
	int queue_at_, queue_first_;
	bool panel_;
	int panel_at_;
	float since_change_, shown_, panel_in_;
	DWORD drawn_at_, awake_until_, card_until_, label_until_;
	std::string song_;
	Popup menu_;
};

bool g_want_player; // a screen asked for Now Playing while the views were being updated

void ShowPlayer()
{
	g_want_player = true;
}

} // namespace

bool WantsNowPlaying()
{
	const bool want = g_want_player;
	g_want_player = false;
	return want;
}

void DrawMiniPlayer()
{
	const plex::Music *m = jukebox::Current();
	if (!m)
		return;
	ui::Rect(1200, 1015, 720, 65, kPanel2);
	Art(m->thumb, 1212, 1021, 52, 8);
	ui::Text(ui::kRegular24, 1280, 1018, kText, m->title, 250);
	ui::Text(ui::kRegular24, 1280, 1046, kDim, m->artist, 250);
	Bars(1546, 1032, !jukebox::Paused());
	const Hint start = { 'S', "Now Playing" };
	DrawHints(1600, 1047, std::vector<Hint>(1, start));
	const int duration = jukebox::DurationMs();
	ui::Rect(1200, 1077, static_cast<int>(720.0 * Clamp(jukebox::PositionMs(), 0, duration) / duration), 3, kAccent);
}

ViewPtr MakeMusic(const plex::Section &section) { return ViewPtr(new MusicView(section)); }
ViewPtr MakeAlbum(const plex::Music &album) { return ViewPtr(new AlbumView(album)); }
ViewPtr MakeArtist(const plex::Music &artist) { return ViewPtr(new ArtistView(artist)); }
ViewPtr MakeNowPlaying() { return ViewPtr(new NowPlayingView); }
