// bounded_queue.hpp - bounded FIFO queue shared by producers and consumers
// (spec Sections 4-5). One class, two synchronization modes (cv / sem).
#pragma once

#include <condition_variable>
#include <mutex>
#include <semaphore>
#include <string>
#include <vector>

#include "config.hpp"

struct Record {
	bool is_stop = false;  // true for STOP1..STOPC
	int  id      = 0;      // real job ID, or STOP number (1..C)
};

// One row of events.csv: seq,actor,event,job_id,occupancy,result
struct Event {
	long        seq = 0;
	std::string actor;      // P0.., C0.., MAIN
	std::string event;      // ENQ, DEQ, DONE, STOP_ENQ, STOP_GET
	std::string job_id;     // "5" or "STOP2"
	int         occupancy = 0;
	std::string result;     // "-" or the computed integer
};

struct Summary {
	int       jobs          = 0;
	int       produced      = 0;
	int       dequeued      = 0;
	int       completed     = 0;
	long long result_sum    = 0;
	int       max_occupancy = 0;
	long long elapsed_ms    = 0;
};

class BoundedQueue {
public:
	BoundedQueue(Mode mode, int capacity, int jobs);

	// Insert at the tail, blocking while the queue is full. Logs ENQ/STOP_ENQ.
	void put(const Record& rec, const std::string& actor);

	// Remove the head record, blocking while empty. Logs DEQ/STOP_GET.
	Record get(const std::string& actor);

	// Log DONE for a finished job and update the stats.
	void record_done(const std::string& actor, int job_id, long long result);

	// Call only after all threads are joined.
	const std::vector<Event>& events() const { return log_; }
	Summary& summary() { return summary_; }

private:
	// Shared by both modes. The caller MUST hold mutex_ and must already know
	// there is room (insert_locked) or a record (remove_locked).
	void   insert_locked(const Record& rec, const std::string& actor);
	Record remove_locked(const std::string& actor);
	void   log_locked(const std::string& actor, const std::string& event,
	                  const std::string& job_id, const std::string& result);

	Mode mode_;
	int  capacity_;

	// Circular buffer: a fixed array of `capacity_` slots.
	//   head_  = index of the oldest record (the next one get() takes)
	//   tail_  = index of the next free slot (where put() writes)
	//   count_ = records in the buffer now, STOPs included (= occupancy)
	// Both indexes wrap with % capacity_.
	std::vector<Record> buffer_;
	int head_  = 0;
	int tail_  = 0;
	int count_ = 0;

	// The one queue mutex. It protects buffer_, head_, tail_, count_, log_
	// and summary_. Job processing never happens while it is held.
	std::mutex mutex_;

	// CV mode: both are always waited on with mutex_ held, inside a while loop.
	std::condition_variable not_full_;   // producers wait here while count_ == capacity_
	std::condition_variable not_empty_;  // consumers wait here while count_ == 0

	// SEM mode: empty_ = free slots (starts at capacity), full_ = records
	// (starts at 0). 64 = largest allowed capacity.
	std::counting_semaphore<64> empty_;
	std::counting_semaphore<64> full_;

	std::vector<Event> log_;
	Summary            summary_;
};
