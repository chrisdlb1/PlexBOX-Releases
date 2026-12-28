#include <xtl.h>
#include <xaudio2.h>
#include <xgraphics.h>
#include <stdio.h>
#include <stdlib.h>
#include <deque>
#include <vector>

#include "audio.h"
#include "h264.h"
#include "jukebox.h"
#include "log.h"
#include "net.h"
#include "player.h"
#include "ts.h"
#include "ui.h"
#include "views.h"

namespace {

const int kAudioBuffers = 24;      // queued in XAudio2 at most
const int kSamplesPerBuffer = 6144; // sample frames; handed over at about 0.1 s
const size_t kVideoAhead = 150;    // pictures held before fetching waits
const int kPictures = 4;           // decoded pictures waiting to be shown

struct Lock {
	CRITICAL_SECTION &section;
	explicit Lock(CRITICAL_SECTION &s) : section(s) { EnterCriticalSection(&section); }
	~Lock() { LeaveCriticalSection(&section); }

private:
	Lock &operator=(const Lock &);
};

// Everything one playback owns.
struct Play {
	player::Request request;
	std::string base, token, session;
	CRITICAL_SECTION lock;
	std::deque<ts::Packet> video, audio;
	volatile bool quit, fetched_all, paused;
	volatile bool passed; // the file's own video, not converted
	int source_kbps;      // the file's own video bitrate, 0 until known
	struct Buffer *buffer; // the disk buffer this playback reads through, owned by the player
	volatile int audio_type; // from the stream's tables
	std::string error;
	volatile int origin_ms; // the time the first fetched piece begins at
	HANDLE fetch_thread, audio_thread;

	// audio
	IXAudio2SourceVoice *voice;
	int rate, channels;
	__int64 audio_start; // pts of the first sample, -1 until known
	short *samples;      // kAudioBuffers of kSamplesPerBuffer frames of up to 6 channels, physical memory
	int next_buffer;

	// video
	std::vector<unsigned char> feeding; // the unit the decoder is reading
	bool decoder_open;
	h264::Frame pictures[kPictures];
	int picture_count;
	h264::Frame shown, retired;
	bool has_shown, has_retired;
	__int64 first_pts;   // of the video, for when there is no sound
	DWORD started_at;    // wall clock at the first picture, for when there is no sound
	__int64 clock_pts;   // last known position
	unsigned frames, shown_count, skipped, waits; // since the last line of measurements
	unsigned taken, draw_ms;                      // pictures out of the decoder; time spent getting and drawing them
	volatile LONG sounds;                         // buffers of sound handed over
	volatile unsigned kbps;                       // of the network, over the last pieces
	std::string stats, server;                    // for the screen; server: what the server says it is doing
	DWORD measured_at;
	// The sound's own clock, watched for stopping: SamplesPlayed that stops moving freezes the picture too.
	unsigned __int64 clock_samples;
	DWORD clock_moved_at;  // when SamplesPlayed last changed
	__int64 clock_pos;     // the position it gave then
	bool clock_seen;
	unsigned voice_kicks;

