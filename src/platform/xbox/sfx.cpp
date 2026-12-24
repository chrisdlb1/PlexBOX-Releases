#include <xtl.h>
#include <xaudio2.h>
#include <xma2defs.h>
#include <stdio.h>
#include <map>
#include <string>
#include <vector>

#include "log.h"
#include "player.h"
#include "sfx.h"

namespace sfx {
namespace {

struct Sound {
	bool tried, xma;
	WAVEFORMATEX format;      // PCM sounds
	XMA2WAVEFORMATEX xformat; // XMA sounds (in the console's own byte order)
	std::vector<unsigned char> data; // PCM, already swapped to big endian
	unsigned char *packets;          // XMA: the compressed data, in physical memory aligned to 2 KB
	UINT32 packet_bytes;
	IXAudio2SourceVoice *voice;
	int plays;
	Sound() : tried(false), xma(false), packets(0), packet_bytes(0), voice(0), plays(0)
	{
		memset(&format, 0, sizeof(format));
		memset(&xformat, 0, sizeof(xformat));
	}
};

std::map<std::string, Sound> g_sounds;
bool g_skip_next;

unsigned Le32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<unsigned>(p[3]) << 24; }

// Reads a 16-bit PCM WAV; false for anything else.
bool Load(const std::string &name, Sound &sound)
{
	char path[MAX_PATH];
	sprintf_s(path, "game:\\sounds\\%s.wav", name.c_str());
	FILE *file = 0;
	if (fopen_s(&file, path, "rb") != 0 || !file)
		return false;
	std::vector<unsigned char> bytes;
	unsigned char chunk[4096];
	size_t got;
	while ((got = fread(chunk, 1, sizeof(chunk), file)) > 0)
		bytes.insert(bytes.end(), chunk, chunk + got);
	fclose(file);
	if (bytes.size() < 44 || memcmp(&bytes[0], "RIFF", 4) != 0 || memcmp(&bytes[8], "WAVE", 4) != 0)
		return false;
	bool have_format = false, have_data = false;
	for (size_t at = 12; at + 8 <= bytes.size();) {
		const unsigned size = Le32(&bytes[at + 4]);
		const size_t body = at + 8;
		if (memcmp(&bytes[at], "fmt ", 4) == 0 && size >= 16 && body + 16 <= bytes.size()) {
			const unsigned char *f = &bytes[body];
			sound.format.wFormatTag = static_cast<WORD>(f[0] | f[1] << 8);
			sound.format.nChannels = static_cast<WORD>(f[2] | f[3] << 8);
			sound.format.nSamplesPerSec = Le32(f + 4);
			sound.format.nAvgBytesPerSec = Le32(f + 8);
			sound.format.nBlockAlign = static_cast<WORD>(f[12] | f[13] << 8);
			sound.format.wBitsPerSample = static_cast<WORD>(f[14] | f[15] << 8);
			have_format = sound.format.wFormatTag == 1 && sound.format.wBitsPerSample == 16;
		} else if (memcmp(&bytes[at], "data", 4) == 0) {
			const size_t length = body + size <= bytes.size() ? size : bytes.size() - body;
			sound.data.assign(bytes.begin() + body, bytes.begin() + body + length);
			have_data = true;
		}
		at = body + size + (size & 1);
	}
	return have_format && have_data && !sound.data.empty();
}

// XAudio2 reads these samples as they play, which is why a 16-bit PCM file's bytes are swapped to big endian first.
void SwapBytes(std::vector<unsigned char> &data)
{
	for (size_t i = 0; i + 1 < data.size(); i += 2)
		std::swap(data[i], data[i + 1]);
}

unsigned short Le16(const unsigned char *p) { return static_cast<unsigned short>(p[0] | p[1] << 8); }

// Reads an XMA2 file made by xma2encode. The file's numbers are little endian and the console wants its own order;
// the compressed packets are a bit stream and go in as they are.
bool LoadXma(const std::string &name, Sound &sound)
{
	char path[MAX_PATH];
	sprintf_s(path, "game:\\sounds\\%s.xma", name.c_str());
	FILE *file = 0;
	if (fopen_s(&file, path, "rb") != 0 || !file)
		return false;
	std::vector<unsigned char> bytes;
	unsigned char chunk[4096];
	size_t got;
	while ((got = fread(chunk, 1, sizeof(chunk), file)) > 0)
		bytes.insert(bytes.end(), chunk, chunk + got);
	fclose(file);
	if (bytes.size() < 44 || memcmp(&bytes[0], "RIFF", 4) != 0 || memcmp(&bytes[8], "WAVE", 4) != 0)
		return false;
	bool have_format = false;
	size_t data_at = 0, data_size = 0;
	for (size_t at = 12; at + 8 <= bytes.size();) {
		const unsigned size = Le32(&bytes[at + 4]);
		const size_t body = at + 8;
		if (memcmp(&bytes[at], "fmt ", 4) == 0 && size >= 52 && body + 52 <= bytes.size()) {
			const unsigned char *f = &bytes[body];
			XMA2WAVEFORMATEX &x = sound.xformat;
			x.wfx.wFormatTag = Le16(f);
			x.wfx.nChannels = Le16(f + 2);
			x.wfx.nSamplesPerSec = Le32(f + 4);
			x.wfx.nAvgBytesPerSec = Le32(f + 8);
			x.wfx.nBlockAlign = Le16(f + 12);
			x.wfx.wBitsPerSample = Le16(f + 14);
			x.wfx.cbSize = Le16(f + 16);
			x.NumStreams = Le16(f + 18);
			x.ChannelMask = Le32(f + 20);
			x.SamplesEncoded = Le32(f + 24);
			x.BytesPerBlock = Le32(f + 28);
			x.PlayBegin = Le32(f + 32);
			x.PlayLength = Le32(f + 36);
			x.LoopBegin = Le32(f + 40);
			x.LoopLength = Le32(f + 44);
			x.LoopCount = f[48];
			x.EncoderVersion = f[49];
			x.BlockCount = Le16(f + 50);
			have_format = x.wfx.wFormatTag == WAVE_FORMAT_XMA2;
		} else if (memcmp(&bytes[at], "data", 4) == 0) {
			data_at = body;
			data_size = body + size <= bytes.size() ? size : bytes.size() - body;
		}
		at = body + size + (size & 1);
	}
	if (!have_format || !data_size)
		return false;
	sound.packet_bytes = static_cast<UINT32>((data_size + 2047) & ~static_cast<size_t>(2047));
	sound.packets = static_cast<unsigned char *>(XPhysicalAlloc(sound.packet_bytes, MAXULONG_PTR, 2048, PAGE_READWRITE));
	if (!sound.packets)
		return false;
	memset(sound.packets, 0, sound.packet_bytes);
	memcpy(sound.packets, &bytes[data_at], data_size);
	sound.xma = true;
	return true;
}

// Loads a sound and makes its voice. XMA when there is an .xma file (the console's hardware decodes it), else PCM.
bool Prepare(IXAudio2 *engine, const std::string &name, Sound &sound)
{
	sound.tried = true;
	HRESULT hr = E_FAIL;
	if (LoadXma(name, sound)) {
		hr = engine->CreateSourceVoice(&sound.voice, &sound.xformat.wfx);
		Log("sfx: %s xma %u bytes, voice 0x%08X", name.c_str(), sound.packet_bytes, static_cast<unsigned>(hr));
		if (FAILED(hr)) { // fall back to the plain sound
			XPhysicalFree(sound.packets);
			sound.packets = 0;
			sound.xma = false;
		}
	}
	if (FAILED(hr) && Load(name, sound)) {
		SwapBytes(sound.data);
		hr = engine->CreateSourceVoice(&sound.voice, &sound.format);
		Log("sfx: %s pcm, voice 0x%08X", name.c_str(), static_cast<unsigned>(hr));
	} else if (FAILED(hr)) {
		Log("sfx: %s not found", name.c_str());
	}
	if (FAILED(hr))
		sound.voice = 0;
	return sound.voice != 0;
}

} // namespace

