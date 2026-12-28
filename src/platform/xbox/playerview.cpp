// The player screen, as in the mock-up: the picture, and over it a seek bar with the quality button far left,
// previous / play / next in the middle, and subtitles and more far right.
#include <xtl.h>

#include "log.h"
#include "player.h"
#include "sfx.h"
#include "subtitles.h"
#include "views.h"

namespace {

enum Button { kQuality, kPrevious, kPlayPause, kNext, kSubtitles, kMore, kButtons, kSeek = kButtons, kSkipIntro };
enum Menu { kNoMenu, kQualityMenu, kSubtitleMenu, kMoreMenu };

struct Extra { // what arrives after playback has been asked for
	plex::Details details;
	std::vector<plex::Item> season; // the episodes around this one
	bool loaded;
	Extra() : loaded(false) {}
};

// A text subtitle the console draws itself. Filled in on the drawing thread when it arrives.
struct Captions {
	std::vector<subtitles::Cue> cues;
	bool failed; // the server gave nothing usable
	Captions() : failed(false) {}
};

bool IsText(const std::string &codec)
{
	return codec == "srt" || codec == "subrip" || codec == "ass" || codec == "ssa" || codec == "mov_text" ||
		codec == "tx3g" || codec == "webvtt" || codec == "vtt" || codec == "text";
}

int g_quality; // kept while the app runs: 0 max, 1 1080p, 2 720p
bool g_stats;  // show the measurements over the picture
const char *const kQualityNames[3] = { "Max", "1080p", "720p" };
const int kQualityHeight[3] = { 1080, 1080, 720 };
const int kQualityKbps[3] = { 20000, 10000, 4000 };

std::string Clock(int ms)
{
	char text[32];
	const int seconds = ms / 1000;
	if (seconds >= 3600)
		sprintf_s(text, "%d:%02d:%02d", seconds / 3600, seconds / 60 % 60, seconds % 60);
	else
		sprintf_s(text, "%d:%02d", seconds / 60, seconds % 60);
	return text;
}

class PlayerView : public View {
public:
	PlayerView(const plex::Item &item, int start_ms)
		: item_(item), extra_(new Extra), focus_(kPlayPause), menu_(kNoMenu), menu_row_(0), subtitles_(false),
		  chosen_(0), seek_to_(-1), seek_at_(0), controls_(0), menu_shown_(0), drawn_at_(0), dismissed_(false), card_(0), intro_(0)
	{
		Begin(start_ms);
		Load();
		Wake();
	}
	~PlayerView() { player::Stop(); }

	bool OwnHints() const { return true; }

	void Update(WORD pressed)
	{
		const int focus = focus_, row = menu_row_;
		const Menu menu = menu_;
		const bool paused = player::Paused();
		UpdateControls(pressed);
		if (menu != kNoMenu && menu_ == kNoMenu)
			sfx::Play((pressed & XINPUT_GAMEPAD_B) ? "snd_buttonback" : "snd_buttonselect");
		else if (menu == kNoMenu && menu_ != kNoMenu)
			sfx::Play("snd_buttonselect");
		else if (focus != focus_ || row != menu_row_)
			sfx::Play("btn_Focus");
		else if ((pressed & XINPUT_GAMEPAD_A) && paused != player::Paused())
			sfx::Play("snd_buttonselect");
	}

