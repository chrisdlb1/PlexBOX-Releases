#include <xtl.h>

#include "log.h"
#include "sfx.h"
#include "views.h"

namespace {

const int kRowsTop = 500, kGap = 30;

struct HomeData {
	bool loading;
	std::string error;
	std::vector<plex::Hub> hubs;
	HomeData() : loading(true) {}
};

int RowHeight(const plex::Hub &hub)
{
	return 64 + (hub.wide ? kWideH : kPosterH) + 82 + 26;
}

class HomeView : public View {
public:
	HomeView() : data_(new HomeData), row_(0), scroll_y_(0), menu_(false), menu_row_(0), a_down_at_(0)
	{
		std::shared_ptr<HomeData> data = data_;
		const std::string base = g_session.base, token = g_session.token;
		work::Post(0, [=](int worker) -> work::Done {
			std::vector<plex::Hub> hubs;
			std::string error;
			const bool ok = g_session.apis[worker].Hubs(base, token, hubs, error);
			return [=]() {
				data->loading = false;
				data->hubs = hubs;
				if (!ok)
					data->error = "Could not load your library: " + error;
				Log("home: %u rows", static_cast<unsigned>(hubs.size()));
			};
		});
	}

	bool HasRail() const { return true; }
	bool HasMenu() const { return menu_; }
	bool PlainMoves() const { return menu_; }
	int Cursor() const { return row_ * 1000 + (column_.size() > static_cast<size_t>(row_) ? column_[row_] : 0) + (menu_ ? 100000 + menu_row_ * 10000 : 0); }
	bool AtLeftEdge() const
	{
		return data_->hubs.empty() || column_.size() <= static_cast<size_t>(row_) || column_[row_] == 0;
	}

	void Update(WORD pressed)
	{
		const std::vector<plex::Hub> &hubs = data_->hubs;
		if (hubs.empty())
			return;
		Fit();
		if (menu_) {
			UpdateMenu(pressed);
			return;
		}
		const int rows = static_cast<int>(hubs.size());
		// A on a Continue Watching card: a tap opens it when A is let go, holding A opens the menu for it.
		if (a_down_at_) {
			if (!(g_held & XINPUT_GAMEPAD_A)) {
				a_down_at_ = 0;
				sfx::SkipNext(); // the press already made its sound
				Open(hubs[row_].items[column_[row_]]);
				return;
			}
			if (GetTickCount() - a_down_at_ >= 450) {
				a_down_at_ = 0;
				Rows();
				menu_ = true;
				menu_row_ = 0;
			}
			return;
		}
		if (pressed & XINPUT_GAMEPAD_DPAD_UP)
			row_ = Clamp(row_ - 1, 0, rows - 1);
		if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
			row_ = Clamp(row_ + 1, 0, rows - 1);
		const int last = static_cast<int>(hubs[row_].items.size()) - 1;
		if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT)
			column_[row_] = Clamp(column_[row_] + 1, 0, last);
		if (pressed & XINPUT_GAMEPAD_DPAD_LEFT)
			column_[row_] = Clamp(column_[row_] - 1, 0, last);
		if (pressed & XINPUT_GAMEPAD_A) {
			if (hubs[row_].kind == 1)
				a_down_at_ = GetTickCount();
			else
				Open(hubs[row_].items[column_[row_]]);
		}
	}

	void Draw()
	{
		const std::vector<plex::Hub> &hubs = data_->hubs;
		if (hubs.empty()) {
			if (data_->loading)
				ui::Spinner(960, 520);
			else
				Centred(ui::kSemi36, 500, kText, data_->error.empty() ? "Nothing to show yet" : data_->error);
			return;
		}
		Fit();
		const plex::Item &item = hubs[row_].items[column_[row_]];
		Backdrop(item.backdrop);
		ui::Text(ui::kSemi64, kLeft, 78, kText, item.title, 900);
		ui::Text(ui::kRegular28, kLeft, 170, kDim, item.meta, 900);
		int y = 214;
		if (item.type == "episode" || item.type == "season") {
			ui::Text(ui::kRegular28, kLeft, y, kText, item.subtitle, 900);
			y += 44;
		}
		ui::Paragraph(ui::kRegular28, kLeft, y + 6, 900, 3, 42, kSoft, item.summary);

		// The rows slide up and down as whole rows and the focused one slides sideways, so the focus stays put and the
		// content moves under it. A row that has gone above the focused one fades out as it leaves, and back in.
		int target = 0;
		for (int i = 0; i < row_; ++i)
			target += RowHeight(hubs[i]);
		int row_y = kRowsTop - Ease(scroll_y_, target);
		ui::ClipTop(kRowsTop - 20);
		for (int i = 0; i < static_cast<int>(hubs.size()); ++i) {
			const plex::Hub &hub = hubs[i];
			const int height = RowHeight(hub);
			if (row_y + height > kRowsTop - 20 && row_y < 1080) {
				const float fade = row_y >= kRowsTop ? 1.0f : 1.0f + static_cast<float>(row_y - kRowsTop) / height;
				ui::Layer(fade < 0 ? 0.0f : fade, 0, 0);
				const int step = (hub.wide ? kWideW : kPosterW) + kGap;
				const int visible = (1920 - kLeft) / step;
				const int scroll = i == row_ ? column_[i] * step : column_[i] >= visible ? (column_[i] - visible + 1) * step : 0;
				const int offset = Ease(scroll_x_[i], scroll);
				ui::Text(ui::kSemi36, kLeft, row_y, i == row_ ? kText : kDim, hub.title);
				for (int c = 0; c < static_cast<int>(hub.items.size()); ++c)
					if (c != column_[i] || i != row_)
						Card(hub.items[c], hub.wide, kLeft + c * step - offset, row_y + 64, false);
				if (i == row_) // last, so its glow lies over its neighbours
					Card(hub.items[column_[i]], hub.wide, kLeft + column_[i] * step - offset, row_y + 64, true);
				ui::Layer(1, 0, 0);
			}
			row_y += height;
		}
		ui::Unclip();
		RailShade(kRowsTop + 56, 1080 - kRowsTop - 56);
		if (menu_) {
			ui::Rect(0, 0, 1920, 1014, 0x90000000);
			const int w = 640, h = PopMenuHeight(static_cast<int>(Rows().size()));
			PopMenu((1920 - w) / 2, (1080 - h) / 2, w, Rows(), menu_row_, &icons_);
		}
	}

private:
	enum Action { kResume, kPlayFromStart, kMarkWatched, kMarkUnwatched, kToSeason, kToShow, kRemove };

