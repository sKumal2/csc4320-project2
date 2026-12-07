// race.cpp - controlled race experiment and its mutex repair (spec Section 3).
//
// Usage:  ./bin/race --mode forced|repaired
//
// Separate from the queue program: it does not use the config file or
// events.csv. Its numbered read/write trace is saved separately
// (evidence/race/).
//
// Both modes: a shared std::atomic<int> counter starts at 0 and two workers
// each try to add 1 with three separate steps:
//     READ  : tmp = counter.load()     (copy into a private variable)
//     ADD   : tmp = tmp + 1            (private, nobody else sees it)
//     WRITE : counter.store(tmp)
// load() and store() are each atomic, but the three steps together are NOT,
// which is why fetch_add() is deliberately not used here.

#include <atomic>
#include <barrier>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>

namespace {

// Numbered trace. Its own mutex keeps lines from interleaving and makes the
// step numbers match the order the lines were printed in. This lock only
// protects the trace output; it is NOT what makes the repaired mode correct.
std::mutex trace_mutex;
int trace_step = 0;

void trace(int worker, const char* action, int value) {
	std::lock_guard<std::mutex> lock(trace_mutex);
	++trace_step;
	std::cout << "step " << trace_step << ": worker " << worker << " "
	          << action << " value=" << value << "\n";
}

}  // namespace

// Forced lost update. The barrier sits AFTER the read and BEFORE the write.
// Neither worker can pass it until both have arrived, so both reads happen
// before either write. Both read 0, both write 0+1 = 1, and one increment is
// lost. The final value is 1 on every run, without sleeps or lucky timing.
int run_forced() {
	std::atomic<int> counter{0};
	std::barrier gate(2);  // 2 workers must arrive before either continues

	auto worker = [&](int id) {
		int tmp = counter.load();      // READ
		trace(id, "READ ", tmp);
		gate.arrive_and_wait();        // GATE: wait until both have read
		tmp = tmp + 1;                 // ADD (private)
		counter.store(tmp);            // WRITE
		trace(id, "WRITE", tmp);
	};

	std::thread w1(worker, 1);
	std::thread w2(worker, 2);
	w1.join();
	w2.join();
	return counter.load();
}

// Repair: one mutex around the whole read-add-write. While one worker holds
// it, the other cannot read, so the second read always sees the first
// write. The final value is 2 on every run.
// There is no barrier inside the locked region. One there would deadlock:
// the worker holding the lock would wait at the barrier for the other worker,
// while the other worker waits for the lock and never reaches the barrier.
int run_repaired() {
	std::atomic<int> counter{0};
	std::mutex counter_mutex;

	auto worker = [&](int id) {
		std::lock_guard<std::mutex> lock(counter_mutex);  // LOCK
		int tmp = counter.load();      // READ
		trace(id, "READ ", tmp);
		tmp = tmp + 1;                 // ADD (private)
		counter.store(tmp);            // WRITE
		trace(id, "WRITE", tmp);
	};                                 // UNLOCK when lock goes out of scope

	std::thread w1(worker, 1);
	std::thread w2(worker, 2);
	w1.join();
	w2.join();
	return counter.load();
}

int main(int argc, char* argv[]) {
	std::string mode = (argc == 3 && std::string(argv[1]) == "--mode") ? argv[2] : "";

	if (mode == "forced") {
		std::cout << "mode = forced (barrier between reads and writes)\n";
		int final_value = run_forced();  // run first so the trace prints before the result
		std::cout << "final counter = " << final_value << " (expected 1)\n";
	} else if (mode == "repaired") {
		std::cout << "mode = repaired (one mutex around read-add-write)\n";
		int final_value = run_repaired();
		std::cout << "final counter = " << final_value << " (expected 2)\n";
	} else {
		std::cerr << "usage: " << argv[0] << " --mode forced|repaired\n";
		return 1;
	}
	return 0;
}
