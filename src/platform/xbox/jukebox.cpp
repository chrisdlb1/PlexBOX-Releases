// One song at a time: a thread fetches the whole file (or the server's MP3 of it) into memory, another decodes it into an
// XAudio2 voice. FLAC and MP3 files are played as they are; anything else the server converts to MP3 at 320 kbit/s, and
// so is a FLAC that is too large or cannot be decoded.
#include <xtl.h>
#include <xaudio2.h>
#include <ppcintrinsics.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>

#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_OGG
#define DR_FLAC_NO_SIMD
#pragma warning(push, 0)
#include <dr_flac.h>
#pragma warning(pop)

#include "audio.h"
#include "jukebox.h"
#include "log.h"
#include "net.h"
#include "player.h"
#include "views.h"

namespace {

const int kBuffers = 8, kBufferFrames = 4096; // about 0.7 s queued
const size_t kBlock = 1 << 20;                // the song is held in pieces this size, so it never has to be moved
const size_t kBlocks = 128;                   // the most of one song
const size_t kHistory = 1 << 16;              // samples kept for the visualiser: more than is ever queued

struct Song {
	std::string url, timeline_key, session;
	std::vector<std::string> headers;
	CRITICAL_SECTION lock;
	unsigned char *blocks[kBlocks];
	size_t size;  // bytes arrived
	bool flac;    // else MP3
	size_t cursor; // the FLAC decoder's place
	volatile bool quit, fetched, finished, failed;
	HANDLE fetch_thread, sound_thread;
	IXAudio2SourceVoice *voice; // made by the sound thread, read by the others once `rate` is set
	volatile int rate;
	short *pcm; // kBuffers of kBufferFrames stereo frames, physical memory as the video player's
	float history[kHistory]; // mono, by sample number
	Song() : size(0), flac(false), cursor(0), quit(false), fetched(false), finished(false), failed(false), fetch_thread(0),
		sound_thread(0), voice(0), rate(0)
	{
		pcm = static_cast<short *>(XPhysicalAlloc(kBuffers * kBufferFrames * 4, MAXULONG_PTR, 0, PAGE_READWRITE));
		InitializeCriticalSection(&lock);
		memset(history, 0, sizeof history);
		memset(blocks, 0, sizeof blocks);
	}
	~Song()
	{
		if (pcm)
			XPhysicalFree(pcm);
		for (size_t i = 0; i < kBlocks; ++i)
			delete[] blocks[i];
		DeleteCriticalSection(&lock);
	}
};

std::vector<plex::Music> g_queue, g_unshuffled;
int g_index;
bool g_paused, g_shuffle, g_repeat;
Song *g_song;
int g_failures;
DWORD g_reported;

// Under the song's lock.
bool Append(Song &s, const char *data, size_t size)
{
	if (s.size + size > kBlocks * kBlock)
		return false;
	while (size) {
		const size_t block = s.size / kBlock, at = s.size % kBlock;
		const size_t take = size < kBlock - at ? size : kBlock - at;
		if (!s.blocks[block])
			s.blocks[block] = new unsigned char[kBlock];
		memcpy(s.blocks[block] + at, data, take);
		s.size += take;
		data += take;
		size -= take;
	}
	return true;
}

// Under the song's lock. Gives what there is from `from`, up to `size`.
size_t Copy(const Song &s, size_t from, void *to, size_t size)
{
	size_t done = 0;
	while (done < size && from < s.size) {
		const size_t at = from % kBlock;
		size_t take = size - done < kBlock - at ? size - done : kBlock - at;
		if (take > s.size - from)
			take = s.size - from;
		memcpy(static_cast<unsigned char *>(to) + done, s.blocks[from / kBlock] + at, take);
		done += take;
		from += take;
	}
	return done;
}

DWORD WINAPI Fetch(LPVOID parameter)
{
	Song &s = *static_cast<Song *>(parameter);
	net::Client client;
	int status = 0;
	std::string error;
	const DWORD began = GetTickCount();
	const bool ok = client.Download(s.url, s.headers, [&](const char *data, size_t size) -> bool {
		EnterCriticalSection(&s.lock);
		const bool room = Append(s, data, size);
		LeaveCriticalSection(&s.lock);
		return room && !s.quit;
	}, status, error);
	if (!ok && !s.quit) {
		Log("music: the song did not arrive whole (%d %s)", status, error.c_str());
		s.failed = true;
	} else if (ok) {
		Log("music: %u KB in %u ms", static_cast<unsigned>(s.size / 1024), static_cast<unsigned>(GetTickCount() - began));
	}
	s.fetched = true;
	return 0;
}

// An ID3 tag before the sound can hold a picture, whose bytes look like sound to the decoder.
size_t TagLength(const unsigned char *d, size_t size)
{
	if (size < 10 || memcmp(d, "ID3", 3) != 0)
		return 0;
	return 10 + ((d[6] & 0x7F) << 21 | (d[7] & 0x7F) << 14 | (d[8] & 0x7F) << 7 | (d[9] & 0x7F)) + ((d[5] & 0x10) ? 10 : 0);
}

// The FLAC decoder reads the song as it arrives, waiting for what has not.
size_t FlacRead(void *user, void *out, size_t bytes)
{
	Song &s = *static_cast<Song *>(user);
	for (;;) {
		EnterCriticalSection(&s.lock);
		if (s.quit || s.fetched || s.size >= s.cursor + bytes) {
			const size_t got = s.quit ? 0 : Copy(s, s.cursor, out, bytes);
			s.cursor += got;
			LeaveCriticalSection(&s.lock);
			return got;
		}
		LeaveCriticalSection(&s.lock);
		Sleep(10);
	}
}

drflac_bool32 FlacSeek(void *user, int offset, drflac_seek_origin origin)
{
	Song &s = *static_cast<Song *>(user);
	if (origin == DRFLAC_SEEK_END)
		return DRFLAC_FALSE; // the length is not known while it is arriving
	const long long to = (origin == DRFLAC_SEEK_CUR ? static_cast<long long>(s.cursor) : 0) + offset;
	if (to < 0 || to > static_cast<long long>(kBlocks * kBlock))
		return DRFLAC_FALSE;
	s.cursor = static_cast<size_t>(to);
	return DRFLAC_TRUE;
}

drflac_bool32 FlacTell(void *user, drflac_int64 *cursor)
{
	*cursor = static_cast<Song *>(user)->cursor;
	return DRFLAC_TRUE;
}

// Where 16 bit stereo comes from: the MP3 decoder or the FLAC decoder.
class Source {
public:
	explicit Source(Song &s) : song_(s), flac_(0), at_(0), tag_checked_(false), rate_(0), channels_(0)
	{
		if (!s.flac)
			mp3_.Open(0x03);
	}
	~Source()
	{
		if (flac_)
			drflac_close(flac_);
	}
	int Rate() const { return rate_; }
	// Up to audio::kMaxFrames frames into `out` (room for six channels of them). -1 at the end, 0 for none this time.
	int Read(short *out) { return song_.flac ? Flac(out) : Mp3(out); }

private:
	int Flac(short *out)
	{
		if (!flac_) {
			flac_ = drflac_open(FlacRead, FlacSeek, FlacTell, &song_, 0);
			if (!flac_ || !flac_->channels || flac_->channels > 8 || flac_->sampleRate > 192000)
				return -1;
			rate_ = static_cast<int>(flac_->sampleRate);
			channels_ = flac_->channels;
			wide_.resize(audio::kMaxFrames * channels_);
			Log("music: FLAC %d Hz, %d bit, %d channels", rate_, static_cast<int>(flac_->bitsPerSample), channels_);
		}
		const int got = static_cast<int>(drflac_read_pcm_frames_s16(flac_, audio::kMaxFrames, &wide_[0]));
		if (got <= 0)
			return -1;
		for (int i = 0; i < got; ++i) {
			const short *in = &wide_[i * channels_];
			if (channels_ <= 2) {
				out[i * 2] = in[0];
				out[i * 2 + 1] = in[channels_ - 1];
			} else { // front left, right, centre, (LFE,) then the rear ones: mixed down
				const float centre = static_cast<float>(in[2]), back_left = channels_ > 4 ? in[channels_ >= 6 ? 4 : 3] : 0.0f,
					back_right = channels_ > 4 ? in[channels_ >= 6 ? 5 : 4] : 0.0f;
				out[i * 2] = static_cast<short>((in[0] + 0.707f * (centre + back_left)) * 0.414f);
				out[i * 2 + 1] = static_cast<short>((in[1] + 0.707f * (centre + back_right)) * 0.414f);
			}
		}
		return got;
	}