	Play()
		: quit(false), fetched_all(false), paused(false), passed(false), audio_type(0), origin_ms(0), source_kbps(0), buffer(0), fetch_thread(0), audio_thread(0), voice(0), rate(0), channels(0),
		  audio_start(-1), samples(0), next_buffer(0), decoder_open(false), picture_count(0), has_shown(false),
		  has_retired(false), first_pts(-1), started_at(0), clock_pts(-1), frames(0), shown_count(0), skipped(0), waits(0),
		  taken(0), draw_ms(0), sounds(0), kbps(0), measured_at(0), clock_samples(0), clock_moved_at(0), clock_pos(-1),
		  clock_seen(false), voice_kicks(0)
	{
		InitializeCriticalSection(&lock);
	}
	~Play() { DeleteCriticalSection(&lock); }
};

IDirect3DDevice9 *g_device;
D3DPRESENT_PARAMETERS *g_present;
bool g_decoder_ready;
DWORD g_old_core;
int g_old_priority;
IXAudio2 *g_xaudio;
IXAudio2MasteringVoice *g_master;
Play *g_play;
D3DTexture g_planes[3];

void Fail(Play &p, const std::string &why)
{
	Lock lock(p.lock);
	if (p.error.empty() && !p.quit) {
		p.error = why;
		Log("player: %s", why.c_str());
	}
}

// --- fetching -------------------------------------------------------------------------------------------------------

std::vector<std::string> Headers(const Play &p, bool pass)
{
	std::vector<std::string> headers;
	headers.push_back("X-Plex-Token: " + p.token);
	headers.push_back("X-Plex-Client-Identifier: " + g_session.client_id);
	headers.push_back("X-Plex-Product: PlexBOX");
	headers.push_back("X-Plex-Version: " PLEXBOX_VERSION);
	// The server has conversion rules only for platforms it knows; "Xbox 360" gets "no conversion profile". A
	// browser's rules for HLS suit this player, narrowed by the profile sent with the request.
	headers.push_back("X-Plex-Platform: Chrome");
	headers.push_back("X-Plex-Device: Xbox 360");
	headers.push_back("X-Plex-Device-Name: PlexBOX");
	headers.push_back("X-Plex-Session-Identifier: " + p.session);
	// What this player can take: H.264 up to level 4.1 with MP3, AAC or AC-3, in transport stream segments. A track in
	// one of these is copied; anything else becomes the first named, MP3. add- rather than append- so that this list
	// takes the place of the browser rules'.
	headers.push_back("X-Plex-Client-Profile-Extra: "
		"add-transcode-target(type=videoProfile&context=streaming&protocol=hls&container=mpegts&videoCodec=h264"
		"&audioCodec=mp3,aac,ac3)"
		"+add-limitation(scope=videoCodec&scopeName=h264&type=upperBound&name=video.level&value=41&isRequired=true)"
		"+add-limitation(scope=videoCodec&scopeName=h264&type=upperBound&name=video.bitDepth&value=8&isRequired=true)"
		"+add-limitation(scope=videoAudioCodec&scopeName=mp3&type=upperBound&name=audio.channels&value=2&isRequired=true)"
		"+add-limitation(scope=videoAudioCodec&scopeName=aac&type=upperBound&name=audio.channels&value=6&isRequired=true)"
		"+add-limitation(scope=videoAudioCodec&scopeName=ac3&type=upperBound&name=audio.channels&value=6&isRequired=true)");
	// A file CanPass accepted may have more reference pictures than the server should use when converting.
	headers.back() += std::string("+add-limitation(scope=videoCodec&scopeName=h264&type=upperBound&name=video.refFrames"
		"&value=") + (pass ? "16" : "4") + "&isRequired=true)";
	return headers;
}

// Whether the decoder can take the file's video as it is: progressive H.264 in an 8 bit 4:2:0 profile, up to 1080p
// and level 4.1, its reference pictures within that level, and within the size and bit rate asked for.
bool CanPass(Play &p)
{
	if (p.request.subtitles)
		return false;
	plex::Api api;
	api.SetClientId(g_session.client_id);
	plex::Details d;
	std::string error;
	if (!api.Metadata(p.base, p.token, p.request.key, d, error))
		return false;
	p.source_kbps = d.kbps;
	const bool profile = d.video_profile == "high" || d.video_profile == "main" || d.video_profile == "constrained baseline";
	const int macroblocks = ((d.width + 15) / 16) * ((d.height + 15) / 16);
	const bool fits = d.video_codec == "h264" && profile && !d.interlaced && d.width <= 1920 && d.height <= 1088 &&
		d.height <= p.request.max_height && d.level > 0 && d.level <= 41 && d.bit_depth == 8 &&
		d.ref_frames <= 16 && d.ref_frames * macroblocks <= 32768 && d.kbps <= p.request.max_kbps;
	Log("player: the file is %s %s %dx%d level %d, %d refs%s, %d kbit/s: %s", d.video_codec.c_str(),
		d.video_profile.c_str(), d.width, d.height, d.level, d.ref_frames, d.interlaced ? ", interlaced" : "", d.kbps, fits ? "video passed through as it is" : "video converted by the server");
	return fits;
}

std::string StartUrl(const Play &p, bool pass)
{
	// A converted picture needs about three times the bitrate of a smaller source to look as good, not the menu's
	// ceiling: the server's encoder fills whatever it is allowed, and a 2 Mbit/s episode came back at 19 Mbit/s.
	int cap = p.request.max_kbps;
	if (!pass && p.source_kbps > 0) {
		const int wanted = p.source_kbps * 4 < 10000 ? 10000 : p.source_kbps * 4;
		if (wanted < cap)
			cap = wanted;
	}
	char numbers[160];
	sprintf_s(numbers, "&videoResolution=%s&maxVideoBitrate=%d&offset=%d",
		p.request.max_height >= 1080 ? "1920x1080" : "1280x720", cap, p.request.start_ms / 1000);
	return p.base + "/video/:/transcode/universal/start.m3u8?path=" +
		net::UrlEncode("/library/metadata/" + p.request.key) +
		"&mediaIndex=0&partIndex=0&protocol=hls&fastSeek=1&directPlay=0&directStreamAudio=1&directStream=" +
		std::string(pass ? "1" : "0") +
		""
		"&videoQuality=100&audioBoost=100&subtitleSize=100&location=lan&session=" + p.session +
		(p.request.subtitles ? "&subtitles=burn" : "&subtitles=none") + numbers;
}

// The playlist's piece that holds `seconds`, and where that piece begins, from the #EXTINF lengths.
size_t PieceAt(const std::string &playlist, double seconds, double &begins)
{
	begins = 0;
	size_t index = 0, at = 0;
	while ((at = playlist.find("#EXTINF:", at)) != std::string::npos) {
		at += 8;
		const double length = atof(playlist.c_str() + at);
		if (begins + length > seconds)
			break;
		begins += length;
		++index;
	}
	return index;
}

// The lines of a playlist that are addresses, made absolute.
std::vector<std::string> Addresses(const std::string &playlist, const std::string &url, const std::string &base)
{
	std::vector<std::string> out;
	const std::string folder = url.substr(0, url.rfind('/', url.find('?')) + 1);
	size_t at = 0;
	while (at < playlist.size()) {
		size_t end = playlist.find('\n', at);
		if (end == std::string::npos)
			end = playlist.size();
		std::string line = playlist.substr(at, end - at);
		at = end + 1;
		while (!line.empty() && (line[line.size() - 1] == '\r' || line[line.size() - 1] == ' '))
			line.erase(line.size() - 1);
		if (line.empty() || line[0] == '#')
			continue;
		if (line.compare(0, 4, "http") == 0)
			out.push_back(line);
		else if (line[0] == '/')
			out.push_back(base + line);
		else
			out.push_back(folder + line);
	}
	return out;
}

size_t Queued(Play &p)
{
	Lock lock(p.lock);
	return p.video.size();
}

void Deliver(Play &p, std::vector<ts::Packet> &video, std::vector<ts::Packet> &audio)
{
	Lock lock(p.lock);
	for (size_t i = 0; i < video.size(); ++i) {
		p.video.push_back(ts::Packet());
		p.video.back().pts = video[i].pts;
		p.video.back().data.swap(video[i].data);
	}
	for (size_t i = 0; i < audio.size(); ++i) {
		p.audio.push_back(ts::Packet());
		p.audio.back().pts = audio[i].pts;
		p.audio.back().data.swap(audio[i].data);
	}
	video.clear();
	audio.clear();
}

// --- the disk buffer ------------------------------------------------------------------------------------------------
// The whole converted video is kept on disk as it arrives, so that jumping to another place reads files that are
// already here instead of asking the server for a new conversion. It is dropped when the player is left.

struct Buffer {
	std::string key, session, list_url, folder;
	int height, kbps;
	bool subtitles;
	bool ready;                      // the server has started this conversion
	bool passed;
	std::vector<std::string> headers;
	std::string playlist;            // the complete playlist as the server sent it, once it has
	std::vector<std::string> lines;  // addresses of the pieces, once the playlist is complete
	std::vector<char> state;         // per piece: 0 not here, 1 being fetched, 2 on disk
	size_t first;                    // where playback first began
	bool started;
	unsigned long long used, room;   // bytes on disk, and the most to put there
	CRITICAL_SECTION lock;
	volatile bool quit;
	HANDLE thread;