	void UpdateControls(WORD pressed)
	{
		if (seek_to_ >= 0 && GetTickCount() >= seek_at_) {
			const int to = seek_to_;
			seek_to_ = -1;
			Begin(to);
		}
		if (player::Ended()) {
			if (Neighbour(1) && !dismissed_)
				Change(1);
			else
				nav::Pop();
			return;
		}
		if (captions_ && captions_->failed) { // have the server draw them after all
			captions_.reset();
			Toast("Having the server add these subtitles");
			Burn(player::PositionMs());
		}
		if (!pressed)
			return;
		const bool was_visible = Visible();
		if (menu_ != kNoMenu) {
			Wake();
			UpdateMenu(pressed);
			return;
		}
		// The "Up next" card takes A and B while the controls are away.
		if (CardDue() && !was_visible) {
			if (pressed & XINPUT_GAMEPAD_A) {
				Change(1);
				return;
			}
			if (pressed & XINPUT_GAMEPAD_B) {
				dismissed_ = true;
				return;
			}
		}
		if (InIntro() && !was_visible && (pressed & XINPUT_GAMEPAD_A)) {
			SkipIntro();
			return;
		}
		if (focus_ == kSkipIntro && !InIntro())
			focus_ = kPlayPause;
		if (pressed & XINPUT_GAMEPAD_B) {
			if (was_visible && !player::Paused())
				shown_until_ = 0; // first put the controls away
			else
				nav::Pop();
			return;
		}
		Wake();
		if (pressed & XINPUT_GAMEPAD_LEFT_SHOULDER)
			Skip(-10000);
		if (pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER)
			Skip(30000);
		if (pressed & kLeftTrigger)
			Chapter(-1);
		if (pressed & kRightTrigger)
			Chapter(1);
		if (pressed & XINPUT_GAMEPAD_BACK) // Back is the menu everywhere; subtitles are on Y and on their button
			Open(kMoreMenu);
		if (pressed & XINPUT_GAMEPAD_Y)
			Open(kSubtitleMenu);
		if (!was_visible) { // the first press only brings the controls up; left and right also start seeking
			focus_ = kPlayPause;
			if (pressed & (XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_DPAD_RIGHT)) {
				focus_ = kSeek;
				Skip((pressed & XINPUT_GAMEPAD_DPAD_LEFT) ? -10000 : 30000);
			}
			return;
		}
		if (focus_ == kSkipIntro) {
			if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
				focus_ = kSeek;
			if (pressed & XINPUT_GAMEPAD_A)
				SkipIntro();
			return;
		}
		if (focus_ == kSeek) {
			if ((pressed & XINPUT_GAMEPAD_DPAD_UP) && InIntro())
				focus_ = kSkipIntro;
			if (pressed & XINPUT_GAMEPAD_DPAD_LEFT)
				Skip(-10000);
			if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT)
				Skip(30000);
			if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
				focus_ = kPlayPause;
			if (pressed & XINPUT_GAMEPAD_A)
				player::Pause(!player::Paused());
			return;
		}
		if (pressed & XINPUT_GAMEPAD_DPAD_UP)
			focus_ = kSeek;
		if (pressed & XINPUT_GAMEPAD_DPAD_LEFT)
			focus_ = Clamp(focus_ - 1, 0, kButtons - 1);
		if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT)
			focus_ = Clamp(focus_ + 1, 0, kButtons - 1);
		if (pressed & XINPUT_GAMEPAD_A) {
			switch (focus_) {
			case kQuality: Open(kQualityMenu); break;
			case kPrevious: Step(-1); break;
			case kPlayPause: player::Pause(!player::Paused()); break;
			case kNext: Step(1); break;
			case kSubtitles: Open(kSubtitleMenu); break;
			case kMore: Open(kMoreMenu); break;
			}
		}
	}

	void Draw()
	{
		player::Draw();
		const std::string error = player::Error();
		if (!error.empty()) {
			ui::Rect(360, 440, 1200, 200, 0xF0000000 | (kPanel2 & 0x00FFFFFF), 36);
			Centred(ui::kSemi36, 480, kWarn, "Cannot play this");
			Centred(ui::kRegular28, 550, kSoft, error + "    B: back");
			return;
		}
		if (player::Buffering())
			ui::Spinner(960, 540);
		if (g_stats) {
			const std::string stats = player::Stats();
			const size_t split = stats.find('\n');
			ui::Rect(60, 200, 1800, 96, 0xD0000000, 12);
			if (split != std::string::npos) {
				ui::Text(ui::kRegular24, 84, 212, kText, stats.substr(0, split), 1760);
				ui::Text(ui::kRegular24, 84, 252, kDim, stats.substr(split + 1), 1760);
			}
		}
		const DWORD now = GetTickCount();
		const DWORD elapsed = now - drawn_at_;
		drawn_at_ = now;
		if (captions_ && seek_to_ < 0 && !player::Buffering()) // moved up out of the way of the controls
			ui::Caption(subtitles::At(captions_->cues, player::PositionMs()),
				1030 - static_cast<int>(EaseOut(controls_) * 210));
		Approach(controls_, Visible(), elapsed, 240);
		Approach(menu_shown_, menu_ != kNoMenu, elapsed, 160);
		Approach(card_, CardDue(), elapsed, 260);
		Approach(intro_, InIntro(), elapsed, 260);
		if (controls_ <= 0) {
			if (card_ > 0)
				DrawCard(0);
			if (intro_ > 0)
				DrawSkipIntro(0);
			return;
		}
		const float shown = EaseOut(controls_);
		ui::Layer(shown, 0, 0);
		ui::Gradient(0, 0, 1920, 260, 0xC0000000, 0x00000000, false);
		ui::Gradient(0, 640, 1920, 440, 0x00000000, 0xE6000000, false);
		ui::Layer(shown, 0, static_cast<int>((shown - 1) * 40)); // the title comes down from above
		ui::Text(ui::kSemi64, 96, 54, kText, item_.title, 1500);
		ui::Text(ui::kRegular28, 96, 146, kDim, item_.subtitle, 1500);
		ui::Layer(shown, 0, static_cast<int>((1 - shown) * 60)); // and the controls up from below

		const int duration = item_.duration_ms > 0 ? item_.duration_ms : 1;
		const int position = seek_to_ >= 0 ? seek_to_ : Clamp(player::PositionMs(), 0, duration);
		const int filled = static_cast<int>(1728.0 * position / duration);
		ui::Rect(96, 852, 1728, 12, 0x60FFFFFF, 6);
		ui::Rect(96, 852, filled, 12, kAccent, 6);
		const std::vector<plex::Chapter> &chapters = extra_->details.chapters;
		for (size_t i = 1; i < chapters.size(); ++i) // a gap in the bar where each chapter begins
			ui::Rect(96 + static_cast<int>(1728.0 * chapters[i].start_ms / duration) - 2, 852, 4, 12, 0xD0000000);
		if (focus_ == kSeek && menu_ == kNoMenu)
			ui::Glow(96 + filled - 20, 838, 40, 40, 20, 22, 0xD0F0A81C);
		ui::Rect(96 + filled - (focus_ == kSeek ? 20 : 14), focus_ == kSeek ? 838 : 844, focus_ == kSeek ? 40 : 28,
			focus_ == kSeek ? 40 : 28, focus_ == kSeek ? kAccent : kText, focus_ == kSeek ? 20 : 14);
		const int chapter = ChapterAt(position);
		if (chapter >= 0) {
			std::string name = chapters[chapter].title;
			if (name.empty()) {
				char number[32];
				sprintf_s(number, "Chapter %d of %d", chapter + 1, static_cast<int>(chapters.size()));
				name = number;
			}
			if (focus_ == kSeek || seek_to_ >= 0)
				name += "      LT / RT: chapters";
			Centred(ui::kRegular28, 884, kSoft, name);
		}
		ui::Text(ui::kRegular28, 96, 884, kText, Clock(position));
		const std::string left = "-" + Clock(duration - position);
		ui::Text(ui::kRegular28, 1824 - ui::Width(ui::kRegular28, left), 884, kText, left);

		Round(kQuality, 140, 44, 0, kQualityNames[g_quality]);
		Round(kPrevious, 820, 44, ui::kIconPrevious, "");
		Round(kPlayPause, 960, 56, player::Paused() ? ui::kIconPlay : ui::kIconPause, "");
		Round(kNext, 1100, 44, ui::kIconNext, "");
		Round(kSubtitles, 1668, 44, ui::kIconCaptions, "");
		Round(kMore, 1780, 44, ui::kIconMore, "");
		std::vector<Hint> hints;
		const Hint select = { 'A', menu_ != kNoMenu || focus_ != kPlayPause ? "Select" : player::Paused() ? "Play" : "Pause" };
		const Hint back = { 'B', "Back" }, menu = { 'K', "Menu" }, subtitles = { 'Y', "Subtitles" };
		hints.push_back(select);
		hints.push_back(back);
		hints.push_back(menu);
		hints.push_back(subtitles);
		DrawHints(96, 1044, hints);
		if (menu_ != kNoMenu) {
			const float in = EaseOut(menu_shown_);
			ui::Layer(shown * in, 0, static_cast<int>((1 - in) * 24));
			DrawMenu();
		}
		ui::Layer(1, 0, 0);
		if (card_ > 0)
			DrawCard(shown); // over the controls' shading
		if (intro_ > 0)
			DrawSkipIntro(shown);
	}

