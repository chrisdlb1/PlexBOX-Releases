// Music playback: the queue, and the song now sounding. It goes on while other screens are shown.
// Everything here is called from the drawing thread.
#pragma once
#include <vector>

#include "plex.h"

namespace jukebox {

void Play(const std::vector<plex::Music> &songs, int first, bool shuffle);
void PlayNext(const plex::Music &song); // after the one sounding
void Add(const std::vector<plex::Music> &songs);
void Jump(int index);                   // to a song of the queue
void Skip(int direction);               // back restarts a song more than 3 seconds in
void Toggle();
void Stop();                            // and empties the queue
void SetShuffle(bool on);
void SetRepeat(bool on);
void Update();                          // once a frame: moves on when a song ends

bool Active();                          // there is a queue
bool Paused();
bool Shuffle();
bool Repeat();
bool Loading();                         // the current song has given no sound yet
const std::vector<plex::Music> &Queue();
int Index();
const plex::Music *Current();           // 0 when nothing is queued
int PositionMs();
int DurationMs();

// What is sounding now: `wave` gets kWave samples from -1 to 1, `spectrum` kBands levels from 0 to 1 (low first).
const int kWave = 512, kBands = 256;
void Analyse(float *wave, float *spectrum);

} // namespace jukebox
