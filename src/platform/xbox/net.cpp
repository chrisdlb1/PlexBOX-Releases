#include <xtl.h>
#include <winsockx.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <memory>

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>

#include "log.h"
#include "net.h"

extern "C" int mbedtls_hardware_poll(void *, unsigned char *output, size_t length, size_t *written)
{
	XNetRandom(output, static_cast<UINT>(length));
	*written = length;
	return 0;
}

namespace {

const size_t kMaxBody = 16 * 1024 * 1024;
const DWORD kTimeoutMs = 15000;

// The root certificates, read once and then only looked at.
mbedtls_x509_crt g_roots;
volatile LONG g_roots_state; // 0 not yet, 1 being read, 2 read, 3 failed

bool LoadRoots()
{
	FILE *file = 0;
	if (fopen_s(&file, "game:\\cacert.pem", "rb") != 0 || !file)
		return false;
	fseek(file, 0, SEEK_END);
	const long size = ftell(file);
	fseek(file, 0, SEEK_SET);
	std::vector<unsigned char> pem(static_cast<size_t>(size) + 1, 0); // the parser wants the closing zero counted
	const bool read = fread(&pem[0], 1, size, file) == static_cast<size_t>(size);
	fclose(file);
	// A positive result counts certificates it could not use; the others are loaded.
	return read && mbedtls_x509_crt_parse(&g_roots, &pem[0], pem.size()) >= 0;
}

bool Roots()
{
	if (InterlockedCompareExchange(&g_roots_state, 1, 0) == 0) {
		mbedtls_x509_crt_init(&g_roots);
		InterlockedExchange(&g_roots_state, LoadRoots() ? 2 : 3);
	}
	while (g_roots_state == 1)
		Sleep(10);
	return g_roots_state == 2;
}

// What one Client needs for TLS; none of it is shared between threads.
struct Tls {
	mbedtls_entropy_context entropy;
	mbedtls_ctr_drbg_context random;
	mbedtls_ssl_config config;
	bool ready;

	Tls() : ready(false)
	{
		mbedtls_entropy_init(&entropy);
		mbedtls_ctr_drbg_init(&random);
		mbedtls_ssl_config_init(&config);
	}
	~Tls()
	{
		mbedtls_ssl_config_free(&config);
		mbedtls_ctr_drbg_free(&random);
		mbedtls_entropy_free(&entropy);
	}
	bool Setup()
	{
		if (ready)
			return true;
		if (!Roots() || mbedtls_ctr_drbg_seed(&random, mbedtls_entropy_func, &entropy, 0, 0) != 0 ||
			mbedtls_ssl_config_defaults(&config, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
				MBEDTLS_SSL_PRESET_DEFAULT) != 0)
			return false;
		mbedtls_ssl_conf_authmode(&config, MBEDTLS_SSL_VERIFY_REQUIRED);
		// ChaCha20 first: without AES hardware it decrypts several times faster, which video needs.
		static const int suites[] = { MBEDTLS_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
			MBEDTLS_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256, MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
			MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256, MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
			MBEDTLS_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384, MBEDTLS_TLS_RSA_WITH_AES_128_GCM_SHA256, 0 };
		mbedtls_ssl_conf_ciphersuites(&config, suites);
		mbedtls_ssl_conf_ca_chain(&config, &g_roots, 0);
		mbedtls_ssl_conf_rng(&config, mbedtls_ctr_drbg_random, &random);
		ready = true;
		return true;
	}
};

bool Resolve(const std::string &host, in_addr &address)
{
	address.s_addr = inet_addr(host.c_str());
	if (address.s_addr != INADDR_NONE)
		return true;
	XNDNS *lookup = 0;
	if (XNetDnsLookup(host.c_str(), 0, &lookup) != 0 || !lookup)
		return false;
	const DWORD start = GetTickCount();
	while (lookup->iStatus == WSAEINPROGRESS && GetTickCount() - start < kTimeoutMs)
		Sleep(5);
	const bool found = lookup->iStatus == 0 && lookup->cina > 0;
	if (found)
		address = lookup->aina[0];
	XNetDnsRelease(lookup);
	return found;
}

SOCKET Connect(const in_addr &address, int port)
{
	SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (s == INVALID_SOCKET)
		return s;
	BOOL insecure = TRUE; // an ordinary internet socket, not the console's encrypted kind
	setsockopt(s, SOL_SOCKET, 0x5801, reinterpret_cast<const char *>(&insecure), sizeof insecure);
	DWORD timeout = kTimeoutMs;
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&timeout), sizeof timeout);
	setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char *>(&timeout), sizeof timeout);
	const int room = 255 * 1024;
	setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char *>(&room), sizeof room);

	// Connect without blocking so a dead address gives up after a few seconds.
	u_long nonblocking = 1;
	ioctlsocket(s, FIONBIO, &nonblocking);
	sockaddr_in to = {};
	to.sin_family = AF_INET;
	to.sin_port = htons(static_cast<u_short>(port));
	to.sin_addr = address;
	connect(s, reinterpret_cast<const sockaddr *>(&to), sizeof to);
	fd_set writable;
	FD_ZERO(&writable);
	FD_SET(s, &writable);
	timeval wait = { 5, 0 };
	if (select(0, 0, &writable, 0, &wait) != 1) {
		closesocket(s);
		return INVALID_SOCKET;
	}
	nonblocking = 0;
	ioctlsocket(s, FIONBIO, &nonblocking);
	return s;
}

