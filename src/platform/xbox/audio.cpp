#include <string.h>

#define MINIMP3_IMPLEMENTATION
#define MINIMP3_NO_SIMD
#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <minimp3.h>
#include <neaacdec.h>
extern "C" {
#include <stdint.h>
#include <a52.h>
}
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include "audio.h"
#include "log.h"

namespace audio {
namespace {

short Clip(float v)
{
	return static_cast<short>(v > 32767.0f ? 32767.0f : v < -32768.0f ? -32768.0f : v);
}

int g_aac_logged = 0;

} // namespace

Decoder::Decoder() : type_(0), rate_(0), channels_(0), started_(false), mp3_(0), aac_(0), ac3_(0) {}

Decoder::~Decoder()
{
	delete static_cast<mp3dec_t *>(mp3_);
	if (aac_)
		NeAACDecClose(static_cast<NeAACDecHandle>(aac_));
	if (ac3_)
		a52_free(static_cast<a52_state_t *>(ac3_));
}

bool Decoder::Open(int type)
{
	if (type == 0x03 || type == 0x04) {
		mp3dec_t *mp3 = new mp3dec_t;
		mp3dec_init(mp3);
		mp3_ = mp3;
	} else if (type == 0x0F) {
		NeAACDecHandle aac = NeAACDecOpen();
		if (!aac)
			return false;
		NeAACDecConfigurationPtr config = NeAACDecGetCurrentConfiguration(aac);
		config->outputFormat = FAAD_FMT_16BIT;
		NeAACDecSetConfiguration(aac, config);
		aac_ = aac;
	} else if (type == 0x81) {
		ac3_ = a52_init(0);
		if (!ac3_)
			return false;
	} else {
		return false;
	}
	type_ = type;
	return true;
}

int Decoder::Decode(const unsigned char *data, size_t size, size_t &used, short *pcm)
{
	used = 0;
	return mp3_ ? Mp3(data, size, used, pcm) : aac_ ? Aac(data, size, used, pcm) : ac3_ ? Ac3(data, size, used, pcm) : 0;
}

int Decoder::Mp3(const unsigned char *data, size_t size, size_t &used, short *pcm)
{
	mp3dec_frame_info_t info;
	const int got = mp3dec_decode_frame(static_cast<mp3dec_t *>(mp3_), data, static_cast<int>(size), pcm, &info);
	used = info.frame_bytes;
	if (got <= 0)
		return 0;
	rate_ = info.hz;
	channels_ = 2;
	if (info.channels == 1)
		for (int i = got - 1; i >= 0; --i)
			pcm[i * 2] = pcm[i * 2 + 1] = pcm[i];
	return got;
}

int Decoder::Aac(const unsigned char *data, size_t size, size_t &used, short *pcm)
{
	if (size < 7)
		return 0;
	if (data[0] != 0xFF || (data[1] & 0xF6) != 0xF0) {
		used = 1;
		return 0;
	}
	const size_t length = (data[3] & 3) << 11 | data[4] << 3 | data[5] >> 5;
	if (length < 7) {
		used = 1;
		return 0;
	}
	if (size < length)
		return 0;
	NeAACDecHandle aac = static_cast<NeAACDecHandle>(aac_);
	unsigned char *frame = const_cast<unsigned char *>(data);
	if (!started_) {
		unsigned long rate;
		unsigned char channels;
		const long init = NeAACDecInit(aac, frame, static_cast<unsigned long>(length), &rate, &channels);
		if (init < 0) {
			if (++g_aac_logged <= 5)
				Log("audio: AAC start failed (%ld), header %02x %02x %02x %02x %02x %02x %02x", init, data[0], data[1],
					data[2], data[3], data[4], data[5], data[6]);
			used = length;
			return 0;
		}
		Log("audio: AAC starts, %lu Hz, %u channels, header %02x %02x %02x %02x %02x %02x %02x", rate,
			static_cast<unsigned>(channels), data[0], data[1], data[2], data[3], data[4], data[5], data[6]);
		started_ = true;
	}
	NeAACDecFrameInfo info;
	const short *out = static_cast<const short *>(NeAACDecDecode(aac, &info, frame, static_cast<unsigned long>(length)));
	used = length;
	if (!out || info.error || !info.samples || !info.channels) {
		if (++g_aac_logged <= 8)
			Log("audio: AAC frame gave nothing: error %u (%s), %lu samples, %u channels", static_cast<unsigned>(info.error),
				NeAACDecGetErrorMessage(info.error), static_cast<unsigned long>(info.samples),
				static_cast<unsigned>(info.channels));
		return 0;
	}
	const int in = info.channels, frames = static_cast<int>(info.samples / in);
	if (frames > kMaxFrames) {
		if (++g_aac_logged <= 8)
			Log("audio: AAC frame too big: %d", frames);
		return 0;
	}
	rate_ = static_cast<int>(info.samplerate);
	if (!channels_)
		channels_ = in == 6 ? 6 : 2;
	for (int i = 0; i < frames; ++i, out += in) {
		// front left, right, centre, LFE, back left, right
		float mix[6] = { 0, 0, 0, 0, 0, 0 };
		for (int c = 0; c < in; ++c) {
			const float v = out[c];
			switch (info.channel_position[c]) {
			case FRONT_CHANNEL_LEFT: mix[0] += v; break;
			case FRONT_CHANNEL_RIGHT: mix[1] += v; break;
			case FRONT_CHANNEL_CENTER: mix[2] += v; break;
			case LFE_CHANNEL: mix[3] += v; break;
			case SIDE_CHANNEL_LEFT:
			case BACK_CHANNEL_LEFT: mix[4] += v; break;
			case SIDE_CHANNEL_RIGHT:
			case BACK_CHANNEL_RIGHT: mix[5] += v; break;
			default: mix[4] += v * 0.707f; mix[5] += v * 0.707f; break;
			}
		}
		if (in == 1)
			mix[0] = mix[1] = out[0], mix[2] = 0;
		if (channels_ == 6) {
			for (int c = 0; c < 6; ++c)
				pcm[i * 6 + c] = Clip(mix[c]);
		} else {
			const bool surround = mix[2] != 0 || mix[4] != 0 || mix[5] != 0;
			const float level = in > 2 && surround ? 0.414f : 1.0f; // so the sum cannot clip
			pcm[i * 2] = Clip((mix[0] + 0.707f * (mix[2] + mix[4])) * level);
			pcm[i * 2 + 1] = Clip((mix[1] + 0.707f * (mix[2] + mix[5])) * level);
		}
	}
	return frames;
}

int Decoder::Ac3(const unsigned char *data, size_t size, size_t &used, short *pcm)
{
	if (size < 7)
		return 0;
	unsigned char frame[3840 + 8] = { 0 }; // the largest frame, and room for the reader's last word
	memcpy(frame, data, 7);
	int source = 0, rate = 0, bit_rate = 0;
	const int length = a52_syncinfo(frame, &source, &rate, &bit_rate);
	if (length <= 0 || length > 3840) {
		used = 1;
		return 0;
	}
	if (size < static_cast<size_t>(length))
		return 0;
	memcpy(frame, data, length);
	used = length;
	if (!channels_)
		channels_ = source == (A52_3F2R | A52_LFE) ? 6 : 2;
	const bool full = channels_ == 6 && (source & A52_CHANNEL_MASK) == A52_3F2R;
	int flags = full ? A52_3F2R | (source & A52_LFE) : A52_STEREO | A52_ADJUST_LEVEL;
	sample_t level = 1;
	a52_state_t *state = static_cast<a52_state_t *>(ac3_);
	if (a52_frame(state, frame, &flags, &level, 0))
		return 0;
	const int layout = flags & A52_CHANNEL_MASK;
	const bool lfe = (flags & A52_LFE) != 0;
	memset(pcm, 0, 1536 * channels_ * sizeof(short));
	for (int block = 0; block < 6; ++block) {
		if (a52_block(state))
			return 0;
		const sample_t *planes = a52_samples(state); // 256 per channel: LFE first if there is one
		const sample_t *main = planes + (lfe ? 256 : 0);
		short *to = pcm + block * 256 * channels_;
		for (int i = 0; i < 256; ++i, to += channels_) {
			if (full) { // left, centre, right, surround left, right
				to[0] = Clip(main[i] * 32767);
				to[2] = Clip(main[256 + i] * 32767);
				to[1] = Clip(main[512 + i] * 32767);
				to[3] = lfe ? Clip(planes[i] * 32767) : 0;
				to[4] = Clip(main[768 + i] * 32767);
				to[5] = Clip(main[1024 + i] * 32767);
			} else {
				const bool mono = layout == A52_MONO || layout == A52_CHANNEL1 || layout == A52_CHANNEL2;
				to[0] = Clip(main[i] * 32767);
				to[1] = Clip(main[(mono ? 0 : 256) + i] * 32767);
			}
		}
	}
	rate_ = rate;
	return 1536;
}

} // namespace audio
