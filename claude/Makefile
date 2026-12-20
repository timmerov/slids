# Top-level build: `make` = make.sh, `make test` = run_tests.sh, `make clean`.
#
# The directories build one after another (each recipe runs them in order), so
# a top-level -j can't reorder them. Each sub-make gets $(J); override with
# `make J=-j4`.

J ?= -j8

# The test recipe uses bash ($'...' escapes, process substitution).
SHELL := /bin/bash

# Build order: the compiler first, then the library everything links against.
BUILD_DIRS = compiler lib examples test user

# Directories whose binaries share bin/ (checked for name clashes).
BIN_DIRS = compiler examples test user

.PHONY: all build check-bins test clean

all: check-bins build
	@echo "done!"

# Every Makefile links into a shared bin/ directory. Two Makefiles naming the
# same binary silently overwrite each other, so list every binary first and
# stop on a duplicate. print-bins builds nothing.
check-bins:
	@echo "checking binary names..."
	@clashes=$$(for d in $(BIN_DIRS); do \
	        $(MAKE) -s --no-print-directory -C $$d print-bins || exit 1; \
	    done | awk '{ n[$$1]++; dirs[$$1] = dirs[$$1] " " $$2 } \
	        END { for (b in n) if (n[b] > 1) print b ":" dirs[b] }') || exit 1; \
	if [ -n "$$clashes" ]; then \
	    echo "**Error** binary built by more than one Makefile:"; \
	    echo "$$clashes"; \
	    exit 1; \
	fi

build: check-bins
	@for d in $(BUILD_DIRS); do \
	    echo "building $$d..."; \
	    $(MAKE) $(J) -C $$d || { echo "$$d build FAILED"; exit 1; }; \
	done

# Run the positive and negative suites and print a grand-total summary across
# all subdirectories. The runners print "N passed, M failed" (positives) and
# "N passed, S skipped, M failed" (negatives); those lines are summed rather
# than trusting make's loop exit status (which only reflects the last subdir).
# FAIL lines are red only on a terminal; the tally files stay uncolored.
test: build
	@echo "running type-arena self-test..."
	@./bin/slidsc --type-selftest || { echo "type self-test FAILED"; exit 1; }
	@TMP=$$(mktemp -d); trap 'rm -rf "$$TMP"' EXIT; \
	if [ -t 1 ]; then RED=$$'\033[31m'; RESET=$$'\033[0m'; else RED=""; RESET=""; fi; \
	colorize() { if [ -n "$$RED" ]; then sed -u "s/^  FAIL.*/$${RED}&$${RESET}/"; else cat; fi; }; \
	red_if() { if [ "$$1" -ne 0 ]; then printf '%s%4d%s' "$$RED" "$$1" "$$RESET"; else printf '%4d' "$$1"; fi; }; \
	echo "running positive tests..."; \
	$(MAKE) $(J) -C test positives 2>&1 | tee "$$TMP/pos.out" | colorize; \
	echo "running negative tests..."; \
	$(MAKE) $(J) -C test negatives 2>&1 | tee "$$TMP/neg.out" | colorize; \
	read pos_pass pos_fail < <(awk \
	    '/^[0-9]+ passed, [0-9]+ failed$$/ { p += $$1; f += $$3 } END { print p+0, f+0 }' \
	    "$$TMP/pos.out"); \
	read neg_pass neg_skip neg_fail < <(awk \
	    '/^[0-9]+ passed, [0-9]+ skipped, [0-9]+ failed$$/ { p += $$1; s += $$3; f += $$5 } END { print p+0, s+0, f+0 }' \
	    "$$TMP/neg.out"); \
	total_pass=$$((pos_pass + neg_pass)); \
	total_fail=$$((pos_fail + neg_fail)); \
	echo; \
	echo "==================== SUMMARY ===================="; \
	printf "  positive:  %4d passed, %s failed\n" "$$pos_pass" "$$(red_if "$$pos_fail")"; \
	printf "  negative:  %4d passed, %4d skipped, %s failed\n" "$$neg_pass" "$$neg_skip" "$$(red_if "$$neg_fail")"; \
	echo   "  -------------------------------------------------"; \
	printf "  total:     %4d passed, %4d skipped, %s failed\n" "$$total_pass" "$$neg_skip" "$$(red_if "$$total_fail")"; \
	echo "================================================="; \
	[ "$$total_fail" -eq 0 ]

clean:
	@for d in $(BUILD_DIRS); do $(MAKE) -C $$d clean; done