int SendRaw(void *context, const unsigned char *data, size_t length)
{
	const int sent = send(*static_cast<SOCKET *>(context), reinterpret_cast<const char *>(data),
		static_cast<int>(length), 0);
	return sent < 0 ? -1 : sent;
}

int ReceiveRaw(void *context, unsigned char *data, size_t length)
{
	const int got = recv(*static_cast<SOCKET *>(context), reinterpret_cast<char *>(data), static_cast<int>(length), 0);
	return got < 0 ? -1 : got;
}

std::string TlsError(int code)
{
	char text[128] = {};
	mbedtls_strerror(code, text, sizeof text);
	return text;
}

// The connection, with or without TLS.
struct Stream {
	SOCKET socket;
	mbedtls_ssl_context ssl;
	bool secure;

	Stream() : socket(INVALID_SOCKET), secure(false) { mbedtls_ssl_init(&ssl); }
	~Stream()
	{
		if (secure)
			mbedtls_ssl_close_notify(&ssl);
		mbedtls_ssl_free(&ssl);
		if (socket != INVALID_SOCKET)
			closesocket(socket);
	}

	bool Secure(const mbedtls_ssl_config &config, const std::string &host, std::string &error)
	{
		int result = mbedtls_ssl_setup(&ssl, &config);
		if (result == 0)
			result = mbedtls_ssl_set_hostname(&ssl, host.c_str());
		if (result == 0) {
			mbedtls_ssl_set_bio(&ssl, &socket, SendRaw, ReceiveRaw, 0);
			while ((result = mbedtls_ssl_handshake(&ssl)) == MBEDTLS_ERR_SSL_WANT_READ ||
				result == MBEDTLS_ERR_SSL_WANT_WRITE) {
			}
		}
		if (result != 0) {
			char why[256] = {};
			const uint32_t flags = mbedtls_ssl_get_verify_result(&ssl);
			if (flags != 0 && flags != 0xFFFFFFFF)
				mbedtls_x509_crt_verify_info(why, sizeof why, " ", flags);
			error = "TLS: " + TlsError(result) + why;
			return false;
		}
		secure = true;
		return true;
	}

	bool Write(const std::string &data)
	{
		size_t done = 0;
		while (done < data.size()) {
			const unsigned char *from = reinterpret_cast<const unsigned char *>(data.data()) + done;
			const int sent = secure ? mbedtls_ssl_write(&ssl, from, data.size() - done)
				: SendRaw(&socket, from, data.size() - done);
			if (sent == MBEDTLS_ERR_SSL_WANT_READ || sent == MBEDTLS_ERR_SSL_WANT_WRITE)
				continue;
			if (sent <= 0)
				return false;
			done += sent;
		}
		return true;
	}

	int Read(char *data, size_t length) // 0 at the end, negative on failure
	{
		for (;;) {
			const int got = secure ? mbedtls_ssl_read(&ssl, reinterpret_cast<unsigned char *>(data), length)
				: ReceiveRaw(&socket, reinterpret_cast<unsigned char *>(data), length);
			if (got == MBEDTLS_ERR_SSL_WANT_READ || got == MBEDTLS_ERR_SSL_WANT_WRITE)
				continue;
			return got == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY ? 0 : got;
		}
	}
};

std::string Lower(std::string text)
{
	for (size_t i = 0; i < text.size(); ++i)
		if (text[i] >= 'A' && text[i] <= 'Z')
			text[i] = static_cast<char>(text[i] + 32);
	return text;
}

