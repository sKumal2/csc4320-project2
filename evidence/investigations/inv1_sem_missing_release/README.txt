Investigation 1 - sem mode hangs when a consumer does not return its empty permit
==============================================================================
*** INTENTIONAL MUTATION ***
No real defect of this kind occurred during development, so this defect was
introduced on purpose, in a separate copy of src/bounded_queue.cpp
(mutated_bounded_queue.cpp in this folder). The final src/ was never changed.
Reproduce everything with: evidence/investigations/run_investigations.sh


1. Symptom
----------
Input:  ./queue --mode sem --config config/public.txt  (mutated build)
        run with an external 10-second timeout: perl -e 'alarm 10; exec @ARGV' ...
Output (output_mutated.txt): nothing is printed, the process is killed by the
timeout (exit status 142), and no events.csv is written. The program hangs.
The public case normally finishes in about 0 ms.


2. Source before the change (the mutated copy, in get(), sem branch)
--------------------------------------------------------------------
	if (mode_ == Mode::SEM) {
		full_.acquire();   // claim a record
		{
			std::lock_guard<std::mutex> lock(mutex_);
			rec = remove_locked(actor);
		}
		// INTENTIONAL MUTATION (inv1): empty_.release() removed
		return rec;
	}
(full diff: mutation.diff)


3. Hypothesis
-------------
empty_ starts at capacity (2) and is the only thing that lets a producer
insert. Each put() uses one empty permit. A get() frees a slot but no longer
gives the permit back. So after 2 puts the count is 0 forever. The third
put() blocks in empty_.acquire() even though the buffer is now empty.

That producer never finishes, so main waits forever at the producer join and
never sends the STOPs. The consumers then wait forever in full_.acquire().
Nothing crashes; everyone just waits. events.csv is only written after all
joins, which is why there is no trace.

Expected: the hang does not depend on timing. With capacity 2 and 6 jobs it
must happen on every run.


4. Change
---------
Put the release back, after the mutex is unlocked (the real src/):
		}
		empty_.release();  // one more free slot
		return rec;


5. Rerun after the change (output_fixed.txt)
--------------------------------------------
Same command and same timeout with the real program: exit status 0,
jobs=produced=dequeued=completed=6, result_sum=3852, and the checker prints
PASS events=22 ... result_sum=3852 (exit 0).


Lesson
------
In semaphore mode every acquire() needs a matching release() on the other
side (put: empty -> full; get: full -> empty). A missing release does not
crash: it slowly "leaks" permits until everything waits. A timeout is the
only way to see the failure, so tests of this mode must use one.
