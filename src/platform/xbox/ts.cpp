#include "ts.h"

namespace ts {

void Demuxer::Tables(const unsigned char *p, size_t size, int pid)
{
	if (size < 1 || 1u + p[0] + 8 > size)
		return;
	const unsigned char *t = p + 1 + p[0]; // past the pointer field
	const size_t left = size - 1 - p[0];
	size_t length = ((t[1] & 0x0F) << 8 | t[2]) + 3;
	if (length > left)
		length = left;
	if (length < 12)
		return;
	const size_t end = length - 4; // the checksum
	if (pid == 0 && t[0] == 0x00) {
		for (size_t i = 8; i + 4 <= end; i += 4)
			if (t[i] != 0 || t[i + 1] != 0) { // program 0 is not a program
				pmt_pid_ = (t[i + 2] & 0x1F) << 8 | t[i + 3];
				return;
			}
	} else if (pid == pmt_pid_ && t[0] == 0x02) {
		size_t i = 12 + ((t[10] & 0x0F) << 8 | t[11]);
		while (i + 5 <= end) {
			const int type = t[i], stream = (t[i + 1] & 0x1F) << 8 | t[i + 2];
			if ((type == 0x1B || type == 0x24) && video_pid_ < 0) {
				video_pid_ = stream;
				video_type_ = type;
			}
			if ((type == 0x03 || type == 0x04 || type == 0x0F || type == 0x81) && audio_pid_ < 0) {
				audio_pid_ = stream;
				audio_type_ = type;
			}
			i += 5 + ((t[i + 3] & 0x0F) << 8 | t[i + 4]);
		}
	}
}

void Demuxer::Payload(Stream &stream, const unsigned char *p, size_t size, bool start, std::vector<Packet> &out)
{
	if (start) {
		if (stream.open && !stream.packet.data.empty()) {
			out.push_back(Packet());
			out.back().data.swap(stream.packet.data);
			out.back().pts = stream.packet.pts;
		}
		stream.open = false;
		stream.packet.data.clear();
		stream.packet.pts = -1;
		if (size < 9 || p[0] != 0 || p[1] != 0 || p[2] != 1)
			return;
		const size_t header = 9 + p[8];
		if (header > size)
			return;
		if ((p[7] & 0x80) && size >= 14)
			stream.packet.pts = (static_cast<__int64>((p[9] >> 1) & 7) << 30) | (p[10] << 22) | ((p[11] >> 1) << 15) |
				(p[12] << 7) | (p[13] >> 1);
		stream.open = true;
		p += header;
		size -= header;
	}
	if (stream.open)
		stream.packet.data.insert(stream.packet.data.end(), p, p + size);
}

void Demuxer::Feed(const unsigned char *data, size_t size, std::vector<Packet> &video, std::vector<Packet> &audio)
{
	for (size_t at = 0; at + 188 <= size; at += 188) {
		const unsigned char *p = data + at;
		if (p[0] != 0x47)
			continue;
		const bool start = (p[1] & 0x40) != 0;
		const int pid = (p[1] & 0x1F) << 8 | p[2];
		const int control = (p[3] >> 4) & 3;
		size_t offset = 4;
		if (control & 2)
			offset += 1 + p[4];
		if (!(control & 1) || offset >= 188)
			continue;
		if (pid == 0 || pid == pmt_pid_) {
			if (start)
				Tables(p + offset, 188 - offset, pid);
		} else if (pid == video_pid_) {
			Payload(video_, p + offset, 188 - offset, start, video);
		} else if (pid == audio_pid_) {
			Payload(audio_, p + offset, 188 - offset, start, audio);
		}
	}
}

void Demuxer::Flush(std::vector<Packet> &video, std::vector<Packet> &audio)
{
	static const unsigned char nothing = 0;
	Payload(video_, &nothing, 0, true, video);
	Payload(audio_, &nothing, 0, true, audio);
}

} // namespace ts