	Buffer() : height(0), kbps(0), subtitles(false), ready(false), passed(false), first(0), started(false), used(0), room(0),
		quit(false), thread(0)
	{
		InitializeCriticalSection(&lock);
	}
	~Buffer() { DeleteCriticalSection(&lock); }
};

Buffer *g_buffer;

std::string PiecePath(const Buffer &b, size_t index)
{
	char name[32];
	sprintf_s(name, "\\%05u.ts", static_cast<unsigned>(index));
	return b.folder + name;
}

bool ReadFileAll(const std::string &path, std::string &out)
{
	const HANDLE file = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
	if (file == INVALID_HANDLE_VALUE)
		return false;
	const DWORD size = GetFileSize(file, 0);
	out.resize(size);
	DWORD got = 0;
	const bool ok = size != INVALID_FILE_SIZE && (size == 0 || (ReadFile(file, &out[0], size, &got, 0) && got == size));
	CloseHandle(file);
	return ok;
}

bool WriteFileAll(const std::string &path, const std::string &data)
{
	const std::string temp = path + ".part";
	const HANDLE file = CreateFileA(temp.c_str(), GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
	if (file == INVALID_HANDLE_VALUE)
		return false;
	DWORD put = 0;
	const bool ok = WriteFile(file, data.data(), static_cast<DWORD>(data.size()), &put, 0) && put == data.size();
	CloseHandle(file);
	if (!ok || !MoveFileA(temp.c_str(), path.c_str())) {
		DeleteFileA(temp.c_str());
		return false;
	}
	return true;
}

// Deletes a folder's files, and its folders when `deep`, then the folder.
void RemoveTree(const std::string &folder, bool deep)
{
	WIN32_FIND_DATAA found;
	const HANDLE search = FindFirstFileA((folder + "\\*").c_str(), &found);
	if (search != INVALID_HANDLE_VALUE) {
		do {
			const std::string name = found.cFileName;
			if (name == "." || name == "..")
				continue;
			if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
				if (deep)
					RemoveTree(folder + "\\" + name, false);
			} else {
				DeleteFileA((folder + "\\" + name).c_str());
			}
		} while (FindNextFileA(search, &found));
		FindClose(search);
	}
	RemoveDirectoryA(folder.c_str());
}

// Stores a piece that has arrived, if there is room.
void Keep(Buffer &b, size_t index, const std::string &body)
{
	bool room;
	{
		Lock lock(b.lock);
		room = b.used + body.size() <= b.room;
	}
	const bool stored = room && WriteFileAll(PiecePath(b, index), body);
	Lock lock(b.lock);
	if (stored) {
		b.state[index] = 2;
		b.used += body.size();
	} else {
		b.state[index] = 0;
	}
}

// The piece, from disk if it is there, else from the network (and kept). False if it could not be had.
bool GetPiece(Buffer &b, size_t index, net::Client &client, volatile bool &quit, net::Response &out)
{
	out.status = 0;
	out.first_ms = 0;
	out.cipher = "";
	for (;;) {
		if (quit || b.quit)
			return false;
		char was;
		{
			Lock lock(b.lock);
			was = b.state[index];
			if (was == 0)
				b.state[index] = 1;
		}
		if (was == 2) {
			if (ReadFileAll(PiecePath(b, index), out.body)) {
				out.status = 200;
				return true;
			}
			Lock lock(b.lock); // gone from disk: fetch it again
			b.state[index] = 0;
			continue;
		}
		if (was == 0) {
			out = client.Request("GET", b.lines[index], b.headers);
			if (out.status != 200) {
				Lock lock(b.lock);
				b.state[index] = 0;
				return false;
			}
			Keep(b, index, out.body);
			return true;
		}
		Sleep(15); // the downloader has this one
	}
}

DWORD WINAPI Download(LPVOID parameter)
{
	Buffer &b = *static_cast<Buffer *>(parameter);
	net::Client client;
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
	const size_t count = b.lines.size();
	int failures = 0;
	for (size_t k = 0; k < count && !b.quit; ++k) {
		const size_t index = (b.first + k) % count;
		{
			Lock lock(b.lock);
			if (b.state[index] != 0)
				continue;
			if (b.used >= b.room)
				break;
			b.state[index] = 1;
		}
		const DWORD begun = GetTickCount();
		const net::Response piece = client.Request("GET", b.lines[index], b.headers);
		if (piece.status != 200) {
			// Not made yet: the server converts only a little ahead of where the picture is (it is "throttled"), so
			// this waits for it, up to ten minutes.
			{
				Lock lock(b.lock);
				b.state[index] = 0;
			}
			if (++failures > 200)
				break;
			--k;
			for (int i = 0; i < 30 && !b.quit; ++i)
				Sleep(100);
			continue;
		}
		failures = 0;
		Keep(b, index, piece.body);
		Sleep(GetTickCount() - begun); // about half the time: the picture and sound come first
	}
	Log("player: disk buffer %s: %u MB kept", b.quit ? "closed" : "finished", static_cast<unsigned>(b.used >> 20));
	return 0;
}

// Once the playlist is complete: make the folder, see how much room there is, start filling it.
void StartBuffer(Buffer &b, const std::vector<std::string> &lines, size_t first)
{
	b.started = true;
	b.lines = lines;
	b.state.assign(lines.size(), 0);
	b.first = first;
	const std::string root = DataPath("buffer");
	CreateDirectoryA(root.c_str(), 0);
	b.folder = root + "\\" + b.session;
	CreateDirectoryA(b.folder.c_str(), 0);
	ULARGE_INTEGER free_bytes;
	free_bytes.QuadPart = 0;
	const unsigned long long keep_free = 1536ull << 20;
	b.room = 0;
	if (GetDiskFreeSpaceExA(b.folder.c_str(), &free_bytes, 0, 0) && free_bytes.QuadPart > keep_free)
		b.room = free_bytes.QuadPart - keep_free;
	if (b.room > (12ull << 30))
		b.room = 12ull << 30;
	Log("player: disk buffer for %u pieces, room for %u MB", static_cast<unsigned>(lines.size()),
		static_cast<unsigned>(b.room >> 20));
	if (!b.room)
		return;
	b.thread = CreateThread(0, 256 * 1024, Download, &b, CREATE_SUSPENDED, 0);
	XSetThreadProcessor(b.thread, 4);
	ResumeThread(b.thread);
}

DWORD WINAPI Clean(LPVOID parameter)
{
	Buffer *b = static_cast<Buffer *>(parameter);
	if (b->thread) {
		WaitForSingleObject(b->thread, INFINITE);
		CloseHandle(b->thread);
	}
	if (!b->folder.empty())
		RemoveTree(b->folder, false);
	delete b;
	return 0;
}

DWORD WINAPI Fetch(LPVOID parameter)
{
	Play &p = *static_cast<Play *>(parameter);
	net::Client client;
	Buffer &buffer = *p.buffer;
	std::vector<std::string> lines;
	net::Response response;
	std::vector<std::string> headers;
	bool pass;
	if (buffer.ready) { // a jump inside a conversion that is already running: no new start
		pass = buffer.passed;
		headers = buffer.headers;
		lines.push_back(buffer.list_url);
		Log("player: continuing session %s", p.session.c_str());
	} else {
		pass = CanPass(p);
		headers = Headers(p, pass);
		const std::string start = StartUrl(p, pass);
		response = client.Request("GET", start, headers);
		Log("player: start answered %d, %u bytes %s", response.status, static_cast<unsigned>(response.body.size()),
			response.error.c_str());
		// The server sometimes answers 400 to a start soon after another one; asking again a little later works.
		for (int again = 1; response.status == 400 && again <= 30 && !p.quit; ++again) {
			Log("player: the server refused the start (400); asking again in 2 s (%d)", again);
			Sleep(2000);
			response = client.Request("GET", start, headers);
			Log("player: start answered %d", response.status);
		}
		lines = Addresses(response.body, start, p.base);
		if (response.status != 200) { // the server's reason; it holds no token
			Log("player: %s", response.body.substr(0, 300).c_str());
			Log("player: refused request: session %s, %u characters: %s", p.session.c_str(), static_cast<unsigned>(start.size()),
				start.c_str());
		}
		if (response.status != 200 || lines.empty()) {
			char why[96];
			sprintf_s(why, "the server would not start the video (%d)", response.status);
			Fail(p, why);
			return 0;
		}
		buffer.passed = pass;
		buffer.headers = headers;
		buffer.list_url = lines[0];
		buffer.ready = true;
	}
	p.passed = pass;
	const std::string list = lines[0];
	ts::Demuxer demuxer;
	std::vector<ts::Packet> video, audio;
	size_t next = 0, first = 0, fetched_bytes = 0;
	unsigned fetching_ms = 0, pieces = 0;
	bool ended = false, placed = false;
	int empty = 0;
	while (!p.quit) {
		if (!buffer.playlist.empty()) { // complete already: a jump needs no fresh copy
			response.status = 200;
			response.body = buffer.playlist;
		} else {
			response = client.Request("GET", list, headers);
		}
		if (response.status != 200) {
			Log("player: the playlist answered %d %s", response.status, response.error.c_str());
			Fail(p, "the server stopped sending the playlist");
			break;
		}
		ended = response.body.find("#EXT-X-ENDLIST") != std::string::npos;
		if (ended && buffer.playlist.empty())
			buffer.playlist = response.body;
		lines = Addresses(response.body, list, p.base);
		if (!placed && !lines.empty()) {
			double begins = 0;
			next = first = PieceAt(response.body, p.request.start_ms / 1000.0, begins);
			placed = true;
			p.origin_ms = static_cast<int>(begins * 1000);
			Log("player: %u pieces listed, starting at %u (%u ms)", static_cast<unsigned>(lines.size()),
				static_cast<unsigned>(next), static_cast<unsigned>(p.origin_ms));
		}
		if (ended && placed && !buffer.started && !lines.empty())
			StartBuffer(buffer, lines, next);
		if (next >= lines.size()) {
			if (ended)
				break;
			if (++empty > 60) {
				Fail(p, "the server sent no more video");
				break;
			}
			Sleep(500);
			continue;
		}
		empty = 0;
		while (next < lines.size() && !p.quit) {
			if (Queued(p) > kVideoAhead) {
				Sleep(20);
				continue;
			}
			const DWORD begun = GetTickCount();
			net::Response segment;
			if (buffer.started && buffer.lines.size() == lines.size())
				GetPiece(buffer, next, client, p.quit, segment);
			else
				segment = client.Request("GET", lines[next], headers);
			if (p.quit)
				break;
			if (segment.status != 200) {
				char why[96];
				sprintf_s(why, "a piece of the video did not arrive (%d)", segment.status);
				Fail(p, why);
				return 0;
			}
			if (next < first + 3)
				Log("player: segment %u, %u bytes, first byte %u ms, all %u ms, %s", static_cast<unsigned>(next),
					static_cast<unsigned>(segment.body.size()), segment.first_ms,
					static_cast<unsigned>(GetTickCount() - begun), segment.cipher);
			fetched_bytes += segment.body.size();
			fetching_ms += GetTickCount() - begun;
			if (++pieces % 10 == 0 && fetching_ms) {
				Log("player: network %u KB/s over the last 10 pieces, %u KB each, %u pictures waiting",
					static_cast<unsigned>(fetched_bytes / fetching_ms), static_cast<unsigned>(fetched_bytes / 10240),
					static_cast<unsigned>(Queued(p)));
				p.kbps = static_cast<unsigned>(fetched_bytes / fetching_ms) * 8;
				fetched_bytes = 0;
				fetching_ms = 0;
			}
			demuxer.Feed(reinterpret_cast<const unsigned char *>(segment.body.data()), segment.body.size(), video, audio);
			if (next == first) {
				Log("player: arriving: video stream type %d (27 is H.264, 36 is HEVC), audio type %d", demuxer.VideoType(),
					demuxer.AudioType());
				if (demuxer.VideoType() != 0x1B) {
					Fail(p, "the server did not convert the video to H.264");
					return 0;
				}
			}
			if (next == first + 6) { // what the server says it is doing
				std::vector<std::string> json = headers;
				json.push_back("Accept: application/json");
				const net::Response report = client.Request("GET", p.base + "/transcode/sessions", json);
				const size_t from = report.body.find("\"TranscodeSession\"");
				const std::string text = report.body.substr(from == std::string::npos ? 0 : from, 900);
				Log("player: server report %d: %s", report.status, text.substr(0, 450).c_str());
				if (text.size() > 450)
					Log("player: server report: %s", text.substr(450).c_str());
			}
			++next;
			p.audio_type = demuxer.AudioType(); // before the sound it describes is handed over
			Deliver(p, video, audio);
		}
	}
	demuxer.Flush(video, audio);
	Deliver(p, video, audio);
	p.fetched_all = true;
	return 0;
}

// --- sound ----------------------------------------------------------------------------------------------------------

bool MakeVoice(Play &p, int rate, int channels)
{
	WAVEFORMATEX format = {};
	format.wFormatTag = WAVE_FORMAT_PCM;
	format.nChannels = static_cast<WORD>(channels);
	format.nSamplesPerSec = rate;
	format.wBitsPerSample = 16;
	format.nBlockAlign = static_cast<WORD>(channels * 2);
	format.nAvgBytesPerSec = rate * format.nBlockAlign;
	if (FAILED(g_xaudio->CreateSourceVoice(&p.voice, &format)))
		return false;
	p.rate = rate;
	p.channels = channels;
	if (!p.paused)
		p.voice->Start(0);
	return true;
}

void Submit(Play &p, const short *pcm, int frames)
{
	XAUDIO2_VOICE_STATE state;
	for (;;) {
		p.voice->GetState(&state);
		if (state.BuffersQueued < kAudioBuffers - 1 || p.quit)
			break;
		Sleep(10);
	}
	if (p.quit)
		return;
	short *to = p.samples + p.next_buffer * kSamplesPerBuffer * audio::kMaxChannels;
	p.next_buffer = (p.next_buffer + 1) % kAudioBuffers;
	memcpy(to, pcm, frames * p.channels * 2);
	XAUDIO2_BUFFER buffer = {};
	buffer.AudioBytes = frames * p.channels * 2;
	buffer.pAudioData = reinterpret_cast<const BYTE *>(to);
	p.voice->SubmitSourceBuffer(&buffer);
	InterlockedIncrement(&p.sounds);
}

DWORD WINAPI Sound(LPVOID parameter)
{
	Play &p = *static_cast<Play *>(parameter);
	audio::Decoder decoder;
	std::vector<unsigned char> bytes;
	std::vector<short> pcm(kSamplesPerBuffer * audio::kMaxChannels);
	int held = 0; // sample frames collected for the next buffer
	while (!p.quit) {
		ts::Packet packet;
		bool have = false;
		{
			Lock lock(p.lock);
			if (!p.audio.empty()) {
				packet.data.swap(p.audio.front().data);
				packet.pts = p.audio.front().pts;
				p.audio.pop_front();
				have = true;
			}
		}
		if (!have) {
			if (p.fetched_all && held > 0 && p.voice) {
				Submit(p, &pcm[0], held);
				held = 0;
			}
			Sleep(5);
			continue;
		}
		if (p.audio_start < 0 && packet.pts >= 0)
			p.audio_start = packet.pts;
		if (!decoder.IsOpen() && !decoder.Open(p.audio_type)) {
			char why[64];
			sprintf_s(why, "this kind of sound cannot be played (%d)", p.audio_type);
			Fail(p, why);
			return 0;
		}
		bytes.insert(bytes.end(), packet.data.begin(), packet.data.end());
		size_t used = 0;
		while (!p.quit && bytes.size() - used > 0) {
			size_t taken = 0;
			const int got = decoder.Decode(&bytes[used], bytes.size() - used, taken,
				&pcm[held * (p.channels ? p.channels : decoder.Channels())]);
			if (taken == 0)
				break; // the rest is the start of a frame
			used += taken;
			if (got <= 0)
				continue;
			if (!p.voice) {
				if (!MakeVoice(p, decoder.Rate(), decoder.Channels())) {
					Fail(p, "sound could not be opened");
					return 0;
				}
				Log("player: sound type %d, %d Hz, %d channels", p.audio_type, p.rate, p.channels);
			}
			held += got;
			if (held > kSamplesPerBuffer - audio::kMaxFrames) {
				Submit(p, &pcm[0], held);
				held = 0;
			}
		}
		bytes.erase(bytes.begin(), bytes.begin() + used);
	}
	return 0;
}

// --- picture --------------------------------------------------------------------------------------------------------

// Called on the decoder's thread.
bool NextUnit(BYTE **data, DWORD *length, __int64 *stamp)
{
	Play *p = g_play;
	if (!p)
		return false;
	Lock lock(p->lock);
	if (p->video.empty())
		return false;
	p->feeding.swap(p->video.front().data);
	*stamp = p->video.front().pts;
	if (p->first_pts < 0)
		p->first_pts = *stamp;
	p->video.pop_front();
	if (p->feeding.empty())
		return false;
	*data = &p->feeding[0];
	*length = static_cast<DWORD>(p->feeding.size());
	return true;
}

// The position in the stream that should be on screen now, in 90 kHz, or -1.
__int64 Now(Play &p)
{
	if (p.voice && p.audio_start >= 0) {
		XAUDIO2_VOICE_STATE state;
		p.voice->GetState(&state);
		const DWORD tick = GetTickCount();
		if (!p.clock_seen || state.SamplesPlayed != p.clock_samples || p.paused) {
			p.clock_seen = true;
			p.clock_samples = state.SamplesPlayed;
			p.clock_moved_at = tick;
			p.clock_pos = p.audio_start + static_cast<__int64>(state.SamplesPlayed) * 90000 / p.rate;
			return p.clock_pos;
		}
		// The sound has stopped moving (its buffers sit queued and nothing plays). Left alone the picture would freeze
		// with it and the loader would wait for the picture: so the clock runs on by itself, and the voice is woken.
		const DWORD still = tick - p.clock_moved_at;
		if (still < 400)
			return p.clock_pos;
		if (still < 450 || still % 2000 < 20) {
			++p.voice_kicks;
			Log("player: the sound stopped for %u ms (%u buffers queued, %u played); restarting it (%u)",
				static_cast<unsigned>(still), static_cast<unsigned>(state.BuffersQueued),
				static_cast<unsigned>(state.SamplesPlayed), p.voice_kicks);
			p.voice->Stop(0);
			p.voice->Start(0);
		}
		return p.clock_pos + static_cast<__int64>(still) * 90;
	}
	if (p.first_pts < 0 || !p.started_at)
		return -1;
	return p.first_pts + static_cast<__int64>(GetTickCount() - p.started_at) * 90;
}

void SetPlanes(const h264::Frame &f)
{
	XGSetTextureHeader(f.pitch_y, f.height_y, 1, 0, D3DFMT_LIN_L8, 0, 0, 0, 0, &g_planes[0], 0, 0);
	XGSetTextureHeader(f.pitch_c, f.height_c, 1, 0, D3DFMT_LIN_L8, 0, 0, 0, 0, &g_planes[1], 0, 0);
	XGSetTextureHeader(f.pitch_c, f.height_c, 1, 0, D3DFMT_LIN_L8, 0, 0, 0, 0, &g_planes[2], 0, 0);
	XGOffsetResourceAddress(&g_planes[0], reinterpret_cast<void *>(f.y));
	XGOffsetResourceAddress(&g_planes[1], reinterpret_cast<void *>(f.u));
	XGOffsetResourceAddress(&g_planes[2], reinterpret_cast<void *>(f.v));
}

void Advance(Play &p)
{
	if (!p.decoder_open)
		return;
	// The picture replaced last frame is no longer being drawn from.
	if (p.has_retired) {
		g_stage = "handing a picture back";
		h264::Release(p.retired);
		p.has_retired = false;
	}
	g_stage = "taking a picture";
	h264::Pump();
	while (p.picture_count < kPictures && h264::Take(p.pictures[p.picture_count])) {
		++p.picture_count;
		++p.taken;
	}
	g_stage = "choosing a picture";
	if (p.picture_count == 0 || (p.paused && p.has_shown))
		return;
	const __int64 now = Now(p);
	// Show the latest picture that is due; the first one straight away.
	int due = -1;
	for (int i = 0; i < p.picture_count; ++i)
		if (!p.has_shown || (now >= 0 && p.pictures[i].stamp <= now + 1500)) {
			due = i;
			if (!p.has_shown)
				break;
		}
	if (due < 0)
		return;
	++p.shown_count;
	p.skipped += due;
	for (int i = 0; i < due; ++i) // late ones are skipped
		h264::Release(p.pictures[i]);
	if (p.has_shown) {
		p.retired = p.shown;
		p.has_retired = true;
	} else {
		p.started_at = GetTickCount();
		Log("player: first picture, %ux%u", static_cast<unsigned>(p.pictures[due].width),
			static_cast<unsigned>(p.pictures[due].height));
	}
	p.shown = p.pictures[due];
	p.has_shown = true;
	for (int i = due + 1; i < p.picture_count; ++i)
		p.pictures[i - due - 1] = p.pictures[i];
	p.picture_count -= due + 1;
	SetPlanes(p.shown);
}

void Report(const Play &p, const char *state)
{
	const std::string base = p.base, token = p.token, key = p.request.key;
	const int time = player::PositionMs(), duration = p.request.duration_ms;
	const std::string what = state, session = p.session;
	work::Post(0, [=](int worker) -> work::Done {
		g_session.apis[worker].Timeline(base, token, key, what, time, duration, session);
		return work::Done();
	});
}

DWORD g_reported;

} // namespace

