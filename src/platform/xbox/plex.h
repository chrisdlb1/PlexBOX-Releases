// The Plex calls the app makes. All of them block, so they run on a worker thread. Tokens are never logged.
#pragma once
#include <string>
#include <vector>

#include "net.h"

namespace plex {

struct Profile {
	std::string uuid, title, thumb;
	bool has_pin, admin;
};

struct Connection {
	std::string uri;
	bool local, relay;
};

struct Server {
	std::string name, id, token;
	bool owned;
	std::vector<Connection> connections;
};

struct Item {
	std::string key, type; // ratingKey; movie, show, season or episode
	std::string parent_key; // an episode's season
	std::string show_key;   // an episode's show
	std::string title, subtitle, meta, summary;
	std::string poster, wide, backdrop; // server paths of artwork
	int progress;                       // percent watched, 0 if not started
	bool watched;
	int offset_ms, duration_ms;
};

struct Section {
	std::string key, title, type; // movie, show or artist
};

// An artist, album, song or playlist.
struct Music {
	std::string key, type; // ratingKey; artist, album, track or playlist
	std::string title;
	std::string artist, album;       // of an album or song
	std::string artist_key, album_key;
	std::string thumb;               // server path of the artwork
	std::string genre;
	std::string part, codec;         // a song's file on the server, and its sound
	int size;                        // of that file, in bytes
	int year, index, duration_ms, count; // count: the songs in an album or playlist
	bool played;
	Music() : size(0), year(0), index(0), duration_ms(0), count(0), played(false) {}
};

struct Person {
	std::string name, role, thumb;
};

struct Subtitle {
	std::string id, title;
	std::string codec, key; // key: the address of a subtitle that is a file of its own, else empty
	bool selected;
};

struct Chapter {
	int start_ms;
	std::string title;
};

struct Details {
	Item item;
	std::string show_key; // an episode's show
	std::string genres, stream; // "Drama, Comedy"; "1080p  H.264  5.1"
	std::vector<Person> cast;
	std::string part_id;
	std::vector<Subtitle> subtitles;
	std::vector<Chapter> chapters;
	int intro_start_ms, intro_end_ms, credits_ms; // 0 where the server has no marker
	std::string video_codec, video_profile; // "h264", "high"
	bool interlaced;
	int width, height, level, bit_depth, ref_frames, kbps; // of the file's video; 0 if not said
	Details() : interlaced(false), intro_start_ms(0), intro_end_ms(0), credits_ms(0), width(0), height(0), level(0), bit_depth(0),
		ref_frames(0), kbps(0) {}
};

struct Hub {
	std::string title;
	bool wide; // landscape cards
	int kind;  // 0 ordinary, 1 continue watching, 2 on deck
	std::vector<Item> items;
};

// One per thread. client_id names this console to Plex and must stay the same for good.
class Api {
public:
	void SetClientId(const std::string &id) { client_id_ = id; }

	// Sign in by code: the person enters it at plex.tv/link, then CheckPin returns their token.
	bool CreatePin(std::string &id, std::string &code, std::string &error);
	bool CheckPin(const std::string &id, std::string &token, std::string &error); // token stays empty until entered
	bool SignIn(const std::string &email, const std::string &password, std::string &token, std::string &error);

	bool Profiles(const std::string &account_token, std::vector<Profile> &profiles, std::string &error);
	// status 401: wrong PIN. Never retried.
	bool Switch(const std::string &account_token, const std::string &uuid, const std::string &pin, std::string &token,
		int &status, std::string &error);

	bool Servers(const std::string &token, std::vector<Server> &servers, std::string &error);
	// The first connection that answers: at home first, then direct from outside, then Plex's relay.
	bool Reach(const Server &server, std::string &base, std::string &error);
	bool Hubs(const std::string &base, const std::string &token, std::vector<Hub> &hubs, std::string &error);
	bool Sections(const std::string &base, const std::string &token, std::vector<Section> &sections, std::string &error);
	// One page of a list: a library ("/library/sections/1/all?sort=titleSort") or an item's children. total is the
	// whole list's length.
	bool Items(const std::string &base, const std::string &token, const std::string &path, int start, int count,
		std::vector<Item> &items, int &total, std::string &error);
	// One page of a music list; path is the server's, total the whole list's length.
	bool MusicList(const std::string &base, const std::string &token, const std::string &path, int start, int count,
		std::vector<Music> &items, int &total, std::string &error);
	bool Metadata(const std::string &base, const std::string &token, const std::string &key, Details &details,
		std::string &error);
	bool Search(const std::string &base, const std::string &token, const std::string &query, std::vector<Item> &items,
		std::string &error);
	bool SetWatched(const std::string &base, const std::string &token, const std::string &key, bool watched);
	// Takes an item off Continue Watching (it stays in the library, and keeps its place).
	bool RemoveFromContinueWatching(const std::string &base, const std::string &token, const std::string &key);
	// state: playing, paused or stopped. Keeps the place to resume from.
	void Timeline(const std::string &base, const std::string &token, const std::string &key, const std::string &state,
		int time_ms, int duration_ms, const std::string &session = std::string());
	void StopTranscode(const std::string &base, const std::string &token, const std::string &session);
	void SelectSubtitle(const std::string &base, const std::string &token, const std::string &part_id,
		const std::string &stream_id);

	// The words of a text subtitle that has been selected, as a file. False, with the status, if the server gives none.
	bool SubtitleText(const std::string &base, const std::string &token, const std::string &item_key,
		const Subtitle &subtitle, std::string &file, int &status);
	// The image at exactly width x height (the server crops and scales), as JPEG bytes.
	bool Picture(const std::string &base, const std::string &token, const std::string &path, int width, int height,
		std::string &jpeg);
	// Any image address, for profile pictures.
	bool Fetch(const std::string &url, std::string &data);

private:
	void JoinContinueWatching(const std::string &base, const std::string &token, std::vector<Hub> &hubs);
	net::Response Call(const char *method, const std::string &url, const std::string &token,
		const std::string &form = std::string());

	net::Client client_;
	std::string client_id_;
};

} // namespace plex
