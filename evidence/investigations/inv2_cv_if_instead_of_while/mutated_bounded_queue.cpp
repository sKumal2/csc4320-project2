// bounded_queue.cpp - BoundedQueue implementation for cv and sem modes.
//
// Locking rule for the whole file: every read or write of buffer_, head_,
// tail_, count_, log_ and summary_ happens while mutex_ is held. Every event
// is logged in the same locked section as the change it describes, so seq
// order is the real order of operations and occupancy is exact.
#include "bounded_queue.hpp"

// sem mode: empty = capacity (all slots free), full = 0 (queue starts empty).
BoundedQueue::BoundedQueue(Mode mode, int capacity, int jobs)
	: mode_(mode), capacity_(capacity), buffer_(capacity),
	  empty_(capacity), full_(0) {
	summary_.jobs = jobs;
}

// ---------------------------------------------------------------------------
// Shared buffer + logging (caller holds mutex_)
// ---------------------------------------------------------------------------

// Appends one CSV row. seq is the row's position in the log, so it is
// 1, 2, 3, ... in the exact order the locked operations happened.
// occupancy is count_ AFTER the operation this row describes.
void BoundedQueue::log_locked(const std::string& actor, const std::string& event,
                              const std::string& job_id, const std::string& result) {
	Event e;
	e.seq       = static_cast<long>(log_.size()) + 1;
	e.actor     = actor;
	e.event     = event;
	e.job_id    = job_id;
	e.occupancy = count_;
	e.result    = result;
	log_.push_back(e);
}

// Write at the tail, then move the tail forward (wrapping).
// Precondition: count_ < capacity_.
void BoundedQueue::insert_locked(const Record& rec, const std::string& actor) {
	buffer_[tail_] = rec;
	tail_ = (tail_ + 1) % capacity_;
	++count_;

	if (count_ > summary_.max_occupancy) summary_.max_occupancy = count_;

	if (rec.is_stop) {
		log_locked(actor, "STOP_ENQ", "STOP" + std::to_string(rec.id), "-");
	} else {
		++summary_.produced;
		log_locked(actor, "ENQ", std::to_string(rec.id), "-");
	}
}

// Read at the head, then move the head forward (wrapping). Always taking
// the head and always writing at the tail is what makes the queue FIFO.
// Precondition: count_ > 0.
Record BoundedQueue::remove_locked(const std::string& actor) {
	Record rec = buffer_[head_];
	head_ = (head_ + 1) % capacity_;
	--count_;

	if (rec.is_stop) {
		log_locked(actor, "STOP_GET", "STOP" + std::to_string(rec.id), "-");
	} else {
		++summary_.dequeued;
		log_locked(actor, "DEQ", std::to_string(rec.id), "-");
	}
	return rec;
}

// ---------------------------------------------------------------------------
// put / get
// ---------------------------------------------------------------------------
// CV mode:  lock -> while (no room / nothing) wait -> change -> notify -> unlock.
//           WHILE, not if: after any wakeup the condition is re-checked.
// SEM mode: acquire permit -> lock -> change -> unlock -> release permit.
//           Permit BEFORE the lock: blocking on acquire() while holding the
//           mutex would deadlock, because the thread that could release the
//           permit needs that mutex first.

void BoundedQueue::put(const Record& rec, const std::string& actor) {
	if (mode_ == Mode::SEM) {
		empty_.acquire();  // claim a free slot
		{
			std::lock_guard<std::mutex> lock(mutex_);
			insert_locked(rec, actor);
		}
		full_.release();   // one more record available
		return;
	}

	std::unique_lock<std::mutex> lock(mutex_);
	if (count_ == capacity_)  /* INTENTIONAL MUTATION (inv2) */
		not_full_.wait(lock);  // releases the mutex while asleep
	insert_locked(rec, actor);
	not_empty_.notify_one();
}

Record BoundedQueue::get(const std::string& actor) {
	Record rec;
	if (mode_ == Mode::SEM) {
		full_.acquire();   // claim a record
		{
			std::lock_guard<std::mutex> lock(mutex_);
			rec = remove_locked(actor);
		}
		empty_.release();  // one more free slot
		return rec;
	}

	std::unique_lock<std::mutex> lock(mutex_);
	if (count_ == 0)  /* INTENTIONAL MUTATION (inv2) */
		not_empty_.wait(lock);
	rec = remove_locked(actor);
	not_full_.notify_one();
	return rec;
}

// Logs DONE after the consumer has processed the job OUTSIDE the lock.
// Nothing is added or removed, so the occupancy column shows count_ unchanged.
void BoundedQueue::record_done(const std::string& actor, int job_id, long long result) {
	std::lock_guard<std::mutex> lock(mutex_);
	++summary_.completed;
	summary_.result_sum += result;
	log_locked(actor, "DONE", std::to_string(job_id), std::to_string(result));
}