void Play(const char *name)
{
	if (g_skip_next) {
		g_skip_next = false;
		return;
	}
	IXAudio2 *engine = player::XAudio();
	if (!engine || !name || !*name)
		return;
	Sound &sound = g_sounds[name];
	if (!sound.tried)
		Prepare(engine, name, sound);
	if (!sound.voice)
		return;
	if (sound.plays == 1) { // proof, in the log, that the first play ran to its end
		XAUDIO2_VOICE_STATE state;
		sound.voice->GetState(&state);
		Log("sfx: %s earlier play: %d queued, %I64u samples played", name, static_cast<int>(state.BuffersQueued),
			static_cast<unsigned __int64>(state.SamplesPlayed));
	}
	++sound.plays;
	sound.voice->Stop(0);
	sound.voice->FlushSourceBuffers();
	XAUDIO2_BUFFER buffer = {};
	buffer.AudioBytes = sound.xma ? sound.packet_bytes : static_cast<UINT32>(sound.data.size());
	buffer.pAudioData = sound.xma ? sound.packets : &sound.data[0];
	buffer.Flags = XAUDIO2_END_OF_STREAM;
	sound.voice->SubmitSourceBuffer(&buffer);
	sound.voice->Start(0);
}

void SkipNext()
{
	g_skip_next = true;
}

void Preload()
{
	static const char *const names[] = { "dash_snd_channelup", "dash_snd_channeldown", "dash_slot_roll_on", "btn_Focus",
		"dash_vk_focus", "snd_buttonselect", "dash_btn_Select", "dash_btn_Back", "snd_buttonback", "dash_vk_select",
		"dash_vk_select_2", "dash_vk_select_3", "dash_vk_select_4", "btn_selectG" };
	IXAudio2 *engine = player::XAudio();
	if (!engine)
		return;
	for (size_t i = 0; i < sizeof names / sizeof names[0]; ++i) {
		Sound &sound = g_sounds[names[i]];
		if (!sound.tried)
			Prepare(engine, names[i], sound);
	}
}

} // namespace sfx
