#!/bin/bash
#
# Build the compiler + tests, run the positive and negative suites, and print
# a grand-total summary across all subdirectories. Exits nonzero if any test
# failed (build failures abort early).

OPTS="-j 8"

echo "building slids compiler..."
make ${OPTS} -C compiler/ || { echo "compiler build FAILED"; exit 1; }

echo "building library..."
make ${OPTS} -C lib/ || { echo "library build FAILED"; exit 1; }

echo "running type-arena self-test..."
./bin/slidsc --type-selftest || { echo "type self-test FAILED"; exit 1; }

echo "building examples code..."
make ${OPTS} -C examples/ || { echo "examples build FAILED"; exit 1; }

echo "building test code..."
make ${OPTS} -C test/ || { echo "test build FAILED"; exit 1; }

echo "building user code..."
make ${OPTS} -C user/ || { echo "user build FAILED"; exit 1; }

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

# FAIL lines in red — only on a terminal (a log / redirect stays plain). Applied
# AFTER tee, so the tally files the awk below parses stay uncolored.
if [ -t 1 ]; then
    RED=$'\033[31m'
    RESET=$'\033[0m'
else
    RED=""
    RESET=""
fi
colorize() {
    if [ -n "$RED" ]; then
        sed -u "s/^  FAIL.*/${RED}&${RESET}/"
    else
        cat
    fi
}
# A nonzero failure count in red.
red_if() { if [ "$1" -ne 0 ]; then printf '%s%4d%s' "$RED" "$1" "$RESET"; else printf '%4d' "$1"; fi; }

echo "running positive tests..."
make ${OPTS} -C test/ positives 2>&1 | tee "$TMP/pos.out" | colorize

echo "running negative tests..."
make ${OPTS} -C test/ negatives 2>&1 | tee "$TMP/neg.out" | colorize

# Aggregate the per-subdir tally lines into grand totals. The runners print
# "N passed, M failed" (positives) and "N passed, S skipped, M failed"
# (negatives); sum those rather than trust make's loop exit status (which only
# reflects the last subdir).
read pos_pass pos_fail < <(awk \
    '/^[0-9]+ passed, [0-9]+ failed$/ { p += $1; f += $3 } END { print p+0, f+0 }' \
    "$TMP/pos.out")
read neg_pass neg_skip neg_fail < <(awk \
    '/^[0-9]+ passed, [0-9]+ skipped, [0-9]+ failed$/ { p += $1; s += $3; f += $5 } END { print p+0, s+0, f+0 }' \
    "$TMP/neg.out")

total_pass=$((pos_pass + neg_pass))
total_fail=$((pos_fail + neg_fail))

echo
echo "==================== SUMMARY ===================="
printf "  positive:  %4d passed, %s failed\n" "$pos_pass" "$(red_if "$pos_fail")"
printf "  negative:  %4d passed, %4d skipped, %s failed\n" "$neg_pass" "$neg_skip" "$(red_if "$neg_fail")"
echo   "  -------------------------------------------------"
printf "  total:     %4d passed, %4d skipped, %s failed\n" "$total_pass" "$neg_skip" "$(red_if "$total_fail")"
echo "================================================="

[ "$total_fail" -eq 0 ]
