#!/bin/bash
# run_tests.sh - runs the spec Section 7 test matrix and saves every result.
# Usage:  make all && ./run_tests.sh
#
# Each valid run gets its own folder traces/<mode>/<case>/ (stress:
# traces/<mode>/stress/run1..run5/) holding:
#   config.txt       the config used
#   events.csv       the raw trace
#   summary.txt      the queue summary
#   checker.txt      the checker's PASS/FAIL line
#   exit_status.txt  queue and checker exit statuses
# Invalid configs -> traces/invalid/<name>/, corrupted traces -> traces/corrupted/<name>/.

cd "$(dirname "$0")"
problems=0

# run_case <mode> <config> <folder>: one valid run, expected to PASS.
run_case() {
	mkdir -p "$3"
	cp "$2" "$3/config.txt"
	./bin/queue --mode "$1" --config "$2" --out "$3" > /dev/null
	echo "queue exit status: $?" > "$3/exit_status.txt"
	./bin/checker "$2" "$3/events.csv" > "$3/checker.txt"
	rc=$?
	echo "checker exit status: $rc" >> "$3/exit_status.txt"
	[ $rc -eq 0 ] || problems=$((problems + 1))
	echo "$3: $(cat "$3/checker.txt")"
}

# check_corrupted <name> <description>: corrupted.csv must FAIL.
check_corrupted() {
	d=traces/corrupted/$1
	echo "INTENTIONALLY CORRUPTED copy of traces/cv/public/events.csv: $2" > "$d/description.txt"
	./bin/checker config/public.txt "$d/corrupted_events.csv" > "$d/checker.txt"
	rc=$?
	echo "checker exit status: $rc" > "$d/exit_status.txt"
	[ $rc -ne 0 ] || problems=$((problems + 1))
	echo "$d: $(cat "$d/checker.txt")"
}

rm -rf traces/cv traces/sem traces/invalid traces/corrupted

# 1. Valid cases, both modes.
for mode in cv sem; do
	for c in public tiny nowork fewjobs personal; do
		run_case $mode config/$c.txt traces/$mode/$c
	done
	for i in 1 2 3 4 5; do
		run_case $mode config/stress.txt traces/$mode/stress/run$i
	done
done

# 2. Invalid configs: the queue must reject them before starting threads.
for f in config/invalid/*.txt; do
	d=traces/invalid/$(basename "$f" .txt)
	mkdir -p "$d"
	cp "$f" "$d/config.txt"
	./bin/queue --mode cv --config "$f" --out "$d" > "$d/output.txt" 2>&1
	rc=$?
	echo "queue exit status: $rc" > "$d/exit_status.txt"
	[ $rc -ne 0 ] || problems=$((problems + 1))
	echo "$d: $(head -1 "$d/output.txt")"
done

# 3. Two corrupted copies of a valid trace (the original is kept next to each).
src=traces/cv/public/events.csv
mkdir -p traces/corrupted/duplicate_enq traces/corrupted/bad_done_result
cp $src traces/corrupted/duplicate_enq/original_events.csv
cp $src traces/corrupted/bad_done_result/original_events.csv

# Repeat the first ENQ row, then renumber seq so numbering is not the error.
awk -F, -v OFS=, 'NR == 1 { print; next }
	{ $1 = ++n; print }
	$3 == "ENQ" && !done { done = 1; $1 = ++n; print }' $src \
	> traces/corrupted/duplicate_enq/corrupted_events.csv
check_corrupted duplicate_enq "the first ENQ row is repeated (seq renumbered)"

# Add 1 to the result of the first DONE row.
awk -F, -v OFS=, '$3 == "DONE" && !done { done = 1; $6 = $6 + 1 } { print }' $src \
	> traces/corrupted/bad_done_result/corrupted_events.csv
check_corrupted bad_done_result "the first DONE result is increased by 1"

echo
if [ $problems -eq 0 ]; then
	echo "ALL OK: valid runs passed, invalid configs rejected, corrupted traces failed"
else
	echo "PROBLEMS: $problems unexpected result(s)"
fi
exit $problems
