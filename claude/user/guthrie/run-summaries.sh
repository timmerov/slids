#!/bin/bash
#
# run a batch of guthrie configurations in parallel and save each summary.
#
# usage:
#   ./user/guthrie/run-summaries.sh [--list] ["common options"]
#
#   --list            print the planned runs and their file names. run nothing.
#   "common options"  replace COMMON for this batch. ex: "ntrials 20"
#
# writes results/run<stamp>_<tags>.txt next to this script.
# <stamp> is the batch start time. <tags> names the configuration.
# each file holds the same block save-summary.sh saves.
#

# ---------------------------------------------------------------------------
# settings. edit these.
# ---------------------------------------------------------------------------

# options every run gets.
COMMON="ntrials 3000"

# each axis is a list of "tag: guthrie options".
# the runs are every combination of one entry from each axis.
# the tags, joined by _, name the output file.
ELECTORATE=(
#    "clusters-shared:  electorate_method clusters axis_weight_method shared"
    "clusters-cluster: electorate_method clusters axis_weight_method cluster"
#    "clusters-voter:   electorate_method clusters axis_weight_method voter"
#    "random-shared:    electorate_method random   axis_weight_method shared"
#    "random-voter:     electorate_method random   axis_weight_method voter"
)
PRIMARY=(
#    "none:          primary_field_method none"
#    "fixed-lasts:   primary_field_method fixed_number primary_reduction_method most_lasts"
#    "fixed-firsts:  primary_field_method fixed_number primary_reduction_method fewest_firsts"
    "hybrid:        primary_field_method extras primary_reduction_method hybrid"
)
CANDIDATES=(
    "5c: ncandidates 5"
    "4c: ncandidates 4"
    "3c: ncandidates 3"
)
AXES=(ELECTORATE PRIMARY CANDIDATES)

# number of runs at once.
NJOBS=$(nproc)

# a run that takes longer than this is stopped. see timeout(1).
TIMEOUT=15m

# a stopped run is restarted this many times. each try gets a new seed.
RETRIES=1

# ---------------------------------------------------------------------------
# machinery. no need to edit below here.
# ---------------------------------------------------------------------------

# options are split on whitespace. never glob them.
set -f

script_dir="$(dirname "$0")"
guthrie="$script_dir/../../bin/guthrie"
results_dir="$script_dir/results"

list_only=0
if [ "$1" = "--list" ]; then
    list_only=1
    shift
fi
if [ $# -gt 0 ]; then
    COMMON="$1"
fi

# trim leading and trailing whitespace.
trim() {
    local s="$1"
    s="${s#"${s%%[![:space:]]*}"}"
    s="${s%"${s##*[![:space:]]}"}"
    printf '%s' "$s"
}

# build every combination.
# each run is "tags|options".
runs=("|")
for axis in "${AXES[@]}"; do
    declare -n entries="$axis"
    next=()
    for run in "${runs[@]}"; do
        tags="${run%%|*}"
        opts="${run#*|}"
        for entry in "${entries[@]}"; do
            tag=$(trim "${entry%%:*}")
            opt=$(trim "${entry#*:}")
            if [ -n "$tags" ]; then
                next+=("${tags}_${tag}|${opts} ${opt}")
            else
                next+=("${tag}|${opt}")
            fi
        done
    done
    runs=("${next[@]}")
    unset -n entries
done

stamp=$(date '+%Y_%m_%d_%H_%M_%S')

if [ $list_only -eq 1 ]; then
    for run in "${runs[@]}"; do
        tags="${run%%|*}"
        opts="${run#*|}"
        echo "results/run${stamp}_${tags}.txt: $COMMON $(trim "$opts")"
    done
    echo "${#runs[@]} runs."
    exit 0
fi

if [ ! -x "$guthrie" ]; then
    echo "run-summaries: $guthrie not found. build it: make -C user/guthrie" >&2
    exit 1
fi
mkdir -p "$results_dir"

#
# control-c (or kill) stops every run and removes partial files.
# the runs are background jobs: they ignore SIGINT.
# so the script catches it and sends SIGTERM to its whole process group.
# the script ignores its own SIGTERM, waits for the runs to die, then exits.
#
interrupted() {
    trap '' INT TERM
    echo "run-summaries: interrupted. stopping all runs." >&2
    kill -TERM 0
    wait
    rm -f "$results_dir"/run"${stamp}"_*.tmp
    exit 130
}
trap interrupted INT TERM

# run one configuration and save its summary.
run_one() {
    local tags="$1"
    local opts="$2"
    local out="$results_dir/run${stamp}_${tags}.txt"
    local try
    for (( try = 0; try <= RETRIES; ++try )); do
        if [ $try -eq 0 ]; then
            echo "start: $tags" >&2
        else
            echo "restart $try: $tags" >&2
        fi
        try_one "$tags" "$opts" "$out"
        case $? in
            0) return 0 ;;
            2) ;;
            *) return 1 ;;
        esac
    done
    echo "FAILED: $tags timed out $try times ($COMMON $opts)" >&2
    return 1
}

# one try at one configuration.
# returns 0 saved, 1 failed, 2 timed out.
try_one() {
    local tags="$1"
    local opts="$2"
    local out="$3"
    local tmp="$out.tmp"
    local pretty
    pretty=$(date '+%Y %b %d %H:%M:%S')

    # keep the block from the last "Configuration:" line to the end.
    local block
    # --foreground keeps guthrie in our process group so control-c reaches it.
    block=$(timeout --foreground "$TIMEOUT" "$guthrie" $COMMON $opts | awk '
        $0 == "Configuration:" {
            found = 1
            nlines = 0
        }
        found {
            lines[++nlines] = $0
        }
        END {
            if (!found) {
                exit 1
            }
            for (i = 1; i <= nlines; ++i) {
                print lines[i]
            }
        }
    '; s=("${PIPESTATUS[@]}"); [ "${s[0]}" -ne 0 ] && exit "${s[0]}"; exit "${s[1]}")
    local rc=$?
    if [ $rc -eq 124 ]; then
        echo "timeout: $tags after $TIMEOUT" >&2
        return 2
    fi
    if [ $rc -ne 0 ]; then
        echo "FAILED: $tags ($COMMON $opts)" >&2
        return 1
    fi

    {
        echo "Date:"
        echo "$pretty"
        echo
        printf '%s\n' "$block"
    } > "$tmp"
    mv "$tmp" "$out"
    echo "done:  $tags -> $out" >&2
}

# run them NJOBS at a time.
nfailed=0
nrunning=0
for run in "${runs[@]}"; do
    if [ $nrunning -ge "$NJOBS" ]; then
        wait -n || ((++nfailed))
        ((--nrunning))
    fi
    run_one "${run%%|*}" "$(trim "${run#*|}")" &
    ((++nrunning))
done
while [ $nrunning -gt 0 ]; do
    wait -n || ((++nfailed))
    ((--nrunning))
done

if [ $nfailed -gt 0 ]; then
    echo "run-summaries: $nfailed of ${#runs[@]} runs failed." >&2
    exit 1
fi
echo "run-summaries: ${#runs[@]} runs saved." >&2
