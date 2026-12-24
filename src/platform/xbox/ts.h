// MPEG transport stream: splits it into whole video access units and runs of audio, with their timestamps.
#pragma once
#include <vector>

namespace ts {

struct Packet {
	std::vector<unsigned char> data;
	__int64 pts; // 90 kHz, -1 if the stream gave none
	Packet() : pts(-1) {}
};

class Demuxer {
public:
	Demuxer() : pmt_pid_(-1), video_pid_(-1), audio_pid_(-1), audio_type_(0), video_type_(0) {}

	// Takes whole 188 byte packets (a segment); appends what became complete.
	void Feed(const unsigned char *data, size_t size, std::vector<Packet> &video, std::vector<Packet> &audio);
	// At the end of the stream: the last unit of each is still being collected.
	void Flush(std::vector<Packet> &video, std::vector<Packet> &audio);
	int VideoType() const { return video_type_; } // what the stream says its video is: 27 H.264, 36 HEVC
	int AudioType() const { return audio_type_; } // 3 or 4: MPEG audio; 15: AAC; 129: AC-3

private:
	struct Stream {
		Packet packet;
		bool open;
		Stream() : open(false) {}
	};

	void Tables(const unsigned char *payload, size_t size, int pid);
	void Payload(Stream &stream, const unsigned char *payload, size_t size, bool start, std::vector<Packet> &out);

	int pmt_pid_, video_pid_, audio_pid_, audio_type_, video_type_;
	Stream video_, audio_;
};

} // namespace ts
