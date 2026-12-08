// checker.cpp - independent trace checker (spec Section 6).
//
// Usage:  ./bin/checker <config file> <events.csv>
//
// Reads ONLY the saved config and events.csv; uses no code from src/.
// It replays the queue from the CSV and checks every rule.
//   valid   -> "PASS ..." with totals, exit 0
//   invalid -> "FAIL at <seq|EOF|config|header>: <reason>", exit 1

#include <deque>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace std;

struct Fail { string where, reason; };
[[noreturn]] void fail(const string& where, const string& reason) { throw Fail{where, reason}; }

// Digits only (no sign or spaces), at most 9 of them so it cannot overflow.
bool to_num(const string& s, long long& out) {
	if (s.empty() || s.size() > 9) return false;
	for (char c : s) if (c < '0' || c > '9') return false;
	out = stoll(s);
	return true;
}

// Own config parser: exactly the 6 keys, each once, integer, in range.
map<string, long long> load_config(const string& path) {
	const map<string, pair<int, int>> range = {
		{"seed", {0, 9999}}, {"jobs", {0, 10000}}, {"producers", {1, 8}},
		{"consumers", {1, 8}}, {"capacity", {1, 64}}, {"delay_ms", {0, 10}}};
	ifstream in(path);
	if (!in) fail("config", "cannot open " + path);
	map<string, long long> cfg;
	string line;
	while (getline(in, line)) {
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line.empty() || line[0] == '#') continue;
		size_t eq = line.find('=');
		string key = line.substr(0, eq);
		long long v;
		if (eq == string::npos)  fail("config", "line without '=': " + line);
		if (!range.count(key))   fail("config", "unknown key " + key);
		if (cfg.count(key))      fail("config", "duplicate key " + key);
		if (!to_num(line.substr(eq + 1), v) || v < range.at(key).first || v > range.at(key).second)
			fail("config", "bad value for " + key);
		cfg[key] = v;
	}
	for (auto& [key, r] : range)
		if (!cfg.count(key)) fail("config", "missing key " + key);
	return cfg;
}

// Split on commas, keeping empty fields ("a,,b" -> 3 fields).
vector<string> split(const string& line) {
	vector<string> f(1);
	for (char c : line) {
		if (c == ',') f.emplace_back();
		else f.back() += c;
	}
	return f;
}

