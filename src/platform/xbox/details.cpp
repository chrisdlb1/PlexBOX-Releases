// A film or episode's page, and a show's seasons and episodes.
#include <xtl.h>

#include "log.h"
#include "views.h"
#include "sfx.h"

namespace {

struct Info {
	bool loaded;
	std::string error;
	plex::Details details;
	Info() : loaded(false) {}
};

std::string Time(int ms)
{
	char text[32];
	const int minutes = ms / 60000;
	if (minutes >= 60)
		sprintf_s(text, "%d:%02d:%02d", minutes / 60, minutes % 60, ms / 1000 % 60);
	else
		sprintf_s(text, "%d:%02d", minutes, ms / 1000 % 60);
	return text;
}

class DetailsView : public View {
public:
	explicit DetailsView(const plex::Item &item) : data_(new Info), button_(0), cast_(0), menu_row_(0), in_cast_(false), menu_(false), scroll_(0)
	{
		data_->details.item = item;
		std::shared_ptr<Info> data = data_;
		const std::string base = g_session.base, token = g_session.token, key = item.key;
		work::Post(0, [=](int worker) -> work::Done {
			plex::Details details;
			std::string error;
			const bool ok = g_session.apis[worker].Metadata(base, token, key, details, error);
			return [=]() {
				data->loaded = true;
				if (ok)
					data->details = details;
				else
					data->error = "Could not load the details: " + error;
				Log("details: loaded %d, %u cast", ok ? 1 : 0, static_cast<unsigned>(details.cast.size()));
			};
		});
	}

	bool HasRail() const { return true; }
	bool HasMenu() const { return menu_; }
	bool PlainMoves() const { return true; }
	int Cursor() const { return button_ + cast_ * 10 + (in_cast_ ? 100 : 0) + menu_row_ * 1000; }
	bool AtLeftEdge() const { return in_cast_ ? cast_ == 0 : button_ == 0; }

