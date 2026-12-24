// The library grid and search.
#include <xtl.h>
#include <stdlib.h>
#include <string.h>
#include <map>

#include "log.h"
#include "sfx.h"
#include "views.h"

namespace {

const int kColumns = 6, kStepX = 272, kStepY = 480, kGridTop = 256, kPage = 60;

struct Pages {
	int total; // -1 until the first page is in
	int generation;
	std::map<int, std::vector<plex::Item> > pages;
	std::map<int, bool> asked;
	std::string error;
	Pages() : total(-1), generation(0) {}
};

const char *const kSorts[3] = { "Title", "Recently added", "Unwatched" };

class LibraryView : public View {
public:
	explicit LibraryView(const plex::Section &section)
		: section_(section), data_(new Pages), sort_(0), chip_(0), in_chips_(false), selected_(0), scroll_(0)
	{
		Ask(0);
	}

	bool HasRail() const { return true; }
	int Cursor() const { return in_chips_ ? 100000 + chip_ : selected_; }
	bool PlainMoves() const { return in_chips_; }
	bool AtLeftEdge() const { return in_chips_ ? chip_ == 0 : selected_ % kColumns == 0; }

	void Update(WORD pressed)
	{
		if (in_chips_) {
			if (pressed & XINPUT_GAMEPAD_DPAD_LEFT)
				chip_ = Clamp(chip_ - 1, 0, 2);
			if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT)
				chip_ = Clamp(chip_ + 1, 0, 2);
			if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
				in_chips_ = false;
			if ((pressed & XINPUT_GAMEPAD_A) && chip_ != sort_) {
				sort_ = chip_;
				selected_ = 0;
				scroll_ = 0;
				const int generation = data_->generation + 1;
				*data_ = Pages();
				data_->generation = generation;
				Ask(0);
			}
			return;
		}
		const int total = data_->total;
		if (total <= 0) {
			if (pressed & XINPUT_GAMEPAD_DPAD_UP)
				in_chips_ = true;
			return;
		}
		if (pressed & XINPUT_GAMEPAD_DPAD_UP) {
			if (selected_ < kColumns)
				in_chips_ = true;
			else
				selected_ -= kColumns;
		}
		if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
			selected_ = selected_ + kColumns < total ? selected_ + kColumns : total - 1;
		if (pressed & XINPUT_GAMEPAD_DPAD_LEFT)
			selected_ = Clamp(selected_ - 1, 0, total - 1);
		if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT)
			selected_ = Clamp(selected_ + 1, 0, total - 1);
		if (pressed & (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER))
			selected_ = Clamp(selected_ + ((pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER) ? 2 : -2) * kColumns, 0, total - 1);
		if (pressed & XINPUT_GAMEPAD_A) {
			const plex::Item *item = At(selected_);
			if (item)
				Open(*item);
		}
	}

	void Draw()
	{
		const int total = data_->total;
		const int offset = Ease(scroll_, (selected_ / kColumns) * kStepY);
		if (total > 0) {
			const int first = Clamp((offset / kStepY) * kColumns, 0, total - 1);
			for (int i = first; i < total && i < first + 4 * kColumns; ++i) {
				if (i == selected_ && !in_chips_)
					continue;
				DrawCard(i, offset, false);
			}
			if (!in_chips_)
				DrawCard(selected_, offset, true);
		} else if (total < 0 && data_->error.empty()) {
			ui::Spinner(960, 600);
		} else {
			Centred(ui::kSemi36, 560, kText, data_->error.empty() ? "Nothing here" : data_->error);
		}
		// the header, over anything scrolled up under it
		ui::Rect(150, 0, 1770, 230, kBackground);
		ui::Gradient(150, 230, 1770, 24, kBackground, kBackground & 0x00FFFFFF, false);
		ui::Text(ui::kSemi64, kLeft, 54, kText, section_.title);
		if (total > 0) {
			char count[32];
			sprintf_s(count, "%d of %d", selected_ + 1, total);
			ui::Text(ui::kRegular28, 1860 - ui::Width(ui::kRegular28, count), 84, kDim, count);
		}
		int x = kLeft;
		for (int i = 0; i < 3; ++i) {
			const int w = ui::Width(ui::kSemi30, kSorts[i]) + 56;
			Button(x, 148, w, 62, kSorts[i], in_chips_ && chip_ == i, sort_ == i);
			x += w + 18;
		}
	}

