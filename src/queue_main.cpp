// queue_main.cpp - producer/consumer roles, lifecycle, and output
// (spec Sections 2, 4 "Shutdown in both modes", and 5).
//
// Usage:  ./bin/queue --mode cv|sem  [--config <file>]  [--out <folder>]
//   --config  defaults to config/public.txt
//   --out     defaults to the current folder; created if it does not exist.
//             events.csv and summary.txt are written there.

#include <chrono>
#include <cstdlib>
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
// Failure policy for synchronization errors (spec Section 4)
// ---------------------------------------------------------------------------
// mutex::lock, condition_variable::wait and counting_semaphore::acquire report
// failure by throwing std::system_error. The program cannot continue safely
// after one: the thread may have stopped halfway through the protocol, so
// other threads could wait forever for a record or slot that never arrives,
// and the trace would be incomplete. So a failure is never ignored or
// retried. It is reported with the thread's actor name, and the process
// exits immediately with status 2 (status 1 is used for bad input).
// std::_Exit is used because exit() would run destructors while the other
// threads are still using the queue.
// C++ std::thread has no interruption or cancellation, and none is used: every
// thread runs until it finishes its role (producer: all its jobs; consumer:
// its STOP).
[[noreturn]] void fatal_sync_error(const std::string& actor, const std::exception& e) {
	std::cerr << "fatal: " << actor << ": synchronization failure: " << e.what() << "\n";
	std::_Exit(2);
}

// ---------------------------------------------------------------------------
// Thread roles
// ---------------------------------------------------------------------------
// Producer p owns job IDs p+1, p+1+P, p+1+2P, ... up to jobs (Section 2).
// Example with P=2, jobs=6: P0 -> 1,3,5 and P1 -> 2,4,6.
// Every ID from 1 to jobs belongs to exactly one producer.
void producer(BoundedQueue& queue, const Config& cfg, int p) {
	const std::string actor = "P" + std::to_string(p);
	try {
		for (int j = p + 1; j <= cfg.jobs; j += cfg.producers)
			queue.put(Record{false, j}, actor);
	} catch (const std::exception& e) {
		fatal_sync_error(actor, e);
	}
}

// Takes one record at a time until it gets a STOP.
// get() returns with the queue mutex already released, so the delay and the
// result computation run OUTSIDE the lock and consumers work in parallel.
// The only way out of the loop is a STOP: an empty queue just means get()
// waits, because producers may still be about to add jobs.
void consumer(BoundedQueue& queue, const Config& cfg, int c) {
	const std::string actor = "C" + std::to_string(c);
	try {
		while (true) {
			Record rec = queue.get(actor);       // locked inside get(): DEQ / STOP_GET
			if (rec.is_stop) return;

			// --- processing, no lock held ---
			const int delay = job_delay_ms(rec.id, cfg);
			if (delay > 0)
				std::this_thread::sleep_for(std::chrono::milliseconds(delay));
			const long long result = compute_result(rec.id, cfg.seed);

			queue.record_done(actor, rec.id, result);  // locked inside: DONE
		}
	} catch (const std::exception& e) {
		fatal_sync_error(actor, e);
	}
}

// MAIN puts STOP1..STOPn through the normal put(), so STOPs wait for room
// like any other record. Called only after every producer has joined, so
// FIFO order puts every real job ahead of every STOP.
void insert_stops(BoundedQueue& queue, int n) {
	try {
		for (int s = 1; s <= n; ++s)
			queue.put(Record{true, s}, "MAIN");
	} catch (const std::exception& e) {
		fatal_sync_error("MAIN", e);
	}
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
		if (mode == Mode::SEM)  // TODO (Step 3): remove once sem mode exists
			throw std::invalid_argument("sem mode is not implemented yet");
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
		// Shut down only the threads that did start, the normal way.
		// Consumers are created first, so if a producer failed, every
		// consumer is running and keeps draining the queue while the started
		// producers finish. Then one STOP per started consumer lets each of
		// them exit. Nothing is left blocked, so every join returns.
		std::cerr << "thread creation failed: " << e.what() << "\n";
		for (auto& t : producers) t.join();
		insert_stops(queue, static_cast<int>(consumers.size()));
		for (auto& t : consumers) t.join();
		return 1;
	}

	// Lifecycle: all producers finish first, then exactly one STOP per
	// consumer, then all consumers finish.
	for (auto& t : producers) t.join();
	insert_stops(queue, cfg.consumers);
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
