Investigation 2 - cv mode corrupts the queue when wait() is guarded by `if`
==========================================================================
*** INTENTIONAL MUTATION ***
No real defect of this kind occurred during development, so this defect was
introduced on purpose, in a separate copy of src/bounded_queue.cpp
(mutated_bounded_queue.cpp in this folder). The final src/ was never changed.
Reproduce everything with: evidence/investigations/run_investigations.sh


1. Symptom
----------
Input:  ./queue --mode cv --config config/stress.txt  (mutated build), 5 runs,
        each with an external 10-second timeout.
Output (output_mutated.txt): the program does NOT crash or hang. Every run
exits 0 and prints a summary. But the checker rejects all 5 traces:
    FAIL at 11: bad occupancy -1
    FAIL at 19: bad occupancy -1
    FAIL at 10: bad occupancy -1
    FAIL at 10: bad occupancy -1
    FAIL at 39: occupancy above capacity
The first trace is saved as mutated_run1_events.csv. It has 7774 events;
a correct run has 3*2000 + 2*8 = 6016.

From mutated_run1_events.csv:
    6,C2,DEQ,9,2,-       C2 removes job 9
    7,C3,DEQ,17,1,-
    8,C3,DONE,17,1,3547
    9,C3,DEQ,25,0,-      queue is now empty (occupancy 0)
    10,C3,DONE,25,0,31
    11,C1,DEQ,9,-1,-     C1 removes from an EMPTY queue: job 9 again, occupancy -1
Job 9 is dequeued twice, and the occupancy goes negative.


2. Source before the change (the mutated copy)
----------------------------------------------
put():	std::unique_lock<std::mutex> lock(mutex_);
	if (count_ == capacity_)  /* INTENTIONAL MUTATION (inv2) */
		not_full_.wait(lock);
	insert_locked(rec, actor);

get():	std::unique_lock<std::mutex> lock(mutex_);
	if (count_ == 0)  /* INTENTIONAL MUTATION (inv2) */
		not_empty_.wait(lock);
	rec = remove_locked(actor);
(full diff: mutation.diff)


3. Hypothesis
-------------
Waking up from wait() does NOT mean the condition is still true. C1 was
waiting because the queue was empty. A producer inserted a record and
notified, which woke C1. But before C1 got the mutex back, other consumers
(C3 in the trace) took the lock and removed the records. With `if`, C1 does
not check again after waking up. It removes from an empty buffer: head
points at an old slot that still holds job 9, so job 9 is processed twice
and count_ becomes -1. The same race on the producer side inserts into a
full buffer ("occupancy above capacity") and overwrites a record.

Spurious wakeups (allowed by C++) cause the same problem.

Expected: this depends on timing, so it needs many threads competing for a
small buffer. The stress case (8 producers, 8 consumers, capacity 3) should
show it often. The tiny public case may not.


4. Change
---------
Use `while` again (the real src/), so the condition is re-checked with the
mutex held after every wakeup, and the thread waits again if it is false:
	while (count_ == capacity_)
		not_full_.wait(lock);
	...
	while (count_ == 0)
		not_empty_.wait(lock);


5. Rerun after the change (output_fixed.txt)
--------------------------------------------
Same 5 stress runs with the real program: every run exits 0 and the checker
prints PASS events=6016 jobs=2000 produced=2000 dequeued=2000
completed=2000 result_sum=4998000.


Lesson
------
This bug was silent: no crash, no hang, a normal-looking summary. Only the
independent checker found it, by replaying the queue and checking the
occupancy after every event. This is why a condition-variable wait must
always be in a while loop. It also shows the limit of testing: the bug
depends on timing, so a few passing small runs would not have revealed it.