private:
	void DrawCard(int index, int offset, bool focused)
	{
		const int x = kLeft + (index % kColumns) * kStepX, y = kGridTop + (index / kColumns) * kStepY - offset;
		if (y > 1080 || y + kStepY < 200)
			return;
		const plex::Item *item = At(index);
		if (item) {
			Card(*item, false, x, y, focused);
			return;
		}
		if (focused)
			Focus(x, y, kPosterW, kPosterH, kCardRadius, "slot");
		ui::Rect(x, y, kPosterW, kPosterH, kPanel, kCardRadius);
	}

	// The item, asking for its page if that has not been done.
	const plex::Item *At(int index)
	{
		const int page = index / kPage;
		const std::map<int, std::vector<plex::Item> >::const_iterator found = data_->pages.find(page);
		if (found == data_->pages.end()) {
			Ask(page);
			return 0;
		}
		const size_t at = index % kPage;
		return at < found->second.size() ? &found->second[at] : 0;
	}

	void Ask(int page)
	{
		if (data_->asked[page])
			return;
		data_->asked[page] = true;
		std::shared_ptr<Pages> data = data_;
		const std::string base = g_session.base, token = g_session.token;
		std::string path = "/library/sections/" + section_.key + "/all?sort=";
		path += sort_ == 1 ? "addedAt:desc" : "titleSort";
		if (sort_ == 2)
			path += section_.type == "movie" ? "&unwatched=1" : "&unwatchedLeaves=1";
		const int generation = data->generation;
		work::Post(0, [=](int worker) -> work::Done {
			std::vector<plex::Item> items;
			std::string error;
			int total = 0;
			const bool ok = g_session.apis[worker].Items(base, token, path, page * kPage, kPage, items, total, error);
			return [=]() {
				if (generation != data->generation)
					return; // the sort was changed meanwhile
				if (!ok) {
					data->error = "Could not load: " + error;
					return;
				}
				data->total = total;
				data->pages[page] = items;
				Log("library: page %d, %u of %d", page, static_cast<unsigned>(items.size()), total);
			};
		});
	}

	plex::Section section_;
	std::shared_ptr<Pages> data_;
	int sort_, chip_;
	bool in_chips_;
	int selected_;
	float scroll_;
};

struct Found {
	std::string query, shown; // what was last asked, and what the results are for
	std::vector<plex::Item> items;
};

// A QWERTY keyboard on the left, results on the right.
const int kKeyRows = 5;
const char *const kKeys[kKeyRows - 1] = { "1234567890", "QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM" };
const char *const kActions[3] = { "Space", "Delete", "Clear" };
const int kKeyW = 60, kKeyH = 74, kKeyGap = 6, kKeysTop = 270, kKeysWidth = 10 * kKeyW + 9 * kKeyGap;

int KeysIn(int row)
{
	return row < kKeyRows - 1 ? static_cast<int>(strlen(kKeys[row])) : 3;
}

// Where a key is: the shorter rows are centred, as on a real keyboard.
void KeyBox(int row, int column, int &x, int &y, int &w)
{
	y = kKeysTop + row * (kKeyH + 10);
	if (row < kKeyRows - 1) {
		const int width = KeysIn(row) * (kKeyW + kKeyGap) - kKeyGap;
		w = kKeyW;
		x = kLeft + (kKeysWidth - width) / 2 + column * (kKeyW + kKeyGap);
	} else {
		w = (kKeysWidth - 2 * kKeyGap) / 3;
		x = kLeft + column * (w + kKeyGap);
	}
}

// The key in `row` nearest to the middle of the one being left.
int Nearest(int row, int centre)
{
	int best = 0, distance = 100000;
	for (int column = 0; column < KeysIn(row); ++column) {
		int x, y, w;
		KeyBox(row, column, x, y, w);
		const int off = abs(x + w / 2 - centre);
		if (off < distance) {
			distance = off;
			best = column;
		}
	}
	return best;
}

class SearchView : public View {
public:
	SearchView() : data_(new Found), row_(1), column_(0), result_(0), in_results_(false), scroll_(0), ask_at_(0) {}

	bool HasRail() const { return true; }
	int Cursor() const { return in_results_ ? 50000 + result_ : row_ * 100 + column_; }
	bool Typing() const { return !in_results_; }
	bool AtLeftEdge() const { return !in_results_ && column_ == 0; }
	void Hints(std::vector<Hint> &hints) const
	{
		const Hint select = { 'A', "Select" };
		hints.push_back(select);
	}

