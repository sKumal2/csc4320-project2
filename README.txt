CSC4320/6320 Project 2 - Concurrent Job Processing
==================================================

Producers place jobs into a bounded FIFO queue and consumers remove and
process them. The queue is implemented twice: with a mutex and condition
variables (cv mode), and with semaphores and a mutex (sem mode).

Status: race experiment, cv and sem queue modes, checker, test matrix
(run_tests.sh) and both investigations are done.


Environment
-----------
Operating system:  macOS 26.6.2 (Darwin 25.6.0, arm64)
Language:          C++20 (needed for std::counting_semaphore, std::barrier)
Compiler:          Apple clang version 21.0.0 (clang-2100.1.1.101)
                   Target: arm64-apple-darwin25.6.0
                   Thread model: posix
                   (from `clang++ --version`; on this machine g++ is an
                   alias for the same Apple clang)
Build flags:       -std=c++20 -Wall -Wextra -pedantic -pthread -O2


Assigned seed
-------------
7  (individual seed assigned in iCollege)


File layout
-----------
src/
  config.hpp / config.cpp        Config, Mode, load_config(), parse_mode()
  workload.hpp / workload.cpp    compute_result(), job_delay_ms()
  bounded_queue.hpp / .cpp       Record, Event, Summary, class BoundedQueue
                                 (put / get / record_done for cv and sem)
  queue_main.cpp                 producer(), consumer(), CSV output,
                                 summary, main() lifecycle
  race.cpp                       controlled race experiment and mutex repair
  EnvironmentTest.cpp            C++20 toolchain check
  SmokeTest.cpp                  Day 7 thread smoke test

checker/
  checker.cpp                    independent trace checker (reads only a
                                 config file and events.csv; does not use
                                 any code from src/)

config/       saved valid and invalid test configurations
traces/       raw traces by mode and test case (cv/, sem/)
evidence/     design, smoke test, race outputs, investigations
Makefile      build targets (see below)


Build
-----
  make all          build bin/queue, bin/race, and bin/checker
  make queue        build only the queue program
  make race         build only the race program
  make checker      build only the checker
  make envtest      build and run the C++20 environment check
  make smoketest    build and run the thread smoke test
  make clean        remove the bin/ directory

All executables are written to bin/. No prebuilt files are needed.


Run
---
Queue program (mode is chosen on the command line, not in the config file):
  ./bin/queue --mode cv|sem [--config <file>] [--out <folder>]
    --config  default config/public.txt
    --out     default current folder; created if missing. Receives
              events.csv and summary.txt.
  Examples:
    ./bin/queue --mode cv
    ./bin/queue --mode sem --config config/public.txt --out traces/sem/public
  An invalid option or config file prints an error and exits 1 before any
  thread starts.

Race experiment:
  ./bin/race --mode forced      # lost update, final counter 1
  ./bin/race --mode repaired    # mutex repair, final counter 2

Checker:
  ./bin/checker <config file> <events.csv>
  Prints PASS with totals and exits 0 for a valid trace.
  Prints FAIL with an event number (or EOF) and a reason, and exits
  nonzero, for an invalid trace.

Tests (spec Section 7), all in one command:
  make all && ./run_tests.sh
  Runs every case in both modes, checks every trace, and ends with
  "ALL OK" (exit 0) or the number of unexpected results. It deletes and
  rewrites traces/cv, traces/sem, traces/invalid and traces/corrupted.

  Configs (config/):   public, tiny, nowork, fewjobs, personal (seed 7:
                       jobs=127 producers=3 consumers=4 capacity=4
                       delay_ms=1), stress; invalid/ holds the 4 bad files.
  Valid runs:          traces/<cv|sem>/<case>/ and
                       traces/<cv|sem>/stress/run1..run5/, each with
                         config.txt       config used
                         events.csv       raw trace
                         summary.txt      queue summary
                         checker.txt      checker verdict
                         exit_status.txt  queue and checker exit statuses
  Invalid configs:     traces/invalid/<name>/ with config.txt, output.txt
                       (the rejection message) and exit_status.txt.
  Corrupted traces:    traces/corrupted/duplicate_enq/ and
                       traces/corrupted/bad_done_result/, each with
                       original_events.csv (unchanged copy of
                       traces/cv/public/events.csv), corrupted_events.csv,
                       description.txt, checker.txt and exit_status.txt.
                       These are INTENTIONAL negative tests, not valid runs.


Investigations (spec Section 8)
-------------------------------
  make all && evidence/investigations/run_investigations.sh
  Both are INTENTIONAL mutations (no real defect of this kind occurred).
  The script copies src/ to a temporary folder outside the project,
  applies the mutation there, builds and runs it, then reruns the real
  program. src/ is never changed and no binaries are saved.
    inv1_sem_missing_release/     sem mode, empty_.release() removed -> hang
    inv2_cv_if_instead_of_while/  cv mode, `if` instead of `while` -> checker
                                  FAIL (occupancy -1 / above capacity)
  Each folder: README.txt (symptom, source excerpt, hypothesis, change,
  rerun), mutation.diff, mutated_bounded_queue.cpp, output_mutated.txt,
  output_fixed.txt.
  Timeout used (macOS has no `timeout` command):
    perl -e 'alarm 10; exec @ARGV' <command>
  A process killed by it exits with status 142.


Failure and interruption policy
-------------------------------
Exit status of bin/queue: 0 = success; 1 = bad input, thread creation
failed, or output files could not be written; 2 = a synchronization
operation failed.

- Bad config or options: rejected with a message before any thread starts
  (exit 1).
- Thread creation fails (std::system_error): main joins the producers that
  started, sends one STOP per started consumer, joins them, and exits 1.
  No thread is left running.
- A mutex, condition-variable or semaphore call fails (std::system_error)
  in a producer, consumer or MAIN: the thread prints
  "fatal: <actor>: synchronization failure: ..." and the program exits 2
  at once (fatal_sync_error in src/queue_main.cpp). It is never ignored
  or retried, because a half-finished thread could leave others waiting
  forever.
- Interruption: none. C++ std::thread cannot be interrupted, and the
  program uses no timeouts or cancellation. Producers stop after their
  last job; consumers stop only after removing their STOP record.
- Spurious wakeups are harmless: every condition-variable wait is inside a
  while loop that re-checks the condition.


Known limitations
-----------------
- Passing tests show only that the runs we made were correct. The OS
  chooses the thread schedule, so a rare interleaving may never have been
  tested. Correctness rests on the reasoning in report.pdf (Sections 3-5).
- Tests cannot prove the program never deadlocks, only that every saved
  run finished.
- Timings (elapsed_ms) come from one machine (Apple Silicon, macOS) with a
  millisecond clock and very short runs. They differ between runs and do
  not show that one mode is faster in general.
- Threads cannot be interrupted or cancelled. A thread that hung would
  hang the program; tests rely on an external timeout to detect this.
- macOS has no `timeout` command, so the investigation script uses
  perl -e 'alarm 10; exec @ARGV' instead. On Linux, `timeout 10` works.
- events.csv and summary.txt are written only after all threads are
  joined, so a run that hangs or is killed leaves no trace.
- Tested on macOS with Apple clang only. The code uses only standard
  C++20, so it should build with any C++20 compiler, but that was not
  tested.
- The checker stops at the first rule it finds broken and reports only
  that one.