// True once `raw` holds a whole answer; fills in the status and body. `ended` says the server closed the connection.
bool Parse(const std::string &raw, bool ended, net::Response &response, bool &reusable)
{
	const size_t blank = raw.find("\r\n\r\n");
	if (blank == std::string::npos || raw.compare(0, 5, "HTTP/") != 0)
		return false;
	const std::string head = Lower(raw.substr(0, blank + 2));
	const int status = atoi(head.c_str() + head.find(' ') + 1);
	const size_t start = blank + 4;
	const size_t length = head.find("\r\ncontent-length:");
	reusable = head.find("\r\nconnection: close") == std::string::npos;
	if (head.find("\r\ntransfer-encoding: chunked") != std::string::npos) {
		// only once the closing empty chunk is in, so a long answer is not put together over and over
		if (raw.size() < 5 || raw.compare(raw.size() - 5, 5, "0\r\n\r\n") != 0)
			return false;
		std::string body;
		size_t at = start;
		for (;;) {
			const size_t line = raw.find("\r\n", at);
			if (line == std::string::npos)
				return false;
			const unsigned long size = strtoul(raw.c_str() + at, 0, 16);
			if (size == 0)
				break;
			if (line + 2 + size + 2 > raw.size())
				return false;
			body.append(raw, line + 2, size);
			at = line + 2 + size + 2;
		}
		if (raw.size() < 5 || raw.compare(raw.size() - 4, 4, "\r\n\r\n") != 0)
			return false;
		response.body.swap(body);
	} else if (length != std::string::npos) {
		const size_t size = strtoul(head.c_str() + length + 17, 0, 10);
		if (raw.size() < start + size)
			return false;
		response.body = raw.substr(start, size);
	} else if (status == 204 || status == 304) {
		response.body.clear();
	} else {
		if (!ended)
			return false;
		response.body = raw.substr(start);
		reusable = false;
	}
	response.status = status;
	return true;
}

} // namespace

namespace net {

struct Client::State {
	Tls tls;
	Stream *stream;
	std::string server; // "https://host:port" the stream is connected to

	State() : stream(0) {}
	~State() { delete stream; }
};

Client::Client() : state_(new State) {}
Client::~Client() { delete state_; }

bool Init()
{
	XNetStartupParams params = {};
	params.cfgSizeOfStruct = sizeof params;
	params.cfgFlags = XNET_STARTUP_BYPASS_SECURITY;
	// The default receive buffer (16 KB) holds video back.
	params.cfgSockDefaultRecvBufsizeInK = 128;
	WSADATA data;
	if (XNetStartup(&params) != 0 || WSAStartup(MAKEWORD(2, 2), &data) != 0)
		return false;
	return true;
}

std::string UrlEncode(const std::string &text)
{
	static const char hex[] = "0123456789ABCDEF";
	std::string out;
	for (size_t i = 0; i < text.size(); ++i) {
		const unsigned char c = static_cast<unsigned char>(text[i]);
		if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
			c == '.' || c == '~') {
			out += static_cast<char>(c);
		} else {
			out += '%';
			out += hex[c >> 4];
			out += hex[c & 15];
		}
	}
	return out;
}

Response Client::Request(const char *method, const std::string &url, const std::vector<std::string> &headers,
	const std::string &body)
{
	Response response;
	response.status = 0;
	response.first_ms = 0;
	response.cipher = "";
	const DWORD begun = GetTickCount();

	const bool secure = url.compare(0, 8, "https://") == 0;
	if (!secure && url.compare(0, 7, "http://") != 0) {
		response.error = "not an http address";
		return response;
	}
	const size_t start = secure ? 8 : 7;
	const size_t slash = url.find('/', start);
	std::string host = url.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
	const std::string server = url.substr(0, start) + host;
	const std::string path = slash == std::string::npos ? "/" : url.substr(slash);
	int port = secure ? 443 : 80;
	const size_t colon = host.find(':');
	const std::string host_header = host;
	if (colon != std::string::npos) {
		port = atoi(host.c_str() + colon + 1);
		host.erase(colon);
	}

	std::string request = std::string(method) + " " + path + " HTTP/1.1\r\nHost: " + host_header + "\r\n";
	for (size_t i = 0; i < headers.size(); ++i)
		request += headers[i] + "\r\n";
	if (!body.empty() || strcmp(method, "POST") == 0) {
		char length[48];
		sprintf_s(length, "Content-Length: %u\r\n", static_cast<unsigned>(body.size()));
		request += length;
	}
	request += "\r\n" + body;

	// A kept connection may have been closed by the server since: then try once more with a new one.
	for (int attempt = 0; attempt < 2; ++attempt) {
		const bool reused = state_->stream && state_->server == server;
		if (!reused) {
			delete state_->stream;
			state_->stream = 0;
			if (secure && !state_->tls.Setup()) {
				response.error = "cacert.pem is missing or unreadable";
				return response;
			}
			in_addr address;
			if (!Resolve(host, address)) {
				response.error = "cannot find " + host;
				return response;
			}
			std::unique_ptr<Stream> stream(new Stream);
			stream->socket = Connect(address, port);
			if (stream->socket == INVALID_SOCKET) {
				response.error = "cannot connect to " + host;
				return response;
			}
			if (secure && !stream->Secure(state_->tls.config, host, response.error))
				return response;
			state_->stream = stream.release();
			state_->server = server;
		}

		std::string raw;
		bool reusable = false, done = false;
		if (state_->stream->Write(request)) {
			std::vector<char> buffer(16384);
			while (!done && raw.size() <= kMaxBody) {
				const int got = state_->stream->Read(&buffer[0], buffer.size());
				if (got > 0) {
					if (raw.empty()) {
						response.first_ms = GetTickCount() - begun;
						if (state_->stream->secure)
							response.cipher = mbedtls_ssl_get_ciphersuite(&state_->stream->ssl);
					}
					raw.append(&buffer[0], got);
				}
				done = Parse(raw, got <= 0, response, reusable);
				if (got <= 0)
					break;
			}
		}
		if (!done || !reusable) {
			delete state_->stream;
			state_->stream = 0;
		}
		if (done)
			return response;
		if (!reused || !raw.empty())
			break;
	}
	response.error = "no answer from " + host;
	return response;
}