	void Update(WORD pressed)
	{
		const int results = static_cast<int>(data_->items.size());
		if (in_results_) {
			if (pressed & XINPUT_GAMEPAD_DPAD_LEFT) {
				if (result_ % 3 == 0)
					in_results_ = false;
				else
					--result_;
			}
			if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT)
				result_ = Clamp(result_ + 1, 0, results - 1);
			if (pressed & XINPUT_GAMEPAD_DPAD_UP)
				result_ = result_ >= 3 ? result_ - 3 : result_;
			if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
				result_ = result_ + 3 < results ? result_ + 3 : results - 1;
			if (pressed & XINPUT_GAMEPAD_B)
				in_results_ = false;
			if ((pressed & XINPUT_GAMEPAD_A) && result_ < results)
				Open(data_->items[result_]);
		} else {
			int x, y, w;
			KeyBox(row_, column_, x, y, w);
			const int centre = x + w / 2;
			const int row = Clamp(row_ + ((pressed & XINPUT_GAMEPAD_DPAD_DOWN) ? 1 : (pressed & XINPUT_GAMEPAD_DPAD_UP) ? -1 : 0),
				0, kKeyRows - 1);
			if (row != row_) {
				column_ = Nearest(row, centre);
				row_ = row;
			}
			if (pressed & XINPUT_GAMEPAD_DPAD_LEFT)
				column_ = Clamp(column_ - 1, 0, KeysIn(row_) - 1);
			if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT) {
				if (column_ == KeysIn(row_) - 1 && results > 0) {
					in_results_ = true;
					result_ = 0;
					return;
				}
				column_ = Clamp(column_ + 1, 0, KeysIn(row_) - 1);
			}
			if (pressed & XINPUT_GAMEPAD_A) {
				if (row_ < kKeyRows - 1) {
					sfx::Play("dash_vk_select");
					Type(std::string(1, kKeys[row_][column_]));
				} else if (column_ == 0) {
					sfx::Play("dash_vk_select_3");
					Type(" ");
				} else if (column_ == 1) {
					sfx::Play("dash_vk_select_4");
					Erase();
				} else {
					sfx::Play("dash_vk_select_2");
					data_->query.clear();
					Changed();
				}
			}
		}
		if (ask_at_ && GetTickCount() >= ask_at_) // after a pause in typing
			Ask();
	}

	void Draw()
	{
		ui::Text(ui::kSemi64, kLeft, 54, kText, "Search");
		ui::Rect(kLeft, 160, kKeysWidth, 80, kPanel, 12);
		ui::Text(ui::kSemi36, kLeft + 24, 178, data_->query.empty() ? kDim : kText,
			data_->query.empty() ? "Type a title" : data_->query, kKeysWidth - 48);
		for (int row = 0; row < kKeyRows; ++row) {
			for (int column = 0; column < KeysIn(row); ++column) {
				int x, y, w;
				KeyBox(row, column, x, y, w);
				const std::string label = row < kKeyRows - 1 ? std::string(1, kKeys[row][column]) : kActions[column];
				Button(x, y, w, kKeyH, label, !in_results_ && row_ == row && column_ == column);
			}
		}

		const int results = static_cast<int>(data_->items.size());
		if (!data_->query.empty() && data_->shown != data_->query)
			ui::Spinner(1330, 500);
		else if (results == 0 && !data_->shown.empty())
			Centred(ui::kRegular28, 500, kDim, "Nothing found", 1330);
		const int offset = Ease(scroll_, in_results_ && result_ >= 3 ? (result_ / 3 - 1) * kStepY + 240 : 0);
		for (int i = 0; i < results; ++i) {
			const int x = 860 + (i % 3) * kStepX, y = 160 + (i / 3) * kStepY - offset;
			if (!(in_results_ && i == result_))
				Card(data_->items[i], false, x, y, false);
		}
		if (in_results_ && result_ < results)
			Card(data_->items[result_], false, 860 + (result_ % 3) * kStepX, 160 + (result_ / 3) * kStepY - offset, true);
	}

private:
	void Type(const std::string &text)
	{
		if (data_->query.size() < 40) {
			data_->query += text;
			Changed();
		}
	}
	void Erase()
	{
		if (!data_->query.empty()) {
			data_->query.erase(data_->query.size() - 1);
			Changed();
		}
	}
	void Changed()
	{
		result_ = 0;
		ask_at_ = GetTickCount() + 400;
		if (data_->query.empty()) {
			data_->items.clear();
			data_->shown.clear();
			ask_at_ = 0;
		}
	}
	void Ask()
	{
		ask_at_ = 0;
		std::shared_ptr<Found> data = data_;
		const std::string base = g_session.base, token = g_session.token, query = data->query;
		work::Post(0, [=](int worker) -> work::Done {
			std::vector<plex::Item> items;
			std::string error;
			g_session.apis[worker].Search(base, token, query, items, error);
			return [=]() {
				if (query != data->query)
					return;
				data->items = items;
				data->shown = query;
				Log("search: %u results", static_cast<unsigned>(items.size()));
			};
		});
	}

	std::shared_ptr<Found> data_;
	int row_, column_; // the key with the focus
	int result_;
	bool in_results_;
	float scroll_;
	DWORD ask_at_;
};

} // namespace

ViewPtr MakeLibrary(const plex::Section &section)
{
	return ViewPtr(new LibraryView(section));
}

ViewPtr MakeSearch()
{
	return ViewPtr(new SearchView);
}