private:
	void Wake() { shown_until_ = GetTickCount() + 4500; }

	int Position() const { return seek_to_ >= 0 ? seek_to_ : player::PositionMs(); }

	int ChapterAt(int ms) const
	{
		const std::vector<plex::Chapter> &chapters = extra_->details.chapters;
		int found = -1;
		for (size_t i = 0; i < chapters.size(); ++i)
			if (chapters[i].start_ms <= ms)
				found = static_cast<int>(i);
		return found;
	}

	// The next chapter, or the start of this one (the one before, if only just into it).
	void Chapter(int direction)
	{
		const std::vector<plex::Chapter> &chapters = extra_->details.chapters;
		if (chapters.empty()) {
			Toast("This one has no chapters");
			return;
		}
		const int from = Position();
		int at = ChapterAt(direction > 0 ? from + 1000 : from);
		if (direction > 0)
			++at;
		else if (at >= 0 && from - chapters[at].start_ms < 4000)
			--at;
		if (at >= static_cast<int>(chapters.size())) {
			Toast("Last chapter");
			return;
		}
		SeekTo(at < 0 ? 0 : chapters[at].start_ms);
	}

	// The previous and next buttons: episodes for a show, chapters for a film.
	void Step(int direction)
	{
		if (item_.type == "episode")
			Change(direction);
		else
			Chapter(direction);
	}

	// The server marks where a show's opening titles are.
	bool InIntro() const
	{
		const int start = extra_->details.intro_start_ms, end = extra_->details.intro_end_ms;
		if (end <= start || seek_to_ >= 0 || player::Buffering())
			return false;
		const int position = player::PositionMs();
		return position >= start && position < end - 2000;
	}

	void SkipIntro()
	{
		SeekTo(extra_->details.intro_end_ms);
		seek_at_ = GetTickCount(); // at once
		focus_ = kPlayPause;
	}

	void DrawSkipIntro(float controls)
	{
		const float in = EaseOut(intro_);
		const int w = 300, x = 1920 - 96 - w, y = static_cast<int>(900 - 150 * controls);
		ui::Layer(in, static_cast<int>((1 - in) * 80), 0);
		const bool focused = controls < 0.5f || focus_ == kSkipIntro;
		if (focused)
			ui::Glow(x, y, w, 76, 12, 30, 0x90F0A81C);
		ui::Rect(x, y, w, 76, focused ? kAccent : 0xF0000000 | (kPanel2 & 0x00FFFFFF), 38);
		const D3DCOLOR ink = focused ? kAccentInk : kText;
		ui::Icon(x + 52, y + 38, ink, ui::kIconNext);
		ui::Text(ui::kSemi30, x + 90, y + (76 - ui::LineHeight(ui::kSemi30)) / 2, ink, "Skip intro");
		ui::Layer(1, 0, 0);
	}

	// Near the end of an episode (at the credits, where the server has marked them) with another to follow.
	bool CardDue() const
	{
		if (dismissed_ || item_.type != "episode" || !Neighbour(1) || item_.duration_ms <= 0 || player::Buffering())
			return false;
		const int position = player::PositionMs();
		const int credits = extra_->details.credits_ms;
		return position >= item_.duration_ms - 30000 || (credits > item_.duration_ms / 2 && position >= credits);
	}

	void DrawCard(float controls)
	{
		const plex::Item *next = Neighbour(1);
		if (!next)
			return;
		const float in = EaseOut(card_);
		const int x = 1920 - 96 - 700, y = 830 - 260 - static_cast<int>((1 - controls) * -200);
		ui::Layer(in, static_cast<int>((1 - in) * 80), 0);
		ui::Rect(x, y, 700, 214, 0xF4000000 | (kPanel2 & 0x00FFFFFF), 36);
		ui::Rect(x + 20, y + 20, 310, 174, kPanel, kCardRadius);
		IDirect3DTexture9 *art = pictures::Get(g_session.base, g_session.token, next->wide, 310, 174);
		if (art)
			ui::Image(x + 20, y + 20, 310, 174, art, kCardRadius);
		ui::Text(ui::kRegular24, x + 352, y + 22, kDim, "Up next");
		ui::Text(ui::kSemi30, x + 352, y + 58, kText, next->subtitle, 326);
		const int left = (item_.duration_ms - player::PositionMs()) / 1000;
		ui::Text(ui::kRegular24, x + 352, y + 102, kSoft, "In " + Clock(left > 0 ? left * 1000 : 0));
		if (controls < 0.5f) {
			std::vector<Hint> hints;
			const Hint play = { 'A', "Play now" }, close = { 'B', "Close" };
			hints.push_back(play);
			hints.push_back(close);
			DrawHints(x + 352, y + 168, hints);
		}
		ui::Layer(1, 0, 0);
	}

	void SeekTo(int ms)
	{
		seek_to_ = Clamp(ms, 0, item_.duration_ms > 10000 ? item_.duration_ms - 10000 : ms);
		seek_at_ = GetTickCount() + 700;
		Wake();
	}
	bool Visible() const { return menu_ != kNoMenu || player::Paused() || GetTickCount() < shown_until_; }

	void Begin(int start_ms)
	{
		player::Request request;
		request.key = item_.key;
		request.start_ms = Clamp(start_ms, 0, item_.duration_ms > 10000 ? item_.duration_ms - 10000 : 0);
		request.duration_ms = item_.duration_ms;
		request.max_height = kQualityHeight[g_quality];
		request.max_kbps = kQualityKbps[g_quality];
		request.subtitles = subtitles_;
		player::Start(request);
	}

	void Load()
	{
		std::shared_ptr<Extra> extra = extra_;
		const std::string base = g_session.base, token = g_session.token, key = item_.key;
		work::Post(0, [=](int worker) -> work::Done {
			plex::Api &api = g_session.apis[worker];
			plex::Details details;
			std::vector<plex::Item> season;
			std::string error;
			int total = 0;
			const bool ok = api.Metadata(base, token, key, details, error);
			if (ok && !details.item.parent_key.empty() && details.item.type == "episode")
				api.Items(base, token, "/library/metadata/" + details.item.parent_key + "/children", 0, 200, season, total,
					error);
			return [=]() {
				extra->details = details;
				extra->season = season;
				extra->loaded = ok;
				Log("player: %u subtitle tracks, %u chapters, intro %d-%d ms, credits at %d ms, %u episodes in the season",
					static_cast<unsigned>(details.subtitles.size()), static_cast<unsigned>(details.chapters.size()),
					details.intro_start_ms, details.intro_end_ms, details.credits_ms, static_cast<unsigned>(season.size()));
			};
		});
	}

	const plex::Item *Neighbour(int direction) const
	{
		const std::vector<plex::Item> &season = extra_->season;
		for (size_t i = 0; i < season.size(); ++i) {
			if (season[i].key == item_.key) {
				const int at = static_cast<int>(i) + direction;
				return at >= 0 && at < static_cast<int>(season.size()) ? &season[at] : 0;
			}
		}
		return 0;
	}

	void Change(int direction)
	{
		const plex::Item *next = Neighbour(direction);
		if (!next) {
			Toast(direction > 0 ? "Nothing after this" : "Nothing before this");
			return;
		}
		const std::string show = item_.title;
		player::Stop();
		item_ = *next;
		item_.title = show;
		subtitles_ = false;
		chosen_ = 0;
		captions_.reset();
		dismissed_ = false;
		intro_ = card_ = 0;
		seek_to_ = -1;
		std::shared_ptr<Extra> fresh(new Extra);
		fresh->season = extra_->season;
		extra_ = fresh;
		Begin(item_.offset_ms);
		Load();
		Wake();
	}

	void Skip(int by)
	{
		const int from = seek_to_ >= 0 ? seek_to_ : player::PositionMs();
		seek_to_ = Clamp(from + by, 0, item_.duration_ms > 0 ? item_.duration_ms - 10000 : from + by);
		seek_at_ = GetTickCount() + 700; // presses add up before the stream is asked for again
	}

	std::vector<std::string> Rows() const
	{
		std::vector<std::string> rows;
		if (menu_ == kQualityMenu) {
			rows.push_back("Max");
			rows.push_back("1080p  10 Mbps");
			rows.push_back("720p  4 Mbps");
		} else if (menu_ == kSubtitleMenu) {
			rows.push_back("Off");
			for (size_t i = 0; i < extra_->details.subtitles.size() && i < 10; ++i)
				rows.push_back(extra_->details.subtitles[i].title);
		} else {
			rows.push_back("Play from start");
			rows.push_back("Mark watched and close");
			rows.push_back(g_stats ? "Hide stats" : "Show stats");
		}
		return rows;
	}

	void Open(Menu menu)
	{
		menu_ = menu;
		menu_row_ = 0;
		if (menu == kQualityMenu)
			menu_row_ = g_quality;
		if (menu == kSubtitleMenu)
			menu_row_ = chosen_;
	}

	void UpdateMenu(WORD pressed)
	{
		const int rows = static_cast<int>(Rows().size());
		if (pressed & XINPUT_GAMEPAD_B) {
			menu_ = kNoMenu;
			return;
		}
		if (pressed & XINPUT_GAMEPAD_DPAD_UP)
			menu_row_ = Clamp(menu_row_ - 1, 0, rows - 1);
		if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
			menu_row_ = Clamp(menu_row_ + 1, 0, rows - 1);
		if (!(pressed & XINPUT_GAMEPAD_A))
			return;
		const Menu menu = menu_;
		menu_ = kNoMenu;
		const int at = player::PositionMs();
		if (menu == kQualityMenu && menu_row_ != g_quality) {
			g_quality = menu_row_;
			Begin(at);
		} else if (menu == kSubtitleMenu) {
			ChooseSubtitles(menu_row_, at);
		} else if (menu == kMoreMenu && menu_row_ == 0) {
			Begin(0);
		} else if (menu == kMoreMenu && menu_row_ == 2) {
			g_stats = !g_stats;
		} else if (menu == kMoreMenu) {
			const std::string base = g_session.base, token = g_session.token, key = item_.key;
			work::Post(0, [=](int worker) -> work::Done {
				g_session.apis[worker].SetWatched(base, token, key, true);
				return work::Done();
			});
			nav::Pop();
		}
	}

	// Text is drawn here, over the same stream; pictures (from discs) are drawn in by the server, as is text it will not
	// hand over.
	void ChooseSubtitles(int row, int at)
	{
		std::vector<plex::Subtitle> &tracks = extra_->details.subtitles;
		if (row > static_cast<int>(tracks.size()) || row == chosen_)
			return;
		chosen_ = row;
		captions_.reset();
		if (row > 0 && !IsText(tracks[row - 1].codec)) {
			Burn(at);
			return;
		}
		if (subtitles_) { // stop the server drawing the last ones
			subtitles_ = false;
			Begin(at);
		}
		if (row > 0)
			Fetch(tracks[row - 1]);
	}

	void Fetch(const plex::Subtitle &track)
	{
		std::shared_ptr<Captions> captions(new Captions);
		captions_ = captions;
		const std::string base = g_session.base, token = g_session.token, part = extra_->details.part_id, key = item_.key;
		const plex::Subtitle wanted = track;
		work::Post(0, [=](int worker) -> work::Done {
			plex::Api &api = g_session.apis[worker];
			api.SelectSubtitle(base, token, part, wanted.id);
			std::string file;
			int status = 0;
			std::vector<subtitles::Cue> cues;
			if (api.SubtitleText(base, token, key, wanted, file, status))
				cues = subtitles::Parse(file);
			Log("player: %s subtitle %s: answered %d, %u bytes, %u lines of dialogue", wanted.codec.c_str(),
				wanted.key.empty() ? "from the video file" : "from its own file", status,
				static_cast<unsigned>(file.size()), static_cast<unsigned>(cues.size()));
			return [=]() {
				captions->cues = cues;
				captions->failed = cues.empty();
			};
		});
	}

	// The server is told which track, then asked for the video again with it drawn in.
	void Burn(int at)
	{
		if (chosen_ < 1 || chosen_ > static_cast<int>(extra_->details.subtitles.size()))
			return;
		subtitles_ = true;
		player::Stop();
		const std::string base = g_session.base, token = g_session.token, part = extra_->details.part_id,
						  stream = extra_->details.subtitles[chosen_ - 1].id;
		work::Post(0, [=](int worker) -> work::Done {
			g_session.apis[worker].SelectSubtitle(base, token, part, stream);
			return work::Done();
		});
		seek_to_ = at;
		seek_at_ = GetTickCount() + 600;
	}

	void Round(int which, int cx, int radius, int icon, const std::string &label)
	{
		const int cy = 966;
		const bool focused = menu_ == kNoMenu && focus_ == which;
		const bool usable = item_.type == "episode" ? (which != kPrevious || Neighbour(-1)) && (which != kNext || Neighbour(1))
			: (which != kPrevious && which != kNext) || !extra_->details.chapters.empty();
		if (focused)
			ui::Glow(cx - radius, cy - radius, radius * 2, radius * 2, which == kPlayPause ? 36 : radius, 28, 0xB0F0A81C);
		const bool big = which == kPlayPause; // the play button is a rounded square, the rest are circles
		const int corner = big ? 36 : radius;
		ui::Rect(cx - radius, cy - radius, radius * 2, radius * 2, focused ? kAccent : big ? kSecContainer : 0x30FFFFFF, corner);
		const D3DCOLOR ink = focused ? kAccentInk : usable ? kText : 0x60FFFFFF;
		if (icon)
			ui::Icon(cx, cy, ink, static_cast<ui::IconCode>(icon));
		else
			Centred(ui::kRegular24, cy - ui::LineHeight(ui::kRegular24) / 2, ink, label, cx);
	}

	void DrawMenu()
	{
		const std::vector<std::string> rows = Rows();
		const int w = 560, h = PopMenuHeight(static_cast<int>(rows.size()));
		std::vector<int> icons;
		if (menu_ == kMoreMenu) {
			icons.push_back(ui::kIconReplay);
			icons.push_back(ui::kIconWatched);
			icons.push_back(ui::kIconInfo);
		}
		PopMenu(menu_ == kQualityMenu ? 96 : 1824 - w, 830 - h, w, rows, menu_row_, icons.empty() ? 0 : &icons);
	}

	plex::Item item_;
	std::shared_ptr<Extra> extra_;
	int focus_;
	Menu menu_;
	int menu_row_;
	bool subtitles_;              // the server is drawing them into the picture
	int chosen_;                  // the subtitle menu's row in use, 0 off
	std::shared_ptr<Captions> captions_; // set while the console draws the subtitles
	float controls_, menu_shown_; // how far each has come in, 0 to 1
	bool dismissed_;              // the "Up next" card was closed
	float card_, intro_;
	DWORD drawn_at_;
	int seek_to_; // ms, -1 none
	DWORD seek_at_, shown_until_;
};

} // namespace

ViewPtr MakePlayer(const plex::Item &item, int start_ms)
{
	return ViewPtr(new PlayerView(item, start_ms));
}
