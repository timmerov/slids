#!/usr/bin/env bash
# run_guthrie.sh — sweep seeds through guthrie (ntrials=1) looking for crashes and slow runs.
#
# Usage: ./run_guthrie.sh [-j jobs] [-t timeout] [-b binary] [-o outdir] seed|lo-hi ... [-- extra args]
#   -j  parallel runs                  (default 12)
#   -t  per-run limit, timeout(1) syntax: 15s, 1m  (default 15s)
#   -b  binary to run                  (default ../../bin/guthrie)
#   -o  output directory               (default sweep)
#   seeds are single numbers or inclusive ranges lo-hi; seed 0 (= random) is skipped.
#   anything after -- is passed to every run.
# Each run is: <binary> ntrials=1 seed_choice=S [extra args]
# A hit (SEGV / SLOW / SIG / EXIT) keeps its output in <outdir>/seedS.txt and is listed
# in <outdir>/hits.txt; clean runs' output is deleted.
# Each default can also be set with an environment variable: JOBS, TIMEOUT, BIN, OUTDIR.

set -u

JOBS=${JOBS:-12}
TIMEOUT=${TIMEOUT:-15s}
BIN=${BIN:-../../bin/guthrie}
OUTDIR=${OUTDIR:-sweep}

usage() { sed -n '2,14p' "$0"; }

while getopts "j:t:b:o:h" opt; do
    case $opt in
        j) JOBS=$OPTARG ;;
        t) TIMEOUT=$OPTARG ;;
        b) BIN=$OPTARG ;;
        o) OUTDIR=$OPTARG ;;
        h) usage; exit 0 ;;
        *) usage >&2; exit 2 ;;
    esac
done
shift $((OPTIND - 1))

# split the remaining args into seed specs and pass-through args.
specs=()
while [ $# -gt 0 ] && [ "$1" != "--" ]; do
    specs+=("$1")
    shift
done
[ "${1:-}" = "--" ] && shift
extra=("$@")

if [ ${#specs[@]} -eq 0 ]; then
    echo "error: no seeds given" >&2
    usage >&2
    exit 2
fi
for s in "${specs[@]}"; do
    if ! [[ $s =~ ^[0-9]+(-[0-9]+)?$ ]]; then
        echo "error: bad seed spec '$s' (want N or LO-HI)" >&2
        exit 2
    fi
done
if [ ! -x "$BIN" ]; then
    echo "error: $BIN not found or not executable" >&2
    exit 1
fi

mkdir -p "$OUTDIR"
hits="$OUTDIR/hits.txt"
: > "$hits"

# emit every seed, one per line.
seeds() {
    local s
    for s in "${specs[@]}"; do
        if [[ $s == *-* ]]; then
            seq "${s%-*}" "${s#*-}"
        else
            echo "$s"
        fi
    done
}

# run one seed, classify, keep output only for a hit.
run_one() {
    local seed=$1 out="$OUTDIR/seed$1.txt" rc tag
    # --foreground keeps the binary in our process group so control-c reaches it.
    timeout --foreground "$TIMEOUT" "$BIN" ntrials=1 "seed_choice=$seed" "${extra[@]}" > "$out" 2>&1
    rc=$?
    case $rc in
        0)   rm -f "$out"; return 0 ;;
        124) tag="SLOW  (> $TIMEOUT)" ;;
        139) tag="SEGV" ;;
        *)   if [ $rc -gt 128 ]; then tag="SIG   (signal $((rc - 128)))"; else tag="EXIT  ($rc)"; fi ;;
    esac
    echo "seed $seed: $tag" | tee -a "$hits"
}

# control-c (or kill) stops every run.
# the runs are background jobs: they ignore SIGINT.
# so send SIGTERM to the whole process group, ignoring our own copy.
# then remove the output of runs that were cut off: it is not a hit.
interrupted() {
    trap '' INT TERM
    echo "interrupted, killing runs" >&2
    kill -TERM 0
    wait
    local f n
    for f in "$OUTDIR"/seed*.txt; do
        [ -e "$f" ] || continue
        n=${f##*/seed}
        n=${n%.txt}
        grep -q "^seed $n:" "$hits" || rm -f "$f"
    done
    exit 130
}
trap interrupted INT TERM

echo "sweeping seeds ${specs[*]} with $JOBS jobs, limit $TIMEOUT, ntrials=1 -> $OUTDIR/"
total=0
running=0
while read -r seed; do
    [ "$seed" -eq 0 ] && continue
    if [ $running -ge "$JOBS" ]; then
        wait -n
        running=$((running - 1))
    fi
    run_one "$seed" &
    running=$((running + 1))
    total=$((total + 1))
done < <(seeds)
wait

nsegv=$(grep -c ': SEGV' "$hits")
nslow=$(grep -c ': SLOW' "$hits")
nother=$(grep -c -E ': (SIG|EXIT)' "$hits")
echo "done: $total seeds, $nsegv segv, $nslow slow, $nother other -> $hits"
[ -s "$hits" ] && exit 1
exit 0