	int Mp3(short *out)
	{
		chunk_.resize(16384);
		size_t have = 0;
		EnterCriticalSection(&song_.lock);
		const bool whole = song_.fetched;
		if (!tag_checked_ && (song_.size >= 10 || whole)) {
			unsigned char head[10];
			at_ = TagLength(head, Copy(song_, 0, head, sizeof head));
			tag_checked_ = true;
		}
		// The decoder wants several frames in view to be sure where one begins.
		if (tag_checked_ && song_.size > at_ && (song_.size - at_ >= chunk_.size() || whole))
			have = Copy(song_, at_, &chunk_[0], chunk_.size());
		LeaveCriticalSection(&song_.lock);

		size_t taken = 0;
		int got = 0;
		if (have)
			got = mp3_.Decode(&chunk_[0], have, taken, out);
		at_ += taken;
		rate_ = mp3_.Rate();
		if (!taken) {
			if (whole)
				return -1;
			Sleep(10); // not enough has arrived
		}
		return got;
	}

	Song &song_;
	drflac *flac_;
	audio::Decoder mp3_;
	std::vector<unsigned char> chunk_;
	std::vector<short> wide_;
	size_t at_;
	bool tag_checked_;
	int rate_, channels_;
};

DWORD WINAPI Sound(LPVOID parameter)
{
	Song &s = *static_cast<Song *>(parameter);
	Source source(s);
	std::vector<short> frame(audio::kMaxFrames * audio::kMaxChannels);
	int held = 0, next = 0;
	unsigned long long samples = 0;
	while (!s.quit && s.pcm) {
		const int got = source.Read(&frame[0]);
		if (got > 0 && !s.voice) {
			WAVEFORMATEX format = {};
			format.wFormatTag = WAVE_FORMAT_PCM;
			format.nChannels = 2;
			format.nSamplesPerSec = source.Rate();
			format.wBitsPerSample = 16;
			format.nBlockAlign = 4;
			format.nAvgBytesPerSec = format.nSamplesPerSec * 4;
			if (FAILED(player::XAudio()->CreateSourceVoice(&s.voice, &format)))
				break;
			__lwsync(); // the voice is seen before the rate that says it is there
			s.rate = source.Rate();
			Log("music: sound at %d Hz", source.Rate());
		}
		if (got > 0) {
			memcpy(s.pcm + next * kBufferFrames * 2 + held * 2, &frame[0], got * 4);
			for (int i = 0; i < got; ++i)
				s.history[static_cast<size_t>(samples + i) & (kHistory - 1)] = (frame[i * 2] + frame[i * 2 + 1]) / 65536.0f;
			samples += got;
			held += got;
		}
		const bool last = got < 0;
		if (s.voice && (held > kBufferFrames - audio::kMaxFrames || (last && held > 0))) {
			XAUDIO2_BUFFER buffer = {};
			buffer.AudioBytes = held * 4;
			buffer.pAudioData = reinterpret_cast<const BYTE *>(s.pcm + next * kBufferFrames * 2);
			s.voice->SubmitSourceBuffer(&buffer);
			next = (next + 1) % kBuffers;
			held = 0;
			XAUDIO2_VOICE_STATE state;
			for (;;) { // wait for room; a paused song waits here
				s.voice->GetState(&state);
				if (state.BuffersQueued < kBuffers - 1 || s.quit)
					break;
				Sleep(10);
			}
		}
		if (last)
			break;
	}
	if (!s.voice)
		s.failed = true;
	while (!s.quit && s.voice) {
		XAUDIO2_VOICE_STATE state;
		s.voice->GetState(&state);
		if (!state.BuffersQueued)
			break;
		Sleep(10);
	}
	s.finished = true;
	return 0;
}

// The voice starts stopped: Update() starts it, so pausing works while a song is still loading.
bool g_started;

void Report(const char *state)
{
	if (!g_song || g_index >= static_cast<int>(g_queue.size()))
		return;
	const std::string base = g_session.base, token = g_session.token, key = g_song->timeline_key,
		session = g_song->session, what = state;
	const int time = jukebox::PositionMs(), duration = jukebox::DurationMs();
	work::Post(0, [=](int worker) -> work::Done {
		g_session.apis[worker].Timeline(base, token, key, what, time, duration, session);
		return work::Done();
	});
}

// Waits for a song's threads and frees it. A download that has stalled is noticed only when it moves again, so this is
// never done on the drawing thread.
DWORD WINAPI Retire(LPVOID parameter)
{
	Song *s = static_cast<Song *>(parameter);
	HANDLE threads[2] = { s->sound_thread, s->fetch_thread };
	for (int i = 0; i < 2; ++i)
		if (threads[i]) {
			WaitForSingleObject(threads[i], INFINITE);
			CloseHandle(threads[i]);
		}
	if (s->voice)
		s->voice->DestroyVoice();
	delete s;
	return 0;
}

void Close()
{
	Song *s = g_song;
	if (!s)
		return;
	g_song = 0;
	s->quit = true;
	if (s->rate)
		s->voice->Stop(0); // silent at once
	CloseHandle(CreateThread(0, 64 * 1024, Retire, s, 0, 0));
}

// convert: ask the server for MP3 even if the file could be played as it is.
void Begin(bool convert = false)
{
	Close();
	g_started = false;
	if (g_queue.empty() || !player::XAudio())
		return;
	const plex::Music &m = g_queue[g_index];
	Song *s = new Song;
	g_song = s;
	s->timeline_key = m.key;
	unsigned char random[8];
	XNetRandom(random, sizeof random);
	char id[20];
	for (int i = 0; i < 8; ++i)
		sprintf_s(id + i * 2, 3, "%02x", random[i]);
	s->session = std::string("plexbox-") + id;
	s->headers.push_back("X-Plex-Token: " + g_session.token);
	s->headers.push_back("X-Plex-Client-Identifier: " + g_session.client_id);
	s->headers.push_back("X-Plex-Product: PlexBOX");
	s->headers.push_back("X-Plex-Version: " PLEXBOX_VERSION);
	s->headers.push_back("X-Plex-Platform: Chrome"); // the server has conversion rules for platforms it knows
	s->headers.push_back("X-Plex-Device: Xbox 360");
	s->headers.push_back("X-Plex-Device-Name: PlexBOX");
	s->headers.push_back("X-Plex-Session-Identifier: " + s->session);
	const bool flac = !convert && m.codec == "flac" && !m.part.empty() && m.size > 0 &&
		static_cast<size_t>(m.size) <= kBlocks * kBlock;
	const bool direct = flac || (!convert && m.codec == "mp3" && !m.part.empty());
	s->flac = flac;
	XAUDIOSPEAKERCONFIG output = 0;
	if (SUCCEEDED(XAudioGetSpeakerConfig(&output)))
		Log("music: the console's sound output setting is 0x%08X (%s)", static_cast<unsigned>(output),
			(output & XAUDIOSPEAKERCONFIG_DIGITAL_DOLBYDIGITAL) ? "Dolby Digital" :
			(output & XAUDIOSPEAKERCONFIG_DIGITAL_WMAPRO) ? "WMA Pro" : "not a Dolby one");
	if (direct) {
		s->url = g_session.base + m.part;
	} else {
		s->headers.push_back("X-Plex-Client-Profile-Extra: "
			"add-transcode-target(type=musicProfile&context=streaming&protocol=http&container=mp3&audioCodec=mp3)");
		s->url = g_session.base + "/music/:/transcode/universal/start.mp3?path=" +
			net::UrlEncode("/library/metadata/" + m.key) +
			"&mediaIndex=0&partIndex=0&protocol=http&directPlay=0&directStreamAudio=1&maxAudioBitrate=320&musicBitrate=320"
			"&location=lan&session=" + s->session;
	}
	Log("music: song %s (%s, %s)", m.key.c_str(), m.codec.c_str(), direct ? "as it is" : "converted to MP3");
	s->fetch_thread = CreateThread(0, 512 * 1024, Fetch, s, CREATE_SUSPENDED, 0);
	XSetThreadProcessor(s->fetch_thread, 2);
	ResumeThread(s->fetch_thread);
	s->sound_thread = CreateThread(0, 128 * 1024, Sound, s, CREATE_SUSPENDED, 0);
	XSetThreadProcessor(s->sound_thread, 3);
	SetThreadPriority(s->sound_thread, THREAD_PRIORITY_HIGHEST);
	ResumeThread(s->sound_thread);
}

void Shuffled(size_t from)
{
	for (size_t i = g_queue.size(); i > from + 1; --i)
		std::swap(g_queue[i - 1], g_queue[from + rand() % (i - from)]);
}

} // namespace

