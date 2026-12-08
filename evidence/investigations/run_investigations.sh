#!/bin/bash
# run_investigations.sh - reproduces both INTENTIONAL mutation investigations.
# Usage (from the project folder):  make all && evidence/investigations/run_investigations.sh
#
# Each mutation is applied to a COPY of src/ (saved as invN/mutated_bounded_queue.cpp),
# built in a temporary folder outside the project, and run with an external
# timeout. src/ itself is never changed. Then the real program is rerun to
# show the fixed outcome.
#
# Timeout: macOS has no `timeout` command, so this uses perl's alarm:
#   perl -e 'alarm 10; exec @ARGV' <command>
# A process killed by it exits with status 142 (128 + SIGALRM).

cd "$(dirname "$0")/../.."
D=evidence/investigations
TMP=$(mktemp -d)
timeout10() { perl -e 'alarm 10; exec @ARGV or die' "$@"; }

# build_mutant <inv folder> <sed expression>: copy src/, mutate, build into $TMP.
build_mutant() {
	rm -rf "$TMP/src" && cp -r src "$TMP/src"
	sed -i '' "$2" "$TMP/src/bounded_queue.cpp"
	cp "$TMP/src/bounded_queue.cpp" "$1/mutated_bounded_queue.cpp"
	diff -u src/bounded_queue.cpp "$1/mutated_bounded_queue.cpp" > "$1/mutation.diff"
	c++ -std=c++20 -O2 -pthread "$TMP"/src/{bounded_queue,config,queue_main,workload}.cpp -o "$TMP/queue"
}

# ---- inv1: sem mode, consumer never returns the empty permit ----------------
I=$D/inv1_sem_missing_release
mkdir -p "$I"
build_mutant "$I" 's|^		empty_.release();.*$|		// INTENTIONAL MUTATION (inv1): empty_.release() removed|'
{
	echo "\$ timeout10 queue(MUTATED) --mode sem --config config/public.txt"
	timeout10 "$TMP/queue" --mode sem --config config/public.txt --out "$TMP/out1"
	echo "exit status: $?   (142 = killed by the 10 s timeout, i.e. it hung)"
	echo "events.csv written: $([ -f "$TMP/out1/events.csv" ] && echo yes || echo no)"
} > "$I/output_mutated.txt" 2>&1
{
	echo "\$ timeout10 ./bin/queue --mode sem --config config/public.txt   (fixed: real src/)"
	timeout10 ./bin/queue --mode sem --config config/public.txt --out "$TMP/fix1"
	echo "exit status: $?"
	echo "\$ ./bin/checker config/public.txt events.csv"
	./bin/checker config/public.txt "$TMP/fix1/events.csv"
	echo "checker exit status: $?"
} > "$I/output_fixed.txt" 2>&1

# ---- inv2: cv mode, `if` instead of `while` around wait() -------------------
I=$D/inv2_cv_if_instead_of_while
mkdir -p "$I"
build_mutant "$I" 's|while (count_ == capacity_)|if (count_ == capacity_)  /* INTENTIONAL MUTATION (inv2) */|; s|while (count_ == 0)|if (count_ == 0)  /* INTENTIONAL MUTATION (inv2) */|'
for v in mutated fixed; do
	q=./bin/queue; [ $v = mutated ] && q=$TMP/queue
	for i in 1 2 3 4 5; do
		echo "--- run $i: queue($v) --mode cv --config config/stress.txt"
		timeout10 "$q" --mode cv --config config/stress.txt --out "$TMP/$v$i" > /dev/null
		echo "queue exit status: $?"
		echo "checker: $(./bin/checker config/stress.txt "$TMP/$v$i/events.csv")"
	done > "$I/output_$v.txt" 2>&1
done
# Keep one failing mutated trace as raw evidence.
cp "$TMP/mutated1/events.csv" "$I/mutated_run1_events.csv"

rm -rf "$TMP"
for f in $D/inv*/output_*.txt; do echo "== $f"; cat "$f"; done
