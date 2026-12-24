#include <xtl.h>

#include "views.h"

namespace {

class SettingsView : public View {
public:
	SettingsView() : row_(0) {}
	bool HasRail() const { return true; }
	int Cursor() const { return row_; }
	bool PlainMoves() const { return true; }

	void Update(WORD pressed)
	{
		if (pressed & XINPUT_GAMEPAD_DPAD_UP)
			row_ = Clamp(row_ - 1, 0, 2);
		if (pressed & XINPUT_GAMEPAD_DPAD_DOWN)
			row_ = Clamp(row_ + 1, 0, 2);
		if (pressed & XINPUT_GAMEPAD_A) {
			if (row_ == 0)
				nav::SwitchProfile();
			else if (row_ == 1)
				nav::ChooseServer();
			else
				nav::SignOut();
		}
	}

	void Draw()
	{
		ui::Text(ui::kSemi64, kLeft, 54, kText, "Settings");
		static const char *const names[3] = { "Switch profile", "Change server", "Sign out" };
		static const ui::IconCode icons[3] = { ui::kIconPerson, ui::kIconServer, ui::kIconExit };
		for (int i = 0; i < 3; ++i) {
			const int y = 180 + i * 96;
			const bool focused = i == row_;
			if (focused)
				ui::Glow(kLeft, y, 1300, 84, 28, 30, 0x90F0A81C);
			ui::Rect(kLeft, y, 1300, 84, focused ? kAccent : kPanel2, 28);
			ui::Icon(kLeft + 56, y + 42, focused ? kAccentInk : kSoft, icons[i]);
			ui::Text(ui::kSemi30, kLeft + 106, y + (84 - ui::LineHeight(ui::kSemi30)) / 2, focused ? kAccentInk : kText,
				names[i]);
		}
		ui::Text(ui::kRegular24, kLeft, 500, kDim, "PlexBOX " PLEXBOX_VERSION "    GPL-3.0");
	}

private:
	int row_;
};

} // namespace

ViewPtr MakeSettings()
{
	return ViewPtr(new SettingsView);
}
