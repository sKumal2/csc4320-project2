// queue_main.cpp - producer/consumer roles, lifecycle, and output
// (spec Sections 2, 4 "Shutdown in both modes", and 5).
//
// Usage:  ./bin/queue --mode cv|sem  [--config <file>]  [--out <folder>]
//   --config  defaults to config/public.txt
//   --out     defaults to the current folder; created if it does not exist.
//             events.csv and summary.txt are written there.

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <ostream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "bounded_queue.hpp"
#include "config.hpp"
#include "workload.hpp"

// ---------------------------------------------------------------------------
// Thread roles
// ---------------------------------------------------------------------------
// TODO: put each of this producer's job IDs (Section 2 ownership rule).
void producer([[maybe_unused]] BoundedQueue& queue, [[maybe_unused]] const Config& cfg,
              [[maybe_unused]] int p) {
}

// TODO: loop: get a record; on STOP, exit; otherwise process the job outside
//       the queue protection, then record DONE.
void consumer(BoundedQueue& queue, [[maybe_unused]] const Config& cfg, int c) {
	const std::string actor = "C" + std::to_string(c);
	[[maybe_unused]] Record rec = queue.get(actor);
}

// ---------------------------------------------------------------------------
// Output
// ---------------------------------------------------------------------------
// Writes the header and every event in the order they were logged.
// The log is already in seq order (each event got its seq while the queue
// mutex was held), so it is written as-is and NEVER sorted.
// Called only after every thread has joined, so no lock is needed here.
void write_events_csv(const std::string& path, const std::vector<Event>& events) {
	std::ofstream out(path);
	if (!out) throw std::runtime_error("cannot create " + path);

	out << "seq,actor,event,job_id,occupancy,result\n";
	for (const Event& e : events)
		out << e.seq << ',' << e.actor << ',' << e.event << ','
		    << e.job_id << ',' << e.occupancy << ',' << e.result << '\n';

	out.flush();
	if (!out) throw std::runtime_error("error while writing " + path);
}

// Same key=value lines go to the terminal and to summary.txt.
void print_summary(std::ostream& os, const Summary& s) {
	os << "jobs="          << s.jobs          << "\n"
	   << "produced="      << s.produced      << "\n"
	   << "dequeued="      << s.dequeued      << "\n"
	   << "completed="     << s.completed     << "\n"
	   << "result_sum="    << s.result_sum    << "\n"
	   << "max_occupancy=" << s.max_occupancy << "\n"
	   << "elapsed_ms="    << s.elapsed_ms    << "\n";
}

void write_summary(const std::string& path, const Summary& s) {
	std::ofstream out(path);
	if (!out) throw std::runtime_error("cannot create " + path);
	print_summary(out, s);
	out.flush();
	if (!out) throw std::runtime_error("error while writing " + path);
}

// ---------------------------------------------------------------------------
// Command line
// ---------------------------------------------------------------------------
struct Options {
	std::string config_path = "config/public.txt";
	std::string out_dir     = ".";
};

// Reads --config and --out. --mode is read by parse_mode() (config.cpp);
// here it is only skipped. Any other argument is an error, so a typo such
// as "--confg" fails loudly instead of silently using the default.
Options parse_options(int argc, char* argv[]) {
	Options opt;
	for (int i = 1; i < argc; i += 2) {
		std::string flag = argv[i];
		if (i + 1 >= argc) throw std::invalid_argument(flag + " needs a value");
		std::string value = argv[i + 1];
		if      (flag == "--mode")   { /* handled by parse_mode() */ }
		else if (flag == "--config") opt.config_path = value;
		else if (flag == "--out")    opt.out_dir = value;
		else throw std::invalid_argument("unknown option " + flag);
	}
	return opt;
}

// ---------------------------------------------------------------------------
// main: lifecycle
// ---------------------------------------------------------------------------
int main(int argc, char* argv[]) {
	// Everything that can reject the input happens here, BEFORE any thread
	// exists (spec Section 1): a bad option or config file exits nonzero
	// without starting work.
	Mode    mode;
	Config  cfg;
	Options opt;
	try {
		mode = parse_mode(argc, argv);
		opt  = parse_options(argc, argv);
		cfg  = load_config(opt.config_path);
		std::filesystem::create_directories(opt.out_dir);
	} catch (const std::exception& e) {
		std::cerr << "error: " << e.what() << "\n";
		std::cerr << "usage: " << argv[0]
		          << " --mode cv|sem [--config <file>] [--out <folder>]\n";
		return 1;
	}

	BoundedQueue queue(mode, cfg.capacity, cfg.jobs);

	// steady_clock, not system_clock: it never jumps if the wall-clock time
	// is changed, so it is the right clock for measuring a duration.
	// Started before the first thread is created.
	const auto start = std::chrono::steady_clock::now();

	std::vector<std::thread> consumers;
	std::vector<std::thread> producers;
	try {
		for (int c = 0; c < cfg.consumers; ++c)
			consumers.emplace_back(consumer, std::ref(queue), std::cref(cfg), c);
		for (int p = 0; p < cfg.producers; ++p)
			producers.emplace_back(producer, std::ref(queue), std::cref(cfg), p);
	} catch (const std::system_error& e) {
		std::cerr << "thread creation failed: " << e.what() << "\n";
		// TODO: decide how to shut down threads that did start.
		for (auto& t : producers) t.join();
		for (auto& t : consumers) t.join();
		return 1;
	}

	for (auto& t : producers) t.join();

	// TODO: MAIN inserts STOP1..STOPC here.

	for (auto& t : consumers) t.join();

	// Stopped after the LAST join, so elapsed_ms covers the whole run.
	const auto end = std::chrono::steady_clock::now();
	queue.summary().elapsed_ms =
		std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();

	const std::filesystem::path out_dir = opt.out_dir;
	try {
		write_events_csv((out_dir / "events.csv").string(), queue.events());
		write_summary((out_dir / "summary.txt").string(), queue.summary());
	} catch (const std::exception& e) {
		std::cerr << "error: " << e.what() << "\n";
		return 1;
	}
	print_summary(std::cout, queue.summary());
	return 0;
}