	// What the menu offers for the card in focus, in the order it is shown.
	std::vector<std::string> Rows()
	{
		const plex::Item &item = data_->hubs[row_].items[column_[row_]];
		actions_.clear();
		std::vector<std::string> rows;
		icons_.clear();
		const bool begun = item.offset_ms > 0;
		actions_.push_back(kResume);
		rows.push_back(begun ? "Resume" : "Play");
		icons_.push_back(ui::kIconPlay);
		if (begun) {
			actions_.push_back(kPlayFromStart);
			rows.push_back("Play from start");
			icons_.push_back(ui::kIconReplay);
		}
		actions_.push_back(item.watched ? kMarkUnwatched : kMarkWatched);
		rows.push_back(item.watched ? "Mark as unwatched" : "Mark as watched");
		icons_.push_back(item.watched ? ui::kIconUnwatched : ui::kIconWatched);
		if (item.type == "episode" && !item.parent_key.empty()) {
			actions_.push_back(kToSeason);
			rows.push_back("Go to season");
			icons_.push_back(ui::kIconSeasons);
		}
		if (item.type == "episode" && !item.show_key.empty()) {
			actions_.push_back(kToShow);
			rows.push_back("Go to show");
			icons_.push_back(ui::kIconTv);
		}
		actions_.push_back(kRemove);
		rows.push_back("Remove from continue watching");
		icons_.push_back(ui::kIconHide);
		return rows;
	}

	void UpdateMenu(WORD pressed)
	{
		const int count = static_cast<int>(actions_.size());
		if (pressed & XINPUT_GAMEPAD_B) {
			menu_ = false;
			return;
		}
		if (pressed & XINPUT_GAMEPAD_DPAD_UP)
			menu_row_ = Clamp(menu_row_ - 1, 0, count - 1);
		if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
			menu_row_ = Clamp(menu_row_ + 1, 0, count - 1);
		if (!(pressed & XINPUT_GAMEPAD_A))
			return;
		menu_ = false;
		plex::Hub &hub = data_->hubs[row_];
		const plex::Item item = hub.items[column_[row_]];
		const std::string base = g_session.base, token = g_session.token, key = item.key;
		switch (actions_[menu_row_]) {
		case kResume: nav::Push(MakePlayer(item, item.offset_ms)); break;
		case kPlayFromStart: nav::Push(MakePlayer(item, 0)); break;
		case kToSeason: nav::Push(MakeShow("", item.parent_key)); break;
		case kToShow: nav::Push(MakeShow(item.show_key, "")); break;
		case kMarkWatched:
		case kMarkUnwatched: {
			const bool watched = actions_[menu_row_] == kMarkWatched;
			work::Post(0, [=](int worker) -> work::Done {
				const bool ok = g_session.apis[worker].SetWatched(base, token, key, watched);
				return [=]() {
					if (!ok)
						Toast("The server did not accept that");
				};
			});
			if (watched)
				Drop(); // a watched one has no place left in Continue Watching
			else
				hub.items[column_[row_]].watched = false;
			break;
		}
		case kRemove:
			work::Post(0, [=](int worker) -> work::Done {
				const bool ok = g_session.apis[worker].RemoveFromContinueWatching(base, token, key);
				return [=]() {
					if (!ok)
						Toast("The server did not accept that");
				};
			});
			Drop();
			break;
		}
	}

	// Takes the focused card out of its row (and the row if it was the last).
	void Drop()
	{
		std::vector<plex::Hub> &hubs = data_->hubs;
		std::vector<plex::Item> &items = hubs[row_].items;
		items.erase(items.begin() + column_[row_]);
		if (items.empty()) {
			hubs.erase(hubs.begin() + row_);
			column_.erase(column_.begin() + row_);
			scroll_x_.erase(scroll_x_.begin() + row_);
			if (row_ >= static_cast<int>(hubs.size()))
				row_ = static_cast<int>(hubs.size()) - 1;
		} else {
			column_[row_] = Clamp(column_[row_], 0, static_cast<int>(items.size()) - 1);
		}
	}

	void Fit()
	{
		column_.resize(data_->hubs.size(), 0);
		scroll_x_.resize(data_->hubs.size(), 0.0f);
		row_ = Clamp(row_, 0, static_cast<int>(data_->hubs.size()) - 1);
	}

	std::shared_ptr<HomeData> data_;
	int row_;
	std::vector<int> column_;
	float scroll_y_;
	std::vector<float> scroll_x_;
	bool menu_;
	int menu_row_;
	DWORD a_down_at_; // when A went down on a Continue Watching card, 0 if it is not waiting
	std::vector<int> actions_, icons_;
};

} // namespace

ViewPtr MakeHome()
{
	return ViewPtr(new HomeView);
}
