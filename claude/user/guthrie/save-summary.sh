#!/bin/bash
#
# save the configuration and summary of a guthrie run.
#
# usage: ./bin/guthrie | ./user/guthrie/save-summary.sh
#
# writes results/runYYYY_MM_DD_HH_MM_SS.txt next to this script.
# the saved block starts at the LAST "Configuration:" line and runs to the end
# of the output, so format changes inside the block don't matter.
#

results_dir="$(dirname "$0")/results"

now=$(date '+%s')
stamp=$(date -d "@$now" '+%Y_%m_%d_%H_%M_%S')
pretty=$(date -d "@$now" '+%Y %b %d %H:%M:%S')

# stream the input.
# report progress on stderr: trials 1-10 by 1, then by 10 to 100, then by 100.
# keep only the block from the most recent "Configuration:" line to the end.
block=$(awk '
    /^Trial: [0-9]+$/ {
        n = $2 + 0
        if (n <= 10 || (n <= 100 && n % 10 == 0) || n % 100 == 0) {
            print "Trial: " n > "/dev/stderr"
            fflush("/dev/stderr")
        }
    }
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
')
if [ $? -ne 0 ]; then
    echo "save-summary: no 'Configuration:' line in the input; nothing saved." >&2
    exit 1
fi

mkdir -p "$results_dir"
out="$results_dir/run$stamp.txt"

{
    echo "Date:"
    echo "$pretty"
    echo
    printf '%s\n' "$block"
} > "$out"

echo "saved: $out"
