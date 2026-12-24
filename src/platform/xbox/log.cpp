#include <xtl.h>
#include <winsockx.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "log.h"

const char *volatile g_stage = "starting";

namespace {

HANDLE g_file = INVALID_HANDLE_VALUE;
SOCKET g_socket = INVALID_SOCKET;
sockaddr_in g_pc;
unsigned long g_sequence = 0;

// net_log.txt holds "<PC address> <port>". Without it there is only the file.
void OpenNetwork()
{
	FILE *file = 0;
	if (fopen_s(&file, DataPath("net_log.txt").c_str(), "r") != 0 || !file)
		return;
	char address[16] = {};
	unsigned port = 0;
	const int read = fscanf_s(file, "%15s %u", address, static_cast<unsigned>(sizeof address), &port);
	fclose(file);
	if (read != 2)
		return;

	g_socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (g_socket == INVALID_SOCKET)
		return;
	// Marks the socket as unencrypted, which a retail kernel needs to reach an ordinary PC.
	BOOL insecure = TRUE;
	setsockopt(g_socket, SOL_SOCKET, 0x5801, reinterpret_cast<const char *>(&insecure), sizeof insecure);
	memset(&g_pc, 0, sizeof g_pc);
	g_pc.sin_family = AF_INET;
	g_pc.sin_port = htons(static_cast<u_short>(port));
	g_pc.sin_addr.s_addr = inet_addr(address);
}

bool Writable(const std::string &folder)
{
	CreateDirectoryA(folder.c_str(), 0);
	const std::string probe = folder + "write_probe";
	const HANDLE file = CreateFileA(probe.c_str(), GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
	if (file == INVALID_HANDLE_VALUE)
		return false;
	CloseHandle(file);
	DeleteFileA(probe.c_str());
	return true;
}

} // namespace

std::string DataPath(const char *name)
{
	static std::string folder;
	if (folder.empty()) {
		// Carry settings and sign-in over from the folder used under the old name.
		MoveFileA("hdd:\\PlexBOXLegacy", "hdd:\\PlexBOX");
		MoveFileA("\\Device\\Harddisk0\\Partition1\\PlexBOXLegacy", "\\Device\\Harddisk0\\Partition1\\PlexBOX");
		static const char *const candidates[] = { "game:\\", "hdd:\\PlexBOX\\",
			"\\Device\\Harddisk0\\Partition1\\PlexBOX\\" };
		folder = candidates[0];
		for (int i = 0; i < 3; ++i)
			if (Writable(candidates[i])) {
				folder = candidates[i];
				break;
			}
	}
	return folder + name;
}

void LogOpen()
{
	g_file = CreateFileA(DataPath("PlexBOX.log").c_str(), GENERIC_WRITE, FILE_SHARE_READ, 0, CREATE_ALWAYS,
		FILE_ATTRIBUTE_NORMAL, 0);
	OpenNetwork();
}

void Log(const char *format, ...)
{
	// The line's number first, so the PC can see a lost one.
	char datagram[4 + 512];
	char *line = datagram + 4;
	va_list args;
	va_start(args, format);
	_vsnprintf_s(line, 512, _TRUNCATE, format, args);
	va_end(args);
	size_t length = strlen(line);
	if (length > 510)
		length = 510;
	line[length++] = '\n';

	if (g_socket != INVALID_SOCKET) {
		memcpy(datagram, &g_sequence, 4); // big-endian already
		sendto(g_socket, datagram, static_cast<int>(4 + length), 0, reinterpret_cast<const sockaddr *>(&g_pc),
			sizeof g_pc);
	}
	++g_sequence;
	if (g_file != INVALID_HANDLE_VALUE) {
		DWORD written = 0;
		WriteFile(g_file, line, static_cast<DWORD>(length), &written, 0);
	}
}

void LogClose()
{
	if (g_file != INVALID_HANDLE_VALUE)
		CloseHandle(g_file);
	g_file = INVALID_HANDLE_VALUE;
	if (g_socket != INVALID_SOCKET)
		closesocket(g_socket);
	g_socket = INVALID_SOCKET;
}