namespace player {

void Init(IDirect3DDevice9 *device, D3DPRESENT_PARAMETERS *present)
{
	g_device = device;
	g_present = present;
	RemoveTree(DataPath("buffer"), true); // what a crash or restart left behind
	// Now, before any frame has been shown, so the count of swaps the decoder relies on is right.
	g_decoder_ready = h264::Init(g_device, g_present);
	if (FAILED(XAudio2Create(&g_xaudio, 0, XboxThread5)) || FAILED(g_xaudio->CreateMasteringVoice(&g_master)))
		g_xaudio = 0;
}

IXAudio2 *XAudio()
{
	return g_xaudio;
}

bool Decoding()
{
	return g_play && g_play->decoder_open;
}

void BeforePresent()
{
	if (g_decoder_ready)
		h264::HideQueue();
}

void AfterPresent()
{
	if (g_decoder_ready)
		h264::ShowQueue();
}

void Halt();

// The disk buffer is dropped: its files go, and the server is told to stop converting.
void DropBuffer()
{
	Buffer *b = g_buffer;
	if (!b)
		return;
	g_buffer = 0;
	b->quit = true;
	const std::string base = g_session.base, token = g_session.token, session = b->session;
	work::Post(0, [=](int worker) -> work::Done {
		g_session.apis[worker].StopTranscode(base, token, session);
		return work::Done();
	});
	CloseHandle(CreateThread(0, 64 * 1024, Clean, b, 0, 0)); // waits for the download to notice, then deletes
}

void Start(const Request &request)
{
	jukebox::Stop(); // a film takes over from the music
	Halt();
	// A jump inside the same video, quality and captions reads through the buffer already filling; anything else
	// starts a new one.
	if (g_buffer && (g_buffer->key != request.key || g_buffer->height != request.max_height ||
					 g_buffer->kbps != request.max_kbps || g_buffer->subtitles != request.subtitles))
		DropBuffer();
	if (g_buffer && !g_buffer->playlist.empty()) { // a place that is not on disk needs a conversion started there
		double begins;
		const size_t at = PieceAt(g_buffer->playlist, request.start_ms / 1000.0, begins);
		bool here;
		{
			Lock lock(g_buffer->lock);
			here = g_buffer->started && at < g_buffer->state.size() && g_buffer->state[at] == 2;
		}
		if (!here)
			DropBuffer();
	}
	if (!g_buffer) {
		g_buffer = new Buffer;
		g_buffer->key = request.key;
		g_buffer->height = request.max_height;
		g_buffer->kbps = request.max_kbps;
		g_buffer->subtitles = request.subtitles;
		unsigned char random[8];
		XNetRandom(random, sizeof random);
		char id[20];
		for (int i = 0; i < 8; ++i)
			sprintf_s(id + i * 2, 3, "%02x", random[i]);
		g_buffer->session = std::string("plexbox-") + id;
	}
	Play *p = new Play;
	p->buffer = g_buffer;
	p->request = request;
	p->base = g_session.base;
	p->token = g_session.token;
	p->session = g_buffer->session;
	g_play = p;

	if (!g_decoder_ready || !g_xaudio) {
		Fail(*p, "the video or sound hardware could not be opened");
		return;
	}
	p->samples = static_cast<short *>(
		XPhysicalAlloc(kAudioBuffers * kSamplesPerBuffer * audio::kMaxChannels * sizeof(short), MAXULONG_PTR, 0, PAGE_READWRITE));
	// The decoder's control thread starts on the core that opens it, so this thread opens it here and only then
	// moves to a core of its own, ahead of the decoder's workers so it is never late for a refresh.
	p->decoder_open = p->samples && h264::Open(NextUnit);
	if (p->decoder_open) {
		g_old_core = GetCurrentProcessorNumber();
		g_old_priority = GetThreadPriority(GetCurrentThread());
		XSetThreadProcessor(GetCurrentThread(), 5);
		SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
	}
	if (!p->decoder_open) {
		Fail(*p, "the video decoder could not be opened");
		return;
	}
	Log("player: starting %s at %d ms, up to %d lines", request.key.c_str(), request.start_ms, request.max_height);
	p->fetch_thread = CreateThread(0, 512 * 1024, Fetch, p, CREATE_SUSPENDED, 0);
	XSetThreadProcessor(p->fetch_thread, 2);
	ResumeThread(p->fetch_thread);
	p->audio_thread = CreateThread(0, 128 * 1024, Sound, p, CREATE_SUSPENDED, 0);
	XSetThreadProcessor(p->audio_thread, 3);
	SetThreadPriority(p->audio_thread, THREAD_PRIORITY_HIGHEST); // a late buffer is heard
	ResumeThread(p->audio_thread);
	g_reported = GetTickCount();
}

void Halt()
{
	Play *p = g_play;
	if (!p)
		return;
	if (p->has_shown)
		Report(*p, "stopped");
	p->quit = true;
	if (p->fetch_thread) {
		WaitForSingleObject(p->fetch_thread, INFINITE);
		CloseHandle(p->fetch_thread);
	}
	if (p->audio_thread) {
		WaitForSingleObject(p->audio_thread, INFINITE);
		CloseHandle(p->audio_thread);
	}
	if (p->decoder_open) {
		if (p->has_retired)
			h264::Release(p->retired);
		if (p->has_shown)
			h264::Release(p->shown);
		for (int i = 0; i < p->picture_count; ++i)
			h264::Release(p->pictures[i]);
		g_device->BlockUntilIdle();
		h264::Close();
		XSetThreadProcessor(GetCurrentThread(), g_old_core);
		SetThreadPriority(GetCurrentThread(), g_old_priority);
	}
	g_play = 0;
	if (p->voice)
		p->voice->DestroyVoice();
	if (p->samples)
		XPhysicalFree(p->samples);
	Log("player: stopped");
	delete p;
}

// Leaving the player: the playback ends and so does the buffer.
void Stop()
{
	Halt();
	DropBuffer();
}

bool Active()
{
	return g_play != 0;
}

void Pause(bool paused)
{
	Play *p = g_play;
	if (!p || p->paused == paused)
		return;
	p->paused = paused;
	if (p->voice) {
		if (paused)
			p->voice->Stop(0);
		else
			p->voice->Start(0);
	}
	Report(*p, paused ? "paused" : "playing");
}

bool Paused()
{
	return g_play && g_play->paused;
}

int PositionMs()
{
	Play *p = g_play;
	if (!p)
		return 0;
	const __int64 now = Now(*p);
	if (now >= 0 && p->first_pts >= 0 && now >= p->first_pts)
		p->clock_pts = now;
	if (p->clock_pts < 0)
		return p->request.start_ms;
	const __int64 origin = p->audio_start >= 0 ? p->audio_start : p->first_pts;
	return p->origin_ms + static_cast<int>((p->clock_pts - origin) / 90);
}

bool Ended()
{
	Play *p = g_play;
	if (!p || !p->fetched_all || !p->has_shown || Queued(*p) > 0 || p->picture_count > 0)
		return false;
	XAUDIO2_VOICE_STATE state = {};
	if (p->voice)
		p->voice->GetState(&state);
	return state.BuffersQueued == 0;
}

bool Buffering()
{
	Play *p = g_play;
	if (!p || !p->error.empty())
		return false;
	return !p->has_shown || (!p->fetched_all && !p->paused && p->picture_count == 0 && Queued(*p) == 0);
}

std::string Error()
{
	if (!g_play)
		return std::string();
	Lock lock(g_play->lock);
	return g_play->error;
}

std::string Stats()
{
	return g_play ? g_play->stats : std::string();
}

void Draw()
{
	Play *p = g_play;
	ui::Rect(0, 0, 1920, 1080, 0xFF000000);
	if (!p)
		return;
	const DWORD began = GetTickCount();
	Advance(*p);
	p->draw_ms += GetTickCount() - began;
	++p->frames;
	if (p->has_shown && p->picture_count == 0 && Queued(*p) == 0)
		++p->waits;
	if (GetTickCount() - p->measured_at >= 5000) {
		if (p->measured_at) {
			XAUDIO2_VOICE_STATE state = {};
			if (p->voice)
				p->voice->GetState(&state);
			size_t pictures_waiting, sound_waiting;
			{
				Lock lock(p->lock);
				pictures_waiting = p->video.size();
				sound_waiting = p->audio.size();
			}
			const double seconds = (GetTickCount() - p->measured_at) / 1000.0;
			char text[400];
			sprintf_s(text, "%s    screen %.0f fps    video %.1f fps shown, %.1f decoded    %u dropped    network %.1f Mbit/s",
				p->passed ? "original video" : "converted", p->frames / seconds, p->shown_count / seconds, p->taken / seconds, p->skipped, p->kbps / 1000.0);
			Log("player: %s", text);
			char more[200];
			sprintf_s(more, "waiting: %u pictures, %u sound pieces, %u buffers    sound %.0f buffers/s    %u ms in advance",
				static_cast<unsigned>(pictures_waiting), static_cast<unsigned>(sound_waiting),
				static_cast<unsigned>(state.BuffersQueued), InterlockedExchange(&p->sounds, 0) / seconds, p->draw_ms);
			Log("player: %s", more);
			p->stats = std::string(text) + "\n" + more;
		}
		p->frames = p->shown_count = p->skipped = p->waits = p->taken = p->draw_ms = 0;
		p->measured_at = GetTickCount();
	}
	if (p->has_shown) {
		const h264::Frame &f = p->shown;
		const float u0 = static_cast<float>(f.crop_x) / f.pitch_y, v0 = static_cast<float>(f.crop_y) / f.height_y;
		const float u1 = static_cast<float>(f.crop_x + f.width) / f.pitch_y;
		const float v1 = static_cast<float>(f.crop_y + f.height) / f.height_y;
		// Smaller than the screen: scaled up, keeping its shape, until it meets the screen's edges (a wider film
		// keeps its bars top and bottom).
		int w = static_cast<int>(f.width), h = static_cast<int>(f.height);
		const bool fit = w > 0 && h > 0 && (w < 1920 && h < 1080);
		if (fit) {
			if (w * 1080 > h * 1920) { // wider than the screen: fill the width
				h = (h * 1920 + w / 2) / w;
				w = 1920;
			} else {
				w = (w * 1080 + h / 2) / h;
				h = 1080;
			}
		}
		ui::Video((1920 - w) / 2, (1080 - h) / 2, w, h, &g_planes[0], &g_planes[1], &g_planes[2], u0, v0, u1, v1, fit);
		if (!p->paused && GetTickCount() - g_reported > 10000) {
			g_reported = GetTickCount();
			Report(*p, "playing");
		}
	}
}

} // namespace player
