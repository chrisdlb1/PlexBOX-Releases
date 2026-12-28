#include <xtl.h>
#include <stdio.h>

#include <cJSON.h>

#include "log.h"
#include "plex.h"

namespace {

// Parsed JSON that frees itself.
struct Json {
	cJSON *root;
	explicit Json(const std::string &text) : root(cJSON_Parse(text.c_str())) {}
	~Json() { cJSON_Delete(root); }

private:
	Json(const Json &);
	Json &operator=(const Json &);
};

const cJSON *Get(const cJSON *object, const char *key)
{
	return cJSON_GetObjectItemCaseSensitive(object, key);
}

std::string Str(const cJSON *object, const char *key)
{
	const cJSON *value = Get(object, key);
	if (cJSON_IsString(value))
		return value->valuestring;
	if (cJSON_IsNumber(value)) {
		char number[32];
		sprintf_s(number, "%.0f", value->valuedouble);
		return number;
	}
	return std::string();
}

bool Flag(const cJSON *object, const char *key)
{
	const cJSON *value = Get(object, key);
	return cJSON_IsTrue(value) || (cJSON_IsNumber(value) && value->valuedouble != 0) ||
		(cJSON_IsString(value) && value->valuestring[0] == '1');
}

double Number(const cJSON *object, const char *key)
{
	const cJSON *value = Get(object, key);
	return cJSON_IsNumber(value) ? value->valuedouble : 0;
}

std::string Why(const net::Response &response)
{
	if (response.status == 0)
		return response.error;
	char text[32];
	sprintf_s(text, "error %d", response.status);
	return text;
}

bool Ok(const net::Response &response)
{
	return response.status >= 200 && response.status < 300;
}

std::string Episode(const cJSON *item)
{
	char text[32] = {};
	if (Get(item, "parentIndex") && Get(item, "index"))
		sprintf_s(text, "S%d E%d", static_cast<int>(Number(item, "parentIndex")),
			static_cast<int>(Number(item, "index")));
	return text;
}

plex::Item ReadItem(const cJSON *m)
{
	plex::Item item;
	const std::string type = Str(m, "type");
	const std::string title = Str(m, "title");
	const std::string show = Str(m, "grandparentTitle");
	item.title = title;
	item.summary = Str(m, "summary");
	item.backdrop = Str(m, "art");
	item.poster = Str(m, "thumb");
	item.wide = item.backdrop.empty() ? item.poster : item.backdrop;

	std::string meta = Str(m, "year");
	const std::string rating = Str(m, "contentRating");
	const int minutes = static_cast<int>(Number(m, "duration") / 60000);
	if (!rating.empty())
		meta += (meta.empty() ? "" : "    ") + rating;
	if (minutes > 0) {
		char length[32];
		if (minutes >= 60)
			sprintf_s(length, "%d h %02d min", minutes / 60, minutes % 60);
		else
			sprintf_s(length, "%d min", minutes);
		meta += (meta.empty() ? "" : "    ") + std::string(length);
	}
	item.meta = meta;

	if (type == "episode") {
		item.title = show;
		item.subtitle = Episode(m) + "  \xC2\xB7  " + title;
		item.poster = Str(m, "grandparentThumb");
		const std::string still = Str(m, "thumb");
		item.wide = still.empty() ? item.wide : still;
		if (item.backdrop.empty())
			item.backdrop = Str(m, "grandparentArt");
	} else if (type == "season") {
		item.title = Str(m, "parentTitle");
		item.subtitle = title;
	} else {
		item.subtitle = Str(m, "year");
	}

	item.key = Str(m, "ratingKey");
	item.parent_key = Str(m, "parentRatingKey");
	item.show_key = Str(m, "grandparentRatingKey");
	item.type = type;
	const double duration = Number(m, "duration"), offset = Number(m, "viewOffset");
	item.duration_ms = static_cast<int>(duration);
	item.offset_ms = static_cast<int>(offset);
	if (type == "show" || type == "season")
		item.watched = Number(m, "leafCount") > 0 && Number(m, "viewedLeafCount") >= Number(m, "leafCount");
	else
		item.watched = Number(m, "viewCount") > 0 && offset == 0;
	item.progress = duration > 0 ? static_cast<int>(offset * 100 / duration) : 0;
	return item;
}

// Appends a list's films, shows, seasons and episodes.
void ReadItems(const cJSON *array, std::vector<plex::Item> &items)
{
	const cJSON *m;
	cJSON_ArrayForEach(m, array) {
		const std::string type = Str(m, "type");
		if (type == "movie" || type == "show" || type == "season" || type == "episode")
			items.push_back(ReadItem(m));
	}
}

std::string Tags(const cJSON *array, int most)
{
	std::string out;
	const cJSON *t;
	cJSON_ArrayForEach(t, array) {
		if (most-- <= 0)
			break;
		out += (out.empty() ? "" : ", ") + Str(t, "tag");
	}
	return out;
}

} // namespace

