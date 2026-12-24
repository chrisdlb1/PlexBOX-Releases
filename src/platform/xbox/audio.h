// Decodes the sound of a transport stream: MP3, AAC (ADTS) or AC-3, so the server can send a file's own track.
#pragma once
#include <stddef.h>

namespace audio {

const int kMaxFrames = 2048;  // sample frames one call can give
const int kMaxChannels = 6;   // in the order front left, right, centre, LFE, back left, right

class Decoder {
public:
	Decoder();
	~Decoder();
	// type: the stream type from the transport stream's tables. False if it cannot be decoded.
	bool Open(int type);
	bool IsOpen() const { return type_ != 0; }
	// Takes at most one frame from the front of data. used is how many bytes to drop; 0 means more are needed.
	// Returns the sample frames written to pcm (room for kMaxFrames * kMaxChannels).
	int Decode(const unsigned char *data, size_t size, size_t &used, short *pcm);
	int Rate() const { return rate_; }
	// 2, or 6 for 5.1 sources; fixed by the first frame that gives sound.
	int Channels() const { return channels_; }

private:
	Decoder(const Decoder &);
	Decoder &operator=(const Decoder &);
	int Mp3(const unsigned char *data, size_t size, size_t &used, short *pcm);
	int Aac(const unsigned char *data, size_t size, size_t &used, short *pcm);
	int Ac3(const unsigned char *data, size_t size, size_t &used, short *pcm);

	int type_, rate_, channels_;
	bool started_;
	void *mp3_, *aac_, *ac3_;
};

} // namespace audio
