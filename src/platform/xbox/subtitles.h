// Text subtitles (SRT, WebVTT, ASS / SSA) as timed pieces of plain UTF-8 text.
#pragma once
#include <string>
#include <vector>

namespace subtitles {

struct Cue {
	int start_ms, end_ms;
	std::string text; // lines separated by \n
};

// The file's bytes: UTF-8, UTF-16 with a mark, or else read as Windows Latin. Cues come out in starting order.
std::vector<Cue> Parse(const std::string &file);
// What should be on screen at ms; empty if nothing.
std::string At(const std::vector<Cue> &cues, int ms);

} // namespace subtitles
