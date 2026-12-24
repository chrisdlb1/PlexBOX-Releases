// HTTP and HTTPS. Server certificates are always verified, against cacert.pem beside the app.
#pragma once
#include <string>
#include <vector>

namespace net {

struct Response {
	int status;          // 0 if the request never got an answer
	std::string body;
	std::string error;   // why, when status is 0
	unsigned first_ms;   // until the first bytes of the answer, for measuring
	const char *cipher;  // of a secure connection, else ""
};

// Call once, before anything else that uses the network.
bool Init();

// One caller's connection: it stays open between requests to the same server. Use one Client per thread.
class Client {
public:
	Client();
	~Client();
	// method "GET" or "POST"; url http:// or https://; headers are whole "Name: value" lines; body may be empty.
	Response Request(const char *method, const std::string &url, const std::vector<std::string> &headers,
		const std::string &body = std::string());

private:
	struct State;
	State *state_;
	Client(const Client &);
	Client &operator=(const Client &);
};

std::string UrlEncode(const std::string &text);

} // namespace net
