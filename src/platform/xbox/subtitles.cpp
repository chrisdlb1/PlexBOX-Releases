#include <algorithm>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>

#include "subtitles.h"

namespace subtitles {
namespace {

void Append(std::string &out, unsigned code)
{
	if (code < 0x80) {
		out += static_cast<char>(code);
	} else if (code < 0x800) {
		out += static_cast<char>(0xC0 | code >> 6);
		out += static_cast<char>(0x80 | (code & 63));
	} else {
		out += static_cast<char>(0xE0 | code >> 12);
		out += static_cast<char>(0x80 | (code >> 6 & 63));
		out += static_cast<char>(0x80 | (code & 63));
	}
}

bool IsUtf8(const std::string &s)
{
	for (size_t i = 0; i < s.size();) {
		const unsigned char c = s[i++];
		int more = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
		if (more < 0)
			return false;
		while (more--)
			if (i >= s.size() || (static_cast<unsigned char>(s[i++]) & 0xC0) != 0x80)
				return false;
	}
	return true;
}

std::string Utf8(const std::string &file)
{
	const unsigned char *b = reinterpret_cast<const unsigned char *>(file.data());
	const size_t n = file.size();
	std::string out;
	if (n >= 2 && ((b[0] == 0xFF && b[1] == 0xFE) || (b[0] == 0xFE && b[1] == 0xFF))) {
		const int low = b[0] == 0xFF ? 0 : 1;
		for (size_t i = 2; i + 1 < n; i += 2)
			Append(out, b[i + low] | b[i + 1 - low] << 8);
		return out;
	}
	if (n >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF)
		return file.substr(3);
	if (IsUtf8(file))
		return file;
	static const unsigned short high[32] = { 0x20AC, '?', 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030,
		0x160, 0x2039, 0x152, '?', 0x17D, '?', '?', 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x2DC,
		0x2122, 0x161, 0x203A, 0x153, '?', 0x17E, 0x178 };
	for (size_t i = 0; i < n; ++i)
		Append(out, b[i] >= 0x80 && b[i] < 0xA0 ? high[b[i] - 0x80] : b[i]);
	return out;
}

// "1:02:03,456", "02:03.456" or ASS's "0:02:03.45"; -1 if it is none of these.
int Time(const std::string &s)
{
	int parts[3] = { 0, 0, 0 }, count = 0;
	const char *at = s.c_str();
	for (;;) {
		char *end;
		const long v = strtol(at, &end, 10);
		if (end == at || count == 3)
			return -1;
		parts[count++] = static_cast<int>(v);
		at = end;
		if (*at != ':')
			break;
		++at;
	}
	if (count < 2)
		return -1;
	int ms = 0;
	if (*at == ',' || *at == '.') {
		int scale = 100;
		for (++at; *at >= '0' && *at <= '9'; ++at, scale /= 10)
			ms += (*at - '0') * scale;
	}
	const int seconds = count == 3 ? parts[0] * 3600 + parts[1] * 60 + parts[2] : parts[0] * 60 + parts[1];
	return seconds * 1000 + ms;
}

// Drops <tags> and {overrides}, turns ASS's \N and \h into what they stand for, trims each line.
std::string Plain(const std::string &s)
{
	std::string out, line;
	bool drawing = false; // ASS vector shapes, between {\p1} and {\p0}
	for (size_t i = 0; i <= s.size(); ++i) {
		char c = i < s.size() ? s[i] : '\n';
		if (c == '{' || (c == '<' && i + 1 < s.size() && (s[i + 1] == '/' || isalpha(static_cast<unsigned char>(s[i + 1]))))) {
			const size_t end = s.find(c == '{' ? '}' : '>', i);
			if (end != std::string::npos) {
				const size_t p = s.find("\\p", i);
				if (c == '{' && p < end && p + 2 < end && isdigit(static_cast<unsigned char>(s[p + 2])))
					drawing = s[p + 2] != '0';
				i = end;
				continue;
			}
		}
		if (c == '\\' && i + 1 < s.size() && (s[i + 1] == 'N' || s[i + 1] == 'n' || s[i + 1] == 'h')) {
			c = s[++i] == 'h' ? ' ' : '\n';
		}
		if (c == '\n') {
			while (!line.empty() && line[line.size() - 1] == ' ')
				line.erase(line.size() - 1);
			if (!line.empty())
				out += (out.empty() ? "" : "\n") + line;
			line.clear();
		} else if (c != '\r' && !drawing && !(c == ' ' && line.empty())) {
			line += c == '\t' ? ' ' : c;
		}
	}
	return out;
}

bool Earlier(const Cue &a, const Cue &b) { return a.start_ms < b.start_ms; }

} // namespace

std::vector<Cue> Parse(const std::string &file)
{
	const std::string text = Utf8(file);
	std::vector<std::string> lines;
	for (size_t at = 0; at < text.size();) {
		size_t end = text.find('\n', at);
		if (end == std::string::npos)
			end = text.size();
		std::string line = text.substr(at, end - at);
		if (!line.empty() && line[line.size() - 1] == '\r')
			line.erase(line.size() - 1);
		lines.push_back(line);
		at = end + 1;
	}
	std::vector<Cue> cues;
	int text_field = 9; // commas before an ASS line's text
	bool events = false;
	for (size_t i = 0; i < lines.size(); ++i) {
		const std::string &line = lines[i];
		if (!line.empty() && line[0] == '[')
			events = line.compare(0, 8, "[Events]") == 0;
		if (events && line.compare(0, 7, "Format:") == 0) {
			text_field = static_cast<int>(std::count(line.begin(), line.end(), ','));
		} else if (line.compare(0, 9, "Dialogue:") == 0) {
			std::vector<size_t> commas;
			for (size_t c = line.find(','); c != std::string::npos && static_cast<int>(commas.size()) < text_field;
					c = line.find(',', c + 1))
				commas.push_back(c);
			if (text_field < 3 || static_cast<int>(commas.size()) < text_field)
				continue;
			Cue cue;
			cue.start_ms = Time(line.substr(commas[0] + 1));
			cue.end_ms = Time(line.substr(commas[1] + 1));
			cue.text = Plain(line.substr(commas[text_field - 1] + 1));
			if (cue.start_ms >= 0 && cue.end_ms > cue.start_ms && !cue.text.empty())
				cues.push_back(cue);
		} else {
			const size_t arrow = line.find("-->");
			if (arrow == std::string::npos)
				continue;
			size_t after = arrow + 3;
			while (after < line.size() && line[after] == ' ')
				++after;
			Cue cue;
			cue.start_ms = Time(line);
			cue.end_ms = Time(line.substr(after));
			std::string body;
			while (i + 1 < lines.size() && !lines[i + 1].empty() && lines[i + 1].find("-->") == std::string::npos)
				body += lines[++i] + "\n";
			cue.text = Plain(body);
			if (cue.start_ms >= 0 && cue.end_ms > cue.start_ms && !cue.text.empty())
				cues.push_back(cue);
		}
	}
	std::stable_sort(cues.begin(), cues.end(), Earlier);
	return cues;
}

std::string At(const std::vector<Cue> &cues, int ms)
{
	std::string out;
	for (size_t i = 0; i < cues.size() && cues[i].start_ms <= ms; ++i)
		if (ms < cues[i].end_ms && out.find(cues[i].text) == std::string::npos)
			out += (out.empty() ? "" : "\n") + cues[i].text;
	return out;
}

} // namespace subtitles
