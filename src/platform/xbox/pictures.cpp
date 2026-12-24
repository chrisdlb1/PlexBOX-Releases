#include <xtl.h>
#include <d3dx9.h>
#include <stdio.h>
#include <map>
#include <vector>

#include "log.h"
#include "pictures.h"
#include "work.h"

namespace {

const size_t kBudget = 72 * 1024 * 1024;

struct Entry {
	IDirect3DTexture9 *texture;
	size_t bytes;
	unsigned used; // frame it was last asked for
	bool waiting;
	int failures;
	DWORD arrived;
	Entry() : texture(0), bytes(0), used(0), waiting(false), failures(0), arrived(0) {}
};

IDirect3DDevice9 *g_device;
plex::Api *g_apis;
std::map<std::string, Entry> g_entries;
size_t g_bytes;
unsigned g_frame = 1;
unsigned g_generation;

void Trim()
{
	while (g_bytes > kBudget) {
		std::map<std::string, Entry>::iterator oldest = g_entries.end();
		for (std::map<std::string, Entry>::iterator it = g_entries.begin(); it != g_entries.end(); ++it)
			if (it->second.texture && it->second.used + 2 < g_frame &&
				(oldest == g_entries.end() || it->second.used < oldest->second.used))
				oldest = it;
		if (oldest == g_entries.end())
			return;
		oldest->second.texture->Release();
		g_bytes -= oldest->second.bytes;
		g_entries.erase(oldest);
	}
}

// The texture was decoded on the worker; this only files it (a failed decode comes as 0).
void Arrived(const std::string &key, unsigned generation, IDirect3DTexture9 *texture, size_t bytes)
{
	std::map<std::string, Entry>::iterator it = g_entries.find(key);
	if (generation != g_generation || it == g_entries.end()) {
		if (texture)
			texture->Release();
		return;
	}
	it->second.waiting = false;
	if (!texture) {
		++it->second.failures;
		return;
	}
	it->second.texture = texture;
	it->second.arrived = GetTickCount();
	it->second.bytes = bytes;
	g_bytes += bytes;
	Trim();
}

// Decoding a JPEG takes long enough to drop frames, so it happens here, on a worker.
// resize: the picture came straight from its address at whatever size it has, not from the server at ours.
IDirect3DTexture9 *Decode(const std::string &data, int width, int height, bool resize)
{
	IDirect3DTexture9 *texture = 0;
	// A picture from the server already has the size asked for; FILTER_NONE keeps it from being resampled.
	if (data.empty() || FAILED(D3DXCreateTextureFromFileInMemoryEx(g_device, data.data(),
							static_cast<UINT>(data.size()), width, height, 1, 0, D3DFMT_LIN_X8R8G8B8, D3DPOOL_DEFAULT,
							resize ? D3DX_FILTER_TRIANGLE : D3DX_FILTER_NONE, D3DX_FILTER_NONE, 0, 0, 0, &texture)))
		return 0;
	return texture;
}

// Pictures are kept on the hard drive too, so they are there at once the next time.
#define kFolder DataPath("cache")
const unsigned __int64 kFolderLimit = 300 * 1024 * 1024;

std::string FileFor(const std::string &key)
{
	unsigned __int64 hash = 14695981039346656037ULL; // FNV-1a
	for (size_t i = 0; i < key.size(); ++i)
		hash = (hash ^ static_cast<unsigned char>(key[i])) * 1099511628211ULL;
	char name[192];
	sprintf_s(name, "%s\\%08x%08x.img", kFolder.c_str(), static_cast<unsigned>(hash >> 32), static_cast<unsigned>(hash));
	return name;
}

bool ReadFileWhole(const std::string &path, std::string &data)
{
	FILE *file = 0;
	if (fopen_s(&file, path.c_str(), "rb") != 0 || !file)
		return false;
	fseek(file, 0, SEEK_END);
	const long size = ftell(file);
	fseek(file, 0, SEEK_SET);
	if (size > 0) {
		data.resize(size);
		if (fread(&data[0], 1, size, file) != static_cast<size_t>(size))
			data.clear();
	}
	fclose(file);
	return !data.empty();
}

void WriteFileWhole(const std::string &path, const std::string &data)
{
	FILE *file = 0;
	if (fopen_s(&file, path.c_str(), "wb") != 0 || !file)
		return;
	const bool whole = fwrite(data.data(), 1, data.size(), file) == data.size();
	fclose(file);
	if (!whole)
		DeleteFileA(path.c_str()); // no half pictures
}

// Empties the folder once it has grown past its limit.
void TrimFolder()
{
	CreateDirectoryA(kFolder.c_str(), 0);
	const std::string pattern = kFolder + "\\*";
	std::vector<std::string> names;
	unsigned __int64 total = 0;
	WIN32_FIND_DATAA found;
	const HANDLE search = FindFirstFileA(pattern.c_str(), &found);
	if (search == INVALID_HANDLE_VALUE)
		return;
	do {
		names.push_back(kFolder + "\\" + found.cFileName);
		total += found.nFileSizeLow;
	} while (FindNextFileA(search, &found));
	FindClose(search);
	if (total > kFolderLimit)
		for (size_t i = 0; i < names.size(); ++i)
			DeleteFileA(names[i].c_str());
	Log("pictures: %u kept on the drive", static_cast<unsigned>(names.size()));
}

} // namespace

namespace pictures {

void Init(IDirect3DDevice9 *device, plex::Api *apis)
{
	g_device = device;
	g_apis = apis;
	TrimFolder();
}

IDirect3DTexture9 *Get(const std::string &base, const std::string &token, const std::string &path, int width, int height,
	D3DCOLOR *tint)
{
	if (path.empty())
		return 0;
	char size[32];
	sprintf_s(size, "|%dx%d", width, height);
	const std::string key = path + size;
	Entry &entry = g_entries[key];
	entry.used = g_frame;
	if (entry.texture) {
		if (tint) {
			const DWORD age = GetTickCount() - entry.arrived;
			*tint = age >= 220 ? 0xFFFFFFFF : (static_cast<D3DCOLOR>(age * 255 / 220) << 24) | 0x00FFFFFF;
		}
		return entry.texture;
	}
	if (!entry.waiting && entry.failures < 2) {
		entry.waiting = true;
		const unsigned generation = g_generation;
		work::Post(1, [=](int worker) -> work::Done {
			std::string data;
			const bool direct = base.empty(); // a profile picture: there is no server yet
			const std::string kept = FileFor(key);
			if (!ReadFileWhole(kept, data)) {
				if (direct)
					g_apis[worker].Fetch(path, data);
				else
					g_apis[worker].Picture(base, token, path, width, height, data);
				if (!data.empty())
					WriteFileWhole(kept, data);
			}
			IDirect3DTexture9 *texture = generation == g_generation ? Decode(data, width, height, direct) : 0;
			const size_t bytes = static_cast<size_t>(width) * height * 4;
			return [=]() { Arrived(key, generation, texture, bytes); };
		});
	}
	return 0;
}

void NextFrame()
{
	++g_frame;
}

void Clear()
{
	work::DropPictures();
	++g_generation;
	for (std::map<std::string, Entry>::iterator it = g_entries.begin(); it != g_entries.end(); ++it)
		if (it->second.texture)
			it->second.texture->Release();
	g_entries.clear();
	g_bytes = 0;
}

} // namespace pictures
