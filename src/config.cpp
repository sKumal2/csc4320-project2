// config.cpp - configuration loading and mode selection.
#include "config.hpp"

#include <fstream>
#include <stdexcept>

namespace {

// One allowed key: its name, its legal range, and where to store it.
// Keeping all six in one table means "unknown key", "duplicate key", and
// "missing key" are each checked in exactly one place.
struct KeySpec {
	const char* name;
	int         min;
	int         max;
	int Config::* field;  // pointer-to-member: which Config field to fill
};

constexpr KeySpec kKeys[] = {
	{"seed",      0, 9999,  &Config::seed},
	{"jobs",      0, 10000, &Config::jobs},
	{"producers", 1, 8,     &Config::producers},
	{"consumers", 1, 8,     &Config::consumers},
	{"capacity",  1, 64,    &Config::capacity},
	{"delay_ms",  0, 10,    &Config::delay_ms},
};
constexpr int kNumKeys = sizeof(kKeys) / sizeof(kKeys[0]);

// Builds "path:line: message" so every error says where the problem is.
std::runtime_error config_error(const std::string& path, int line,
                                const std::string& msg) {
	std::string where = path;
	if (line > 0) where += ":" + std::to_string(line);
	return std::runtime_error(where + ": " + msg);
}

// Parses a non-negative decimal integer, strictly.
// Accepts only the digits 0-9: no sign, no spaces, no trailing junk.
// So "12abc", "", " 5", "+3", "-0" and "3.0" are all rejected.
// (std::stoi would accept " 5", "+3" and the "12" in "12abc", which is
// why it is not used here.)
// Overflow: every legal value is <= 10000, so the loop stops as soon as the
// number passes `max`; it can never grow large enough to overflow an int.
// Returns false if the text is not a number; sets out_of_range if it is a
// number but greater than max.
bool parse_uint(const std::string& text, int max, int& value, bool& out_of_range) {
	out_of_range = false;
	if (text.empty()) return false;
	long long v = 0;
	for (char ch : text) {
		if (ch < '0' || ch > '9') return false;
		if (!out_of_range) {
			v = v * 10 + (ch - '0');
			if (v > max) out_of_range = true;  // keep scanning: "99999x" is still "not a number"
		}
	}
	value = static_cast<int>(out_of_range ? max : v);
	return true;
}

}  // namespace

// Reads the six key=value lines from `path` (spec Section 1).
// Called from main() before any thread starts, so a bad file never starts work.
Config load_config(const std::string& path) {
	std::ifstream in(path);
	if (!in) throw config_error(path, 0, "cannot open config file");

	Config cfg;
	bool   seen[kNumKeys] = {};  // which keys have appeared so far
	std::string line;
	int line_no = 0;

	while (std::getline(in, line)) {
		++line_no;

		// Files saved on Windows end lines with "\r\n"; getline leaves the '\r'.
		if (!line.empty() && line.back() == '\r') line.pop_back();

		// Skip blank lines and comment lines.
		if (line.empty() || line[0] == '#') continue;

		// Split at the FIRST '='. "seed" (no '=') is an error.
		std::size_t eq = line.find('=');
		if (eq == std::string::npos)
			throw config_error(path, line_no, "expected key=value, got \"" + line + "\"");
		std::string key   = line.substr(0, eq);
		std::string value = line.substr(eq + 1);

		// Find the key in the table.
		int k = 0;
		while (k < kNumKeys && key != kKeys[k].name) ++k;
		if (k == kNumKeys)
			throw config_error(path, line_no, "unknown key \"" + key + "\"");
		if (seen[k])
			throw config_error(path, line_no, "duplicate key \"" + key + "\"");
		seen[k] = true;

		// Parse and range-check the value.
		const KeySpec& spec = kKeys[k];
		int  n = 0;
		bool too_big = false;
		if (!parse_uint(value, spec.max, n, too_big))
			throw config_error(path, line_no, key + ": \"" + value + "\" is not a non-negative integer");
		if (too_big || n < spec.min)
			throw config_error(path, line_no, key + "=" + value + " is out of range ["
			                   + std::to_string(spec.min) + ", " + std::to_string(spec.max) + "]");

		cfg.*spec.field = n;  // store into the matching Config field
	}

	// Every key must have appeared exactly once.
	for (int k = 0; k < kNumKeys; ++k)
		if (!seen[k])
			throw config_error(path, 0, std::string("missing key \"") + kKeys[k].name + "\"");

	return cfg;
}

Mode parse_mode(int argc, char* argv[]) {
	for (int i = 1; i + 1 < argc; ++i) {
		std::string arg = argv[i];
		if (arg == "--mode") {
			std::string value = argv[i + 1];
			if (value == "cv") return Mode::CV;
			if (value == "sem") return Mode::SEM;
			throw std::invalid_argument("mode must be cv or sem");
		}
	}
	throw std::invalid_argument("missing --mode cv|sem");
}