	void Update(WORD pressed)
	{
		const plex::Item &item = data_->details.item;
		const int cast = static_cast<int>(data_->details.cast.size());
		if (in_cast_) {
			if (pressed & XINPUT_GAMEPAD_DPAD_LEFT)
				cast_ = Clamp(cast_ - 1, 0, cast - 1);
			if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT)
				cast_ = Clamp(cast_ + 1, 0, cast - 1);
			if (pressed & (XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_B))
				in_cast_ = false;
			return;
		}
		if (menu_) {
			if (pressed & XINPUT_GAMEPAD_B)
				menu_ = false;
			if (pressed & XINPUT_GAMEPAD_DPAD_UP)
				menu_row_ = Clamp(menu_row_ - 1, 0, 1);
			if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
				menu_row_ = Clamp(menu_row_ + 1, 0, 1);
			if (pressed & XINPUT_GAMEPAD_A) {
				menu_ = false;
				const std::string show = data_->details.show_key, season = item.parent_key;
				if (menu_row_ == 0 && !show.empty())
					nav::Push(MakeShow(show, ""));
				else if (menu_row_ == 1 && !season.empty())
					nav::Push(MakeShow(show, season));
				else
					Toast("Still loading, try again");
			}
			return;
		}
		if (pressed & XINPUT_GAMEPAD_B) {
			nav::Pop();
			return;
		}
		const std::vector<int> bar = Bar();
		const int buttons = static_cast<int>(bar.size());
		button_ = Clamp(button_, 0, buttons - 1);
		if (pressed & XINPUT_GAMEPAD_DPAD_LEFT)
			button_ = Clamp(button_ - 1, 0, buttons - 1);
		if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT)
			button_ = Clamp(button_ + 1, 0, buttons - 1);
		if ((pressed & XINPUT_GAMEPAD_DPAD_DOWN) && cast > 0)
			in_cast_ = true;
		if (pressed & XINPUT_GAMEPAD_A) {
			switch (bar[button_]) {
			case kResume: nav::Push(MakePlayer(item, item.offset_ms)); break;
			case kPlay: nav::Push(MakePlayer(item, 0)); break;
			case kMark: ToggleWatched(); break;
			default: menu_ = true; menu_row_ = 0; break;
			}
		}
	}

	void Draw()
	{
		const plex::Details &d = data_->details;
		const plex::Item &item = d.item;
		Backdrop(item.backdrop);
		ui::Text(ui::kSemi64, kLeft, 96, kText, item.title, 1200);
		int y = 190;
		if (item.type == "episode") {
			ui::Text(ui::kSemi30, kLeft, y, kText, item.subtitle, 1000);
			y += 46;
		}
		ui::Text(ui::kRegular28, kLeft, y, kDim, item.meta, 1000);
		y += 44;
		std::string line = d.genres;
		if (!d.stream.empty())
			line += (line.empty() ? "" : "      ") + d.stream;
		ui::Text(ui::kRegular28, kLeft, y, kDim, line, 1000);
		ui::Paragraph(ui::kRegular28, kLeft, y + 56, 1000, 4, 42, kSoft, item.summary);

		const int top = 560;
		int x = kLeft;
		const std::vector<int> bar = Bar();
		const bool begun = item.offset_ms > 0; // a watched one just says Play
		for (size_t i = 0; i < bar.size(); ++i) {
			std::string label;
			ui::IconCode icon = ui::kIconPlay;
			switch (bar[i]) {
			case kResume: label = "Resume  " + Time(item.offset_ms); break;
			case kPlay:
				label = begun ? "Play from start" : "Play";
				icon = begun ? ui::kIconReplay : ui::kIconPlay;
				break;
			case kMark:
				label = item.watched ? "Mark unwatched" : "Mark watched";
				icon = item.watched ? ui::kIconUnwatched : ui::kIconWatched;
				break;
			default: icon = ui::kIconMore; break;
			}
			x += Place(x, top, label, static_cast<int>(i), icon) + 20;
		}
		if (!data_->loaded)
			ui::Spinner(960, 820);
		else if (!data_->error.empty())
			ui::Text(ui::kRegular28, kLeft, 700, kWarn, data_->error);
		const int cast = static_cast<int>(d.cast.size());
		if (cast == 0) {
			DrawPop(x, top);
			return;
		}
		ui::Text(ui::kSemi36, kLeft, 690, kText, "Cast");
		const int offset = Ease(scroll_, cast_ > 6 ? (cast_ - 6) * 230 : 0);
		for (int i = 0; i < cast; ++i) {
			const int cx = kLeft + i * 230 - offset, cy = 756;
			const plex::Person &p = d.cast[i];
			// asked for even while off screen, so they are there when scrolled to
			D3DCOLOR tint;
			IDirect3DTexture9 *face = pictures::Get(g_session.base, g_session.token, p.thumb, 168, 168, &tint);
			if (cx > 1920 || cx + 200 < 0)
				continue;
			if (in_cast_ && i == cast_)
				Focus(cx + 16, cy, 168, 168, 84, "cast" + p.thumb);
			ui::Rect(cx + 16, cy, 168, 168, kPanel2, 84);
			if (face)
				ui::Image(cx + 16, cy, 168, 168, face, 84, tint);
			const int name = ui::Width(ui::kRegular24, p.name), role = ui::Width(ui::kRegular24, p.role);
			ui::Text(ui::kRegular24, cx + 100 - (name < 200 ? name : 200) / 2, cy + 184, kText, p.name, 200);
			ui::Text(ui::kRegular24, cx + 100 - (role < 200 ? role : 200) / 2, cy + 216, kDim, p.role, 200);
		}
		RailShade(750, 260);
		DrawPop(x, top); // last, so nothing is drawn over it
	}

private:
	void DrawPop(int x, int top)
	{
		if (!menu_)
			return;
		std::vector<std::string> rows;
		rows.push_back("Go to show");
		rows.push_back("Go to season");
		std::vector<int> icons;
		icons.push_back(ui::kIconTv);
		icons.push_back(ui::kIconSeasons);
		const int w = 500;
		PopMenu(x - 20 - w, top + 76 + 12, w, rows, menu_row_, &icons);
	}

	enum Kind { kResume, kPlay, kMark, kMore };

	// the buttons: resume (partway through), play (from the start once begun), mark, and for an episode the more menu
	std::vector<int> Bar() const
	{
		const plex::Item &item = data_->details.item;
		std::vector<int> bar;
		if (item.offset_ms > 0)
			bar.push_back(kResume);
		bar.push_back(kPlay);
		bar.push_back(kMark);
		if (item.type == "episode")
			bar.push_back(kMore);
		return bar;
	}

	int Place(int x, int y, const std::string &label, int index, ui::IconCode icon)
	{
		const int w = label.empty() ? 96 : ui::Width(ui::kSemi30, label) + kIconRoom + 64;
		Button(x, y, w, 76, label, !in_cast_ && button_ == index, false, icon);
		return w;
	}

	void ToggleWatched()
	{
		plex::Item &item = data_->details.item;
		item.watched = !item.watched;
		item.offset_ms = 0;
		item.progress = 0;
		button_ = static_cast<int>(Bar().size()) - (item.type == "episode" ? 2 : 1);
		const std::string base = g_session.base, token = g_session.token, key = item.key;
		const bool watched = item.watched;
		work::Post(0, [=](int worker) -> work::Done {
			const bool ok = g_session.apis[worker].SetWatched(base, token, key, watched);
			return [=]() {
				if (!ok)
					Toast("The server did not accept that");
			};
		});
	}

	std::shared_ptr<Info> data_;
	int button_, cast_, menu_row_;
	bool in_cast_, menu_;
	float scroll_;
};

