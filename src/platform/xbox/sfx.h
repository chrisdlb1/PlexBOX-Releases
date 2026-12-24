// The sounds of the interface: short WAV files in game:\sounds, played through the player's XAudio2 engine.
#pragma once

namespace sfx {

// name: a file in game:\sounds without ".wav". Does nothing if the sound or the audio engine is not there.
void Play(const char *name);
// Loads every sound the app uses and gives each its voice, so none stalls the first time it plays. Call once the audio
// engine is up.
void Preload();
// The next Play does nothing: for a screen that opens late, when the sound already played at the button press.
void SkipNext();

} // namespace sfx