namespace jukebox {

void Play(const std::vector<plex::Music> &songs, int first, bool shuffle)
{
	if (songs.empty())
		return;
	g_queue = songs;
	g_unshuffled = songs;
	g_shuffle = shuffle;
	g_index = first;
	if (shuffle) {
		srand(GetTickCount());
		Shuffled(0);
		g_index = 0;
	}
	g_paused = false;
	g_failures = 0;
	Begin();
}

void PlayNext(const plex::Music &song)
{
	if (g_queue.empty()) {
		Play(std::vector<plex::Music>(1, song), 0, false);
		return;
	}
	g_queue.insert(g_queue.begin() + g_index + 1, song);
	g_unshuffled.push_back(song);
}

void Add(const std::vector<plex::Music> &songs)
{
	if (g_queue.empty()) {
		Play(songs, 0, false);
		return;
	}
	g_queue.insert(g_queue.end(), songs.begin(), songs.end());
	g_unshuffled.insert(g_unshuffled.end(), songs.begin(), songs.end());
}

void Jump(int index)
{
	if (index < 0 || index >= static_cast<int>(g_queue.size()))
		return;
	g_index = index;
	g_paused = false;
	Begin();
}

void Skip(int direction)
{
	const int count = static_cast<int>(g_queue.size());
	if (!count)
		return;
	if (!(direction < 0 && PositionMs() > 3000))
		g_index = (g_index + direction + count) % count;
	g_paused = false;
	Begin();
}

void Toggle()
{
	if (!g_song)
		return;
	g_paused = !g_paused;
	if (g_started && g_song->voice) {
		if (g_paused)
			g_song->voice->Stop(0);
		else
			g_song->voice->Start(0);
	}
	Report(g_paused ? "paused" : "playing");
}

void Stop()
{
	if (g_song)
		Report("stopped");
	Close();
	g_queue.clear();
	g_unshuffled.clear();
	g_index = 0;
	g_paused = false;
}

void SetShuffle(bool on)
{
	if (g_queue.empty() || on == g_shuffle) {
		g_shuffle = on;
		return;
	}
	g_shuffle = on;
	if (on) {
		Shuffled(g_index + 1);
		return;
	}
	const std::string key = g_queue[g_index].key; // back to the order the songs were given in
	g_queue = g_unshuffled;
	for (size_t i = 0; i < g_queue.size(); ++i)
		if (g_queue[i].key == key) {
			g_index = static_cast<int>(i);
			break;
		}
}

void SetRepeat(bool on) { g_repeat = on; }

void Update()
{
	Song *s = g_song;
	if (!s)
		return;
	if (!g_started && s->rate && !g_paused) {
		s->voice->Start(0);
		g_started = true;
		Report("playing");
		g_reported = GetTickCount();
	}
	if (g_started && !g_paused && GetTickCount() - g_reported > 10000) {
		g_reported = GetTickCount();
		Report("playing");
	}
	if (!s->finished && !(s->failed && !s->voice))
		return;
	const bool failed = s->failed;
	if (failed && !s->voice && s->flac) { // it could not be decoded: the server's MP3 of it instead
		Log("music: the FLAC gave no sound; asking for MP3");
		Begin(true);
		return;
	}
	if (failed) {
		Toast("This song could not be played");
		if (++g_failures >= 3) { // the server is not giving songs: do not run through the whole queue
			Stop();
			return;
		}
	} else {
		g_failures = 0;
		Report("stopped");
	}
	if (g_index + 1 < static_cast<int>(g_queue.size()) || g_repeat) {
		g_index = (g_index + 1) % static_cast<int>(g_queue.size());
		Begin();
	} else {
		Stop();
	}
}

bool Active() { return !g_queue.empty(); }
bool Paused() { return g_paused; }
bool Shuffle() { return g_shuffle; }
bool Repeat() { return g_repeat; }
bool Loading() { return g_song && !g_started && !g_paused; }
const std::vector<plex::Music> &Queue() { return g_queue; }
int Index() { return g_index; }
const plex::Music *Current() { return g_queue.empty() ? 0 : &g_queue[g_index]; }

int PositionMs()
{
	if (!g_song || !g_song->voice || !g_song->rate)
		return 0;
	XAUDIO2_VOICE_STATE state;
	g_song->voice->GetState(&state);
	return static_cast<int>(state.SamplesPlayed * 1000 / g_song->rate);
}

int DurationMs()
{
	const plex::Music *m = Current();
	return m && m->duration_ms > 0 ? m->duration_ms : 1;
}

void Analyse(float *wave, float *spectrum)
{
	static float re[kBands * 2], im[kBands * 2], last[kBands];
	const bool live = g_song && g_started && !g_paused;
	unsigned long long played = 0;
	if (live) {
		XAUDIO2_VOICE_STATE state;
		g_song->voice->GetState(&state);
		played = state.SamplesPlayed;
	}
	const int n = kBands * 2; // 512, the same as the wave
	for (int i = 0; i < n; ++i) {
		const float v = live && played + i >= n ? g_song->history[static_cast<size_t>(played + i - n) & (kHistory - 1)] : 0;
		wave[i] = v;
		re[i] = v * (0.5f - 0.5f * cosf(6.2831853f * i / (n - 1)));
		im[i] = 0;
	}
	for (int i = 1, j = 0; i < n; ++i) { // radix 2: reorder, then butterflies
		int bit = n >> 1;
		for (; j & bit; bit >>= 1)
			j ^= bit;
		j |= bit;
		if (i < j)
			std::swap(re[i], re[j]);
	}
	for (int len = 2; len <= n; len <<= 1) {
		const float a = -6.2831853f / len, wr = cosf(a), wi = sinf(a);
		for (int i = 0; i < n; i += len) {
			float cr = 1, ci = 0;
			for (int k = 0; k < len / 2; ++k) {
				const int u = i + k, v = u + len / 2;
				const float xr = re[v] * cr - im[v] * ci, xi = re[v] * ci + im[v] * cr;
				re[v] = re[u] - xr;
				im[v] = im[u] - xi;
				re[u] += xr;
				im[u] += xi;
				const float t = cr * wr - ci * wi;
				ci = cr * wi + ci * wr;
				cr = t;
			}
		}
	}
	for (int i = 0; i < kBands; ++i) {
		// -70 to -10 dB of full scale onto 0 to 1; falls slowly, rises at once
		const float magnitude = sqrtf(re[i] * re[i] + im[i] * im[i]) / (n / 4);
		float level = (20.0f * log10f(magnitude + 1e-6f) + 70.0f) / 60.0f;
		level = level < 0 ? 0 : level > 1 ? 1 : level;
		last[i] = level > last[i] ? level : last[i] * 0.72f + level * 0.28f;
		spectrum[i] = last[i];
	}
}

} // namespace jukebox