namespace plex {

net::Response Api::Call(const char *method, const std::string &url, const std::string &token, const std::string &form)
{
	std::vector<std::string> headers;
	headers.push_back("Accept: application/json");
	headers.push_back("X-Plex-Product: PlexBOX");
	headers.push_back("X-Plex-Version: " PLEXBOX_VERSION);
	headers.push_back("X-Plex-Client-Identifier: " + client_id_);
	headers.push_back("X-Plex-Platform: Xbox 360");
	headers.push_back("X-Plex-Device: Xbox 360");
	headers.push_back("X-Plex-Device-Name: PlexBOX");
	if (!token.empty())
		headers.push_back("X-Plex-Token: " + token);
	if (!form.empty())
		headers.push_back("Content-Type: application/x-www-form-urlencoded");
	return client_.Request(method, url, headers, form);
}

bool Api::CreatePin(std::string &id, std::string &code, std::string &error)
{
	const net::Response response = Call("POST", "https://plex.tv/api/v2/pins", "");
	Json json(response.body);
	id = Str(json.root, "id");
	code = Str(json.root, "code");
	if (Ok(response) && !id.empty() && !code.empty())
		return true;
	error = Why(response);
	return false;
}

bool Api::CheckPin(const std::string &id, std::string &token, std::string &error)
{
	const net::Response response = Call("GET", "https://plex.tv/api/v2/pins/" + id, "");
	if (!Ok(response)) {
		error = Why(response);
		return false;
	}
	Json json(response.body);
	token = Str(json.root, "authToken");
	return true;
}

bool Api::SignIn(const std::string &email, const std::string &password, std::string &token, std::string &error)
{
	const std::string form = "user%5Blogin%5D=" + net::UrlEncode(email) + "&user%5Bpassword%5D=" +
		net::UrlEncode(password);
	const net::Response response = Call("POST", "https://plex.tv/users/sign_in.json", "", form);
	Json json(response.body);
	const cJSON *user = Get(json.root, "user");
	token = Str(user, "authToken");
	if (token.empty())
		token = Str(user, "authentication_token");
	if (Ok(response) && !token.empty())
		return true;
	error = response.status == 401 ? "Wrong email or password" : Why(response);
	return false;
}

bool Api::Profiles(const std::string &account_token, std::vector<Profile> &profiles, std::string &error)
{
	const net::Response response = Call("GET", "https://plex.tv/api/v2/home/users", account_token);
	if (!Ok(response)) {
		error = Why(response);
		return false;
	}
	Json json(response.body);
	const cJSON *list = cJSON_IsArray(json.root) ? json.root : Get(json.root, "users");
	const cJSON *user;
	cJSON_ArrayForEach(user, list) {
		Profile p;
		p.uuid = Str(user, "uuid");
		p.title = Str(user, "title");
		p.thumb = Str(user, "thumb");
		p.has_pin = Flag(user, "protected") || Flag(user, "hasPassword");
		p.admin = Flag(user, "admin");
		if (!p.uuid.empty())
			profiles.push_back(p);
	}
	Log("plex: %u profiles", static_cast<unsigned>(profiles.size()));
	return true;
}

bool Api::Switch(const std::string &account_token, const std::string &uuid, const std::string &pin, std::string &token,
	int &status, std::string &error)
{
	std::string url = "https://plex.tv/api/v2/home/users/" + uuid + "/switch";
	if (!pin.empty())
		url += "?pin=" + net::UrlEncode(pin);
	const net::Response response = Call("POST", url, account_token);
	status = response.status;
	Json json(response.body);
	token = Str(json.root, "authToken");
	if (Ok(response) && !token.empty())
		return true;
	error = status == 401 || status == 403 ? "Wrong PIN" : status == 429 ? "Too many tries. Wait a minute." : Why(response);
	return false;
}

bool Api::Servers(const std::string &token, std::vector<Server> &servers, std::string &error)
{
	const net::Response response =
		Call("GET", "https://plex.tv/api/v2/resources?includeHttps=1&includeRelay=1", token);
	if (!Ok(response)) {
		error = Why(response);
		return false;
	}
	Json json(response.body);
	const cJSON *device;
	cJSON_ArrayForEach(device, json.root) {
		if (Str(device, "provides").find("server") == std::string::npos)
			continue;
		Server server;
		server.name = Str(device, "name");
		server.id = Str(device, "clientIdentifier");
		server.token = Str(device, "accessToken");
		server.owned = Flag(device, "owned");
		const cJSON *c;
		cJSON_ArrayForEach(c, Get(device, "connections")) {
			Connection connection;
			connection.uri = Str(c, "uri");
			connection.local = Flag(c, "local");
			connection.relay = Flag(c, "relay");
			server.connections.push_back(connection);
		}
		servers.push_back(server);
	}
	Log("plex: %u servers", static_cast<unsigned>(servers.size()));
	return true;
}

bool Api::Reach(const Server &server, std::string &base, std::string &error)
{
	for (int pass = 0; pass < 3; ++pass) {
		for (size_t i = 0; i < server.connections.size(); ++i) {
			const Connection &c = server.connections[i];
			const int rank = c.relay ? 2 : c.local ? 0 : 1;
			if (rank != pass)
				continue;
			const net::Response response = Call("GET", c.uri + "/identity", server.token);
			Log("plex: %s connection %u answered %d %s", rank == 0 ? "home" : rank == 1 ? "outside" : "relay",
				static_cast<unsigned>(i), response.status, response.error.c_str());
			if (Ok(response)) {
				base = c.uri;
				return true;
			}
			error = Why(response);
		}
	}
	return false;
}

bool Api::Hubs(const std::string &base, const std::string &token, std::vector<Hub> &hubs, std::string &error)
{
	const net::Response response = Call("GET", base + "/hubs?count=20&excludeFields=file", token);
	if (!Ok(response)) {
		error = Why(response);
		return false;
	}
	Json json(response.body);
	const cJSON *list = Get(Get(json.root, "MediaContainer"), "Hub");
	const cJSON *h;
	cJSON_ArrayForEach(h, list) {
		Hub hub;
		hub.title = Str(h, "title");
		const std::string id = Str(h, "hubIdentifier");
		const bool deck = id.find("ondeck") != std::string::npos;
		hub.wide = id.find("continue") != std::string::npos || deck;
		hub.kind = deck ? 2 : hub.wide ? 1 : 0;
		const cJSON *m;
		cJSON_ArrayForEach(m, Get(h, "Metadata")) {
			const std::string type = Str(m, "type");
			if (type == "movie" || type == "show" || type == "season" || type == "episode")
				hub.items.push_back(ReadItem(m));
		}
		if (!hub.items.empty())
			hubs.push_back(hub);
	}
	JoinContinueWatching(base, token, hubs);
	// "Popular in Your Libraries" goes below the TV rows: after the last row that is about TV, else at the end.
	size_t popular = hubs.size(), last_tv = hubs.size();
	for (size_t i = 0; i < hubs.size(); ++i) {
		if (hubs[i].title.find("Popular") != std::string::npos)
			popular = i;
		else if (hubs[i].title.find("TV") != std::string::npos || hubs[i].title.find("Show") != std::string::npos)
			last_tv = i;
	}
	if (popular < hubs.size()) {
		const Hub moved = hubs[popular];
		hubs.erase(hubs.begin() + popular);
		if (last_tv > popular && last_tv < hubs.size() + 1)
			--last_tv;
		hubs.insert(hubs.begin() + (last_tv < hubs.size() ? last_tv + 1 : hubs.size()), moved);
	}
	for (size_t i = 0; i < hubs.size(); ++i)
		Log("plex: home row %u: %s", static_cast<unsigned>(i), hubs[i].title.c_str());
	Log("plex: %u rows on the home screen", static_cast<unsigned>(hubs.size()));
	return true;
}

// The server has "Continue Watching" (part way through) and "On Deck" (the next episode); Plex's own apps show one
// row. The server's combined list is used where it has one, else the two are put together here.
void Api::JoinContinueWatching(const std::string &base, const std::string &token, std::vector<Hub> &hubs)
{
	Hub joined;
	joined.title = "Continue Watching";
	joined.wide = true;
	joined.kind = 1;
	const net::Response response = Call("GET", base + "/hubs/continueWatching?count=30&excludeFields=file", token);
	if (Ok(response)) {
		Json json(response.body);
		const cJSON *container = Get(json.root, "MediaContainer");
		const cJSON *h;
		cJSON_ArrayForEach(h, Get(container, "Hub"))
			ReadItems(Get(h, "Metadata"), joined.items);
	}
	const bool from_server = !joined.items.empty();
	std::vector<Hub> rest;
	for (int kind = 1; kind <= 2; ++kind) { // part-watched first, then what comes next
		for (size_t i = 0; i < hubs.size(); ++i) {
			if (hubs[i].kind != kind || from_server)
				continue;
			for (size_t n = 0; n < hubs[i].items.size(); ++n) {
				const Item &item = hubs[i].items[n];
				bool there = false;
				for (size_t j = 0; j < joined.items.size() && !there; ++j)
					there = joined.items[j].key == item.key ||
						(item.type == "episode" && joined.items[j].title == item.title); // one per show
				if (!there)
					joined.items.push_back(item);
			}
		}
	}
	for (size_t i = 0; i < hubs.size(); ++i)
		if (hubs[i].kind == 0)
			rest.push_back(hubs[i]);
	if (!joined.items.empty())
		rest.insert(rest.begin(), joined);
	Log("plex: continue watching %u items, %s (answer %d)", static_cast<unsigned>(joined.items.size()),
		from_server ? "the server's list" : "joined here", response.status);
	hubs.swap(rest);
}

bool Api::Sections(const std::string &base, const std::string &token, std::vector<Section> &sections,
	std::string &error)
{
	const net::Response response = Call("GET", base + "/library/sections", token);
	if (!Ok(response)) {
		error = Why(response);
		return false;
	}
	Json json(response.body);
	const cJSON *d;
	cJSON_ArrayForEach(d, Get(Get(json.root, "MediaContainer"), "Directory")) {
		Section section;
		section.key = Str(d, "key");
		section.title = Str(d, "title");
		section.type = Str(d, "type");
		if (section.type == "movie" || section.type == "show" || section.type == "artist")
			sections.push_back(section);
	}
	Log("plex: %u libraries", static_cast<unsigned>(sections.size()));
	return true;
}

bool Api::Items(const std::string &base, const std::string &token, const std::string &path, int start, int count,
	std::vector<Item> &items, int &total, std::string &error)
{
	char page[96];
	sprintf_s(page, "%cX-Plex-Container-Start=%d&X-Plex-Container-Size=%d",
		path.find('?') == std::string::npos ? '?' : '&', start, count);
	const net::Response response = Call("GET", base + path + page, token);
	if (!Ok(response)) {
		error = Why(response);
		return false;
	}
	Json json(response.body);
	const cJSON *container = Get(json.root, "MediaContainer");
	ReadItems(Get(container, "Metadata"), items);
	total = static_cast<int>(Number(container, "totalSize"));
	if (total == 0)
		total = static_cast<int>(Number(container, "size"));
	return true;
}

bool Api::MusicList(const std::string &base, const std::string &token, const std::string &path, int start, int count,
	std::vector<Music> &items, int &total, std::string &error)
{
	char page[96];
	sprintf_s(page, "%cX-Plex-Container-Start=%d&X-Plex-Container-Size=%d",
		path.find('?') == std::string::npos ? '?' : '&', start, count);
	const net::Response response = Call("GET", base + path + page, token);
	if (!Ok(response)) {
		error = Why(response);
		return false;
	}
	Json json(response.body);
	const cJSON *container = Get(json.root, "MediaContainer");
	const cJSON *m;
	cJSON_ArrayForEach(m, Get(container, "Metadata")) {
		Music item;
		item.type = Str(m, "type");
		if (item.type != "artist" && item.type != "album" && item.type != "track" && item.type != "playlist")
			continue;
		item.key = Str(m, "ratingKey");
		item.title = Str(m, "title");
		item.thumb = Str(m, "thumb");
		item.year = static_cast<int>(Number(m, "year"));
		item.index = static_cast<int>(Number(m, "index"));
		item.duration_ms = static_cast<int>(Number(m, "duration"));
		item.count = static_cast<int>(Number(m, "leafCount"));
		item.played = Number(m, "lastViewedAt") > 0;
		item.genre = Tags(Get(m, "Genre"), 2);
		if (item.type == "album") {
			item.artist = Str(m, "parentTitle");
			item.artist_key = Str(m, "parentRatingKey");
		} else if (item.type == "track") {
			// a compilation's song names its own performer in originalTitle
			item.artist = Str(m, "originalTitle");
			if (item.artist.empty())
				item.artist = Str(m, "grandparentTitle");
			item.artist_key = Str(m, "grandparentRatingKey");
			item.album = Str(m, "parentTitle");
			item.album_key = Str(m, "parentRatingKey");
			if (item.thumb.empty())
				item.thumb = Str(m, "parentThumb");
			const cJSON *media = cJSON_GetArrayItem(Get(m, "Media"), 0);
			item.codec = Str(media, "audioCodec");
			const cJSON *part = cJSON_GetArrayItem(Get(media, "Part"), 0);
			item.part = Str(part, "key");
			item.size = static_cast<int>(Number(part, "size"));
		} else if (item.type == "playlist") {
			item.thumb = Str(m, "composite");
		}
		items.push_back(item);
	}
	total = static_cast<int>(Number(container, "totalSize"));
	if (total == 0)
		total = static_cast<int>(Number(container, "size"));
	return true;
}

bool Api::Metadata(const std::string &base, const std::string &token, const std::string &key, Details &details,
	std::string &error)
{
	const net::Response response = Call("GET", base + "/library/metadata/" + key + "?includeChapters=1&includeMarkers=1", token);
	if (!Ok(response)) {
		error = Why(response);
		return false;
	}
	Json json(response.body);
	const cJSON *m = cJSON_GetArrayItem(Get(Get(json.root, "MediaContainer"), "Metadata"), 0);
	if (!m) {
		error = "nothing there";
		return false;
	}
	details.item = ReadItem(m);
	details.show_key = Str(m, "grandparentRatingKey");
	details.genres = Tags(Get(m, "Genre"), 3);
	const cJSON *media = cJSON_GetArrayItem(Get(m, "Media"), 0);
	if (media) {
		std::string resolution = Str(media, "videoResolution");
		if (!resolution.empty() && resolution[resolution.size() - 1] >= '0' && resolution[resolution.size() - 1] <= '9')
			resolution += "p";
		std::string codec = Str(media, "videoCodec");
		for (size_t i = 0; i < codec.size(); ++i)
			if (codec[i] >= 'a' && codec[i] <= 'z')
				codec[i] -= 32;
		const int channels = static_cast<int>(Number(media, "audioChannels"));
		details.stream = resolution + "    " + codec +
			(channels == 8 ? "    7.1" : channels == 6 ? "    5.1" : channels == 2 ? "    Stereo" : "");
	}
	const cJSON *part = cJSON_GetArrayItem(Get(media, "Part"), 0);
	details.part_id = Str(part, "id");
	const cJSON *stream;
	cJSON_ArrayForEach(stream, Get(part, "Stream")) {
		if (Number(stream, "streamType") != 3)
			continue;
		Subtitle subtitle;
		subtitle.id = Str(stream, "id");
		subtitle.title = Str(stream, "extendedDisplayTitle");
		if (subtitle.title.empty())
			subtitle.title = Str(stream, "displayTitle");
		subtitle.selected = Flag(stream, "selected");
		subtitle.codec = Str(stream, "codec");
		subtitle.key = Str(stream, "key");
		details.subtitles.push_back(subtitle);
	}
	details.video_codec = Str(media, "videoCodec");
	details.width = static_cast<int>(Number(media, "width"));
	details.height = static_cast<int>(Number(media, "height"));
	details.kbps = static_cast<int>(Number(media, "bitrate"));
	cJSON_ArrayForEach(stream, Get(part, "Stream")) {
		if (Number(stream, "streamType") != 1)
			continue;
		details.level = static_cast<int>(Number(stream, "level"));
		details.bit_depth = static_cast<int>(Number(stream, "bitDepth"));
		details.ref_frames = static_cast<int>(Number(stream, "refFrames"));
		details.video_profile = Str(stream, "profile");
		details.interlaced = Str(stream, "scanType") == "interlaced";
	}
	const cJSON *c;
	cJSON_ArrayForEach(c, Get(m, "Chapter")) {
		Chapter chapter;
		chapter.start_ms = static_cast<int>(Number(c, "startTimeOffset"));
		chapter.title = Str(c, "tag");
		details.chapters.push_back(chapter);
	}
	cJSON_ArrayForEach(c, Get(m, "Marker")) {
		const std::string type = Str(c, "type");
		if (type == "intro") {
			details.intro_start_ms = static_cast<int>(Number(c, "startTimeOffset"));
			details.intro_end_ms = static_cast<int>(Number(c, "endTimeOffset"));
		} else if (type == "credits" && !details.credits_ms) {
			details.credits_ms = static_cast<int>(Number(c, "startTimeOffset"));
		}
	}
	const cJSON *r;
	cJSON_ArrayForEach(r, Get(m, "Role")) {
		Person person;
		person.name = Str(r, "tag");
		person.role = Str(r, "role");
		person.thumb = Str(r, "thumb");
		details.cast.push_back(person);
		if (details.cast.size() >= 20)
			break;
	}
	return true;
}

bool Api::Search(const std::string &base, const std::string &token, const std::string &query, std::vector<Item> &items,
	std::string &error)
{
	const net::Response response =
		Call("GET", base + "/hubs/search?limit=18&query=" + net::UrlEncode(query), token);
	if (!Ok(response)) {
		error = Why(response);
		return false;
	}
	Json json(response.body);
	const cJSON *h;
	cJSON_ArrayForEach(h, Get(Get(json.root, "MediaContainer"), "Hub")) {
		ReadItems(Get(h, "Metadata"), items);
		const cJSON *m;
		cJSON_ArrayForEach(m, Get(h, "Metadata")) { // artists and albums; a song is found by way of them
			const std::string type = Str(m, "type");
			if (type != "artist" && type != "album")
				continue;
			Item item = ReadItem(m);
			item.subtitle = type == "album" ? Str(m, "parentTitle") : "Artist";
			item.show_key = Str(m, "parentRatingKey"); // an album's artist
			items.push_back(item);
		}
	}
	return true;
}

bool Api::SetWatched(const std::string &base, const std::string &token, const std::string &key, bool watched)
{
	return Ok(Call("GET", base + (watched ? "/:/scrobble" : "/:/unscrobble") +
		"?identifier=com.plexapp.plugins.library&key=" + key, token));
}

bool Api::RemoveFromContinueWatching(const std::string &base, const std::string &token, const std::string &key)
{
	return Ok(Call("PUT", base + "/actions/removeFromContinueWatching?ratingKey=" + key, token));
}

void Api::Timeline(const std::string &base, const std::string &token, const std::string &key, const std::string &state,
	int time_ms, int duration_ms, const std::string &session)
{
	char times[64];
	sprintf_s(times, "&time=%d&duration=%d", time_ms, duration_ms);
	// The same identity as the video request, so the server ties this report to the conversion it is running; sent
	// as another client it showed the stream on the dashboard as a separate, direct-played one.
	std::vector<std::string> headers;
	headers.push_back("Accept: application/json");
	headers.push_back("X-Plex-Token: " + token);
	headers.push_back("X-Plex-Client-Identifier: " + client_id_);
	headers.push_back("X-Plex-Product: PlexBOX");
	headers.push_back("X-Plex-Version: " PLEXBOX_VERSION);
	headers.push_back("X-Plex-Platform: Chrome");
	headers.push_back("X-Plex-Device: Xbox 360");
	headers.push_back("X-Plex-Device-Name: PlexBOX");
	if (!session.empty())
		headers.push_back("X-Plex-Session-Identifier: " + session);
	client_.Request("GET", base + "/:/timeline?ratingKey=" + key + "&key=" + net::UrlEncode("/library/metadata/" + key) +
		"&identifier=com.plexapp.plugins.library&state=" + state + times, headers, "");
}

void Api::StopTranscode(const std::string &base, const std::string &token, const std::string &session)
{
	Call("GET", base + "/video/:/transcode/universal/stop?session=" + session, token);
}

void Api::SelectSubtitle(const std::string &base, const std::string &token, const std::string &part_id,
	const std::string &stream_id)
{
	Call("PUT", base + "/library/parts/" + part_id + "?subtitleStreamID=" + stream_id + "&allParts=1", token);
}

bool Api::SubtitleText(const std::string &base, const std::string &token, const std::string &item_key,
	const Subtitle &subtitle, std::string &file, int &status)
{
	// The same platform as the player names: the server has no conversion rules for an Xbox 360.
	std::vector<std::string> headers;
	headers.push_back("X-Plex-Token: " + token);
	headers.push_back("X-Plex-Client-Identifier: " + client_id_);
	headers.push_back("X-Plex-Product: PlexBOX");
	headers.push_back("X-Plex-Version: " PLEXBOX_VERSION);
	headers.push_back("X-Plex-Platform: Chrome");
	headers.push_back("X-Plex-Device: Xbox 360");
	std::string url = base + subtitle.key;
	const std::string session = "plexbox-sub-" + item_key + "-" + subtitle.id;
	if (subtitle.key.empty()) // inside the video file: the server takes it out
		url = base + "/video/:/transcode/universal/subtitles?path=" + net::UrlEncode("/library/metadata/" + item_key) +
			"&mediaIndex=0&partIndex=0&protocol=hls&directPlay=0&directStream=1&subtitles=auto&location=lan&session=" + session;
	const net::Response response = client_.Request("GET", url, headers);
	status = response.status;
	file = response.body;
	if (subtitle.key.empty())
		StopTranscode(base, token, session);
	return status == 200;
}

bool Api::Picture(const std::string &base, const std::string &token, const std::string &path, int width, int height,
	std::string &jpeg)
{
	char size[64];
	sprintf_s(size, "?width=%d&height=%d&minSize=1&upscale=1&format=jpeg&url=", width, height);
	const net::Response response = Call("GET", base + "/photo/:/transcode" + size + net::UrlEncode(path), token);
	if (!Ok(response))
		return false;
	jpeg = response.body;
	return true;
}

bool Api::Fetch(const std::string &url, std::string &data)
{
	const net::Response response = Call("GET", url, "");
	if (!Ok(response))
		return false;
	data = response.body;
	return true;
}

} // namespace plex
