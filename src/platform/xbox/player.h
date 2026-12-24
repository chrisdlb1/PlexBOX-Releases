// Plays one item: asks the server for H.264 with MP3, AAC or AC-3 (the file's own where it can), decodes it and keeps picture and sound together.
#pragma once
#include <xtl.h>
#include <string>

struct IXAudio2;

namespace player {

struct Request {
	std::string key;  // ratingKey
	int start_ms;     // where to begin
	int duration_ms;
	int max_height;   // 1080 or 720
	int max_kbps;
	bool subtitles;   // the server burns in the selected ones
	Request() : start_ms(0), duration_ms(0), max_height(1080), max_kbps(20000), subtitles(false) {}
};

// present: the device's parameters, needed by the video decoder.
// Call before the first frame is shown: the decoder has to be set up by then.
void Init(IDirect3DDevice9 *device, D3DPRESENT_PARAMETERS *present);
// True while the decoder is open: frames must then be swapped, with its queue showing.
bool Decoding();
// Around a Present while not decoding.
void BeforePresent();
void AfterPresent();
void Start(const Request &request);
void Stop(); // also tells the server where we got to
bool Active();
// The audio engine, shared with the interface's sounds (null if it could not start).
IXAudio2 *XAudio();

void Pause(bool paused);
bool Paused();
int PositionMs();
bool Ended();
bool Buffering();
std::string Error(); // empty while all is well

// Draws the current picture, centred, at one video pixel to one screen pixel.
void Draw();
// The last measurements, a few lines of text.
std::string Stats();

} // namespace player