int main(int argc, char* argv[]) {
	if (argc != 3) {
		cerr << "usage: " << argv[0] << " <config file> <events.csv>\n";
		return 2;
	}
	try {
		auto cfg = load_config(argv[1]);
		const long long J = cfg["jobs"], P = cfg["producers"], C = cfg["consumers"],
		                cap = cfg["capacity"], seed = cfg["seed"];
		auto result_of = [&](long long j) {
			return ((37 * j + 11 * seed) % 1000) * (1 + (j + seed) % 5) + j;
		};

		ifstream in(argv[2]);
		if (!in) fail("header", string("cannot open ") + argv[2]);
		string line;
		getline(in, line);
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line != "seq,actor,event,job_id,occupancy,result")
			fail("header", "header must be seq,actor,event,job_id,occupancy,result");

		deque<string> queue;              // replayed queue of job_id strings
		vector<bool> enqueued(J + 1), completed(J + 1);
		map<string, long long> working;   // consumer -> job it is processing (0 = none)
		set<string> stopped, stops;       // consumers that got STOP; STOP ids enqueued
		long long seq = 0, produced = 0, dequeued = 0, done = 0, sum = 0;

		while (getline(in, line)) {
			if (!line.empty() && line.back() == '\r') line.pop_back();
			string at = to_string(++seq);
			vector<string> f = split(line);
			if (f.size() != 6) fail(at, "row must have 6 fields");
			const string &actor = f[1], &event = f[2], &id = f[3];
			long long n, occ, j = 0, r = 0;

			if (!to_num(f[0], n) || n != seq) fail(at, "seq must be " + at);
			if (!to_num(f[4], occ)) fail(at, "bad occupancy " + f[4]);

			// Actor: MAIN, P0..P(P-1) or C0..C(C-1).
			char kind = actor == "MAIN" ? 'M' : actor.empty() ? '?' : actor[0];
			if (kind != 'M' && !((kind == 'P' || kind == 'C') && to_num(actor.substr(1), n) &&
			                     to_string(n) == actor.substr(1) && n < (kind == 'P' ? P : C)))
				fail(at, "invalid actor " + actor);
			if (stopped.count(actor)) fail(at, actor + " has an event after its STOP_GET");

			// job_id: STOP1..STOPC for STOP events, 1..jobs for the rest.
			bool stop_event = (event == "STOP_ENQ" || event == "STOP_GET");
			if (stop_event) {
				if (id.rfind("STOP", 0) != 0 || !to_num(id.substr(4), n) ||
				    "STOP" + to_string(n) != id || n < 1 || n > C)
					fail(at, "bad STOP id " + id);
			} else if (!to_num(id, j) || j < 1 || j > J) {
				fail(at, "bad job_id " + id);
			}

			// result: a number for DONE, "-" for everything else.
			if (event == "DONE") {
				if (!to_num(f[5], r)) fail(at, "bad result " + f[5]);
				if (r != result_of(j)) fail(at, "wrong result for job " + id + ", expected " + to_string(result_of(j)));
			} else if (f[5] != "-") {
				fail(at, "result must be - for " + event);
			}

			if (event == "ENQ") {
				if (kind != 'P') fail(at, "only producers may ENQ");
				if ((j - 1) % P != stoll(actor.substr(1))) fail(at, "job " + id + " does not belong to " + actor);
				if (!stops.empty()) fail(at, "ENQ after a STOP_ENQ");
				if (enqueued[j]) fail(at, "duplicate ENQ of job " + id);
				enqueued[j] = true;
				++produced;
				queue.push_back(id);
			} else if (event == "STOP_ENQ") {
				if (kind != 'M') fail(at, "only MAIN may STOP_ENQ");
				if (!stops.insert(id).second) fail(at, "duplicate " + id);
				queue.push_back(id);
			} else if (event == "DEQ" || event == "STOP_GET") {
				if (kind != 'C') fail(at, "only consumers may " + event);
				if (working[actor]) fail(at, actor + " took a record before DONE of job " + to_string(working[actor]));
				if (queue.empty() || queue.front() != id)
					fail(at, "removed " + id + " but the head is " + (queue.empty() ? "nothing" : queue.front()));
				queue.pop_front();
				if (event == "DEQ") { working[actor] = j; ++dequeued; }
				else stopped.insert(actor);
			} else if (event == "DONE") {
				if (kind != 'C') fail(at, "only consumers may DONE");
				if (working[actor] != j) fail(at, actor + " is not processing job " + id);
				working[actor] = 0;
				completed[j] = true;
				++done;
				sum += r;
			} else {
				fail(at, "unknown event " + event);
			}

			if ((long long)queue.size() > cap) fail(at, "occupancy above capacity");
			if (occ != (long long)queue.size())
				fail(at, "occupancy " + f[4] + " but the queue holds " + to_string(queue.size()));
		}

		// End of file: everything must be finished.
		if (!queue.empty()) fail("EOF", "queue not empty");
		for (auto& [c, job] : working)
			if (job) fail("EOF", c + " never finished job " + to_string(job));
		for (long long j = 1; j <= J; ++j)
			if (!completed[j]) fail("EOF", "job " + to_string(j) + " never completed");
		if ((long long)stopped.size() != C) fail("EOF", "not every consumer got a STOP");
		long long expected = 0;
		for (long long j = 1; j <= J; ++j) expected += result_of(j);
		if (sum != expected) fail("EOF", "result_sum " + to_string(sum) + ", expected " + to_string(expected));

		cout << "PASS events=" << seq << " jobs=" << J << " produced=" << produced
		     << " dequeued=" << dequeued << " completed=" << done << " result_sum=" << sum << "\n";
		return 0;
	} catch (const Fail& e) {
		cout << "FAIL at " << e.where << ": " << e.reason << "\n";
		return 1;
	}
}