bool Client::Download(const std::string &url, const std::vector<std::string> &headers, const Sink &sink, int &status,
	std::string &error)
{
	status = 0;
	const bool secure = url.compare(0, 8, "https://") == 0;
	if (!secure && url.compare(0, 7, "http://") != 0) {
		error = "not an http address";
		return false;
	}
	const size_t start = secure ? 8 : 7;
	const size_t slash = url.find('/', start);
	std::string host = url.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
	const std::string host_header = host;
	const std::string path = slash == std::string::npos ? "/" : url.substr(slash);
	int port = secure ? 443 : 80;
	const size_t colon = host.find(':');
	if (colon != std::string::npos) {
		port = atoi(host.c_str() + colon + 1);
		host.erase(colon);
	}
	std::string request = "GET " + path + " HTTP/1.1\r\nHost: " + host_header + "\r\nConnection: close\r\n";
	for (size_t i = 0; i < headers.size(); ++i)
		request += headers[i] + "\r\n";
	request += "\r\n";

	if (secure && !state_->tls.Setup()) {
		error = "cacert.pem is missing or unreadable";
		return false;
	}
	in_addr address;
	if (!Resolve(host, address)) {
		error = "cannot find " + host;
		return false;
	}
	std::unique_ptr<Stream> stream(new Stream);
	stream->socket = Connect(address, port);
	if (stream->socket == INVALID_SOCKET) {
		error = "cannot connect to " + host;
		return false;
	}
	if (secure && !stream->Secure(state_->tls.config, host, error))
		return false;
	if (!stream->Write(request)) {
		error = "no answer from " + host;
		return false;
	}

	std::vector<char> buffer(16384);
	std::string pending; // the headers, then in a chunked answer whatever is not yet a whole chunk
	bool in_body = false, chunked = false, sized = false;
	unsigned long long left = 0; // of the body (sized) or of the current chunk (chunked)
	for (;;) {
		const int got = stream->Read(&buffer[0], buffer.size());
		if (got <= 0) {
			if (in_body && !chunked && !sized && got == 0)
				return true; // the close is the end
			error = "the connection was lost";
			return false;
		}
		pending.append(&buffer[0], got);
		if (!in_body) {
			const size_t blank = pending.find("\r\n\r\n");
			if (blank == std::string::npos) {
				if (pending.size() > 65536) {
					error = "not an answer";
					return false;
				}
				continue;
			}
			const std::string head = Lower(pending.substr(0, blank + 2));
			status = atoi(head.c_str() + head.find(' ') + 1);
			if (status < 200 || status >= 300) {
				char text[32];
				sprintf_s(text, "error %d", status);
				error = text;
				return false;
			}
			chunked = head.find("\r\ntransfer-encoding: chunked") != std::string::npos;
			const size_t length = head.find("\r\ncontent-length:");
			if (!chunked && length != std::string::npos) {
				sized = true;
				left = _strtoui64(head.c_str() + length + 17, 0, 10);
			}
			pending.erase(0, blank + 4);
			in_body = true;
		}
		if (!chunked) {
			size_t take = pending.size();
			if (sized && take > left)
				take = static_cast<size_t>(left);
			if (take && !sink(pending.data(), take))
				return false;
			pending.clear();
			if (sized && (left -= take) == 0)
				return true;
			continue;
		}
		for (;;) { // as much of the chunks as is here
			if (left) {
				const size_t take = pending.size() < left ? pending.size() : static_cast<size_t>(left);
				if (!take)
					break;
				if (!sink(pending.data(), take))
					return false;
				pending.erase(0, take);
				left -= take;
				continue;
			}
			while (pending.compare(0, 2, "\r\n") == 0) // the end of the chunk before
				pending.erase(0, 2);
			const size_t line = pending.find("\r\n");
			if (line == std::string::npos)
				break;
			left = strtoul(pending.c_str(), 0, 16);
			if (!left)
				return true;
			pending.erase(0, line + 2);
		}
	}
}

} // namespace net