struct ShowData {
	std::string show_key, error;
	plex::Item show;
	std::vector<plex::Item> seasons, episodes;
	int season, shown_season; // chosen, and the one the episodes belong to
	bool loaded;
	ShowData() : season(0), shown_season(-1), loaded(false) {}
};

const int kRowStep = 232, kListTop = 350;

void LoadEpisodes(const std::shared_ptr<ShowData> &data)
{
	const std::string base = g_session.base, token = g_session.token, key = data->seasons[data->season].key;
	const int season = data->season;
	work::Post(0, [=](int worker) -> work::Done {
		std::vector<plex::Item> episodes;
		std::string error;
		int total = 0;
		g_session.apis[worker].Items(base, token, "/library/metadata/" + key + "/children", 0, 200, episodes, total,
			error);
		return [=]() {
			if (season != data->season)
				return;
			data->episodes = episodes;
			data->shown_season = season;
			Log("show: %u episodes", static_cast<unsigned>(episodes.size()));
		};
	});
}

class ShowView : public View {
public:
	// Either key may be empty: a season finds its show.
	ShowView(const std::string &show_key, const std::string &season_key)
		: data_(new ShowData), episode_(0), in_list_(false), scroll_(0), chips_(0), chips_set_(false)
	{
		std::shared_ptr<ShowData> data = data_;
		const std::string base = g_session.base, token = g_session.token;
		work::Post(0, [=](int worker) -> work::Done {
			plex::Api &api = g_session.apis[worker];
			std::string key = show_key, error;
			plex::Details details;
			if (key.empty()) { // ask the season for its show
				std::vector<plex::Item> one;
				int total = 0;
				api.Items(base, token, "/library/metadata/" + season_key + "/children", 0, 1, one, total, error);
				if (!one.empty()) {
					plex::Details episode;
					if (api.Metadata(base, token, one[0].key, episode, error))
						key = episode.show_key;
				}
			}
			const bool ok = !key.empty() && api.Metadata(base, token, key, details, error);
			std::vector<plex::Item> seasons;
			int total = 0;
			if (ok)
				api.Items(base, token, "/library/metadata/" + key + "/children", 0, 100, seasons, total, error);
			return [=]() {
				data->loaded = true;
				if (!ok || seasons.empty()) {
					data->error = "Could not load this show";
					return;
				}
				data->show = details.item;
				data->seasons = seasons;
				for (size_t i = 0; i < seasons.size(); ++i)
					if (seasons[i].key == season_key || (season_key.empty() && !seasons[i].watched &&
							data->seasons[data->season].watched))
						data->season = static_cast<int>(i);
				LoadEpisodes(data);
			};
		});
	}

	bool HasRail() const { return true; }
	bool PlainMoves() const { return true; }
	int Cursor() const { return episode_ + data_->season * 100 + (in_list_ ? 10000 : 0); }
	bool AtLeftEdge() const { return in_list_ || data_->season == 0; }

