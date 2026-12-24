// The screens.
#pragma once
#include <xtl.h>

namespace app {

void Init(IDirect3DDevice9 *device);
// pressed: buttons newly pressed this frame, as XINPUT_GAMEPAD_* bits.
void Update(WORD pressed, DWORD controller);
void Draw();
bool WantsExit(); // the user chose Exit to Dashboard

} // namespace app