	void Update(WORD pressed)
	{
		if (pressed & XINPUT_GAMEPAD_B) {
			nav::Pop();
			return;
		}
		const int seasons = static_cast<int>(data_->seasons.size());
		const int episodes = data_->shown_season == data_->season ? static_cast<int>(data_->episodes.size()) : 0;
		if (seasons == 0)
			return;
		// LB and RB change season from anywhere on the page, with the Home screen's up and down sounds.
		if (pressed & (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER)) {
			const int before = data_->season;
			data_->season = Clamp(data_->season + ((pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER) ? 1 : -1), 0, seasons - 1);
			if (data_->season != before) {
				sfx::Play((pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER) ? "dash_snd_channeldown" : "dash_snd_channelup");
				episode_ = 0;
				scroll_ = 0;
				LoadEpisodes(data_);
			}
			return;
		}
		if (!in_list_) {
			const int before = data_->season;
			if (pressed & XINPUT_GAMEPAD_DPAD_LEFT)
				data_->season = Clamp(data_->season - 1, 0, seasons - 1);
			if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT)
				data_->season = Clamp(data_->season + 1, 0, seasons - 1);
			if (data_->season != before) {
				episode_ = 0;
				scroll_ = 0;
				LoadEpisodes(data_);
			}
			if ((pressed & (XINPUT_GAMEPAD_DPAD_DOWN | XINPUT_GAMEPAD_A)) && episodes > 0)
				in_list_ = true;
			return;
		}
		if (pressed & XINPUT_GAMEPAD_DPAD_UP) {
			if (episode_ == 0)
				in_list_ = false;
			else
				--episode_;
		}
		if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
			episode_ = Clamp(episode_ + 1, 0, episodes > 0 ? episodes - 1 : 0);
		if ((pressed & XINPUT_GAMEPAD_A) && episode_ < episodes) {
			plex::Item item = data_->episodes[episode_];
			item.title = data_->show.title;
			nav::Push(MakeDetails(item));
		}
	}

	void Draw()
	{
		Backdrop(data_->show.backdrop);
		if (!data_->loaded) {
			ui::Spinner(960, 540);
			return;
		}
		if (!data_->error.empty()) {
			Centred(ui::kSemi36, 500, kText, data_->error);
			return;
		}
		ui::Rect(0, 0, 1920, 1080, 0x900C0E13); // quieter, so the list reads well over it
		const int offset = Ease(scroll_, episode_ > 1 ? (episode_ - 1) * kRowStep : 0);
		ui::ClipTop(kListTop - 30);
		if (data_->shown_season == data_->season) {
			for (int i = 0; i < static_cast<int>(data_->episodes.size()); ++i)
				Row(data_->episodes[i], kListTop + i * kRowStep - offset, in_list_ && i == episode_);
		} else {
			ui::Spinner(960, 600);
		}
		ui::Unclip();
		ui::Text(ui::kSemi64, kLeft, 70, kText, data_->show.title, 1400);
		ui::Text(ui::kRegular28, kLeft, 164, kDim, data_->show.meta, 1000);
		// The season buttons glide to their new place; one leaving at the left fades out under the side menu.
		int widths[100], count = static_cast<int>(data_->seasons.size()) < 100 ? static_cast<int>(data_->seasons.size()) : 100;
		int target = 0;
		for (int i = 0, at = 0; i < count; ++i) {
			widths[i] = ui::Width(ui::kSemi30, data_->seasons[i].subtitle) + 56;
			if (i == Clamp(data_->season - 5, 0, count - 1))
				target = at;
			at += widths[i] + 18;
		}
		if (!chips_set_) { // the first time it is drawn it is already in place
			chips_ = static_cast<float>(target);
			chips_set_ = true;
		}
		const int shift = Ease(chips_, target);
		int x = kLeft - shift;
		for (int i = 0; i < count; ++i) {
			float fade = static_cast<float>(x + widths[i] - kLeft + 20) / widths[i];
			fade = fade < 0 ? 0.0f : fade > 1 ? 1.0f : fade;
			if (x < 1920 && fade > 0) {
				ui::Layer(fade, 0, 0);
				Button(x, 232, widths[i], 62, data_->seasons[i].subtitle, !in_list_ && data_->season == i, data_->season == i);
				ui::Layer(1, 0, 0);
			}
			x += widths[i] + 18;
		}
	}

private:
	void Row(const plex::Item &item, int y, bool focused)
	{
		if (y > 1080 || y + kRowStep < kListTop - 40)
			return;
		if (focused) {
			ui::Glow(kLeft - 16, y, 1600, 221, 16, 30, 0x70F0A81C);
			ui::Rect(kLeft - 16, y, 1600, 221, kAccent, 16);
			ui::Rect(kLeft - 12, y + 4, 1592, 213, kPanel2, 12);
		}
		ui::Rect(kLeft, y + 16, 336, 189, kPanel, 12);
		D3DCOLOR tint;
		IDirect3DTexture9 *art = pictures::Get(g_session.base, g_session.token, item.wide, 336, 189, &tint);
		if (art)
			ui::Image(kLeft, y + 16, 336, 189, art, 12, tint);
		if (item.progress > 0) {
			ui::Rect(kLeft + 14, y + 183, 308, 8, 0xC0000000, 4);
			ui::Rect(kLeft + 14, y + 183, 308 * item.progress / 100, 8, kAccent, 4);
		}
		const int width = ui::Text(ui::kSemi30, kLeft + 366, y + 36, kText, item.subtitle, 1150);
		if (item.watched)
			ui::Icon(kLeft + 366 + width + 34, y + 36 + ui::LineHeight(ui::kSemi30) / 2, kAccent, ui::kIconWatched);
		ui::Paragraph(ui::kRegular24, kLeft + 366, y + 90, 1150, 3, 34, kDim, item.summary);
	}

	std::shared_ptr<ShowData> data_;
	int episode_;
	bool in_list_;
	float scroll_, chips_;
	bool chips_set_;
};

} // namespace

ViewPtr MakeDetails(const plex::Item &item)
{
	return ViewPtr(new DetailsView(item));
}

ViewPtr MakeShow(const std::string &show_key, const std::string &season_key)
{
	return ViewPtr(new ShowView(show_key, season_key));
}
