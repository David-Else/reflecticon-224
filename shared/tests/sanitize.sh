#!/bin/sh
# Every check tool under the sanitizers: the kit's own check (check_kit) and each machine's check_machine with
# its ROMs, in two builds of the JUCE-free tools (KIT_SANITIZE in the top-level CMakeLists.txt):
#   asan   address,undefined: reads and writes out of bounds, use after free, and undefined behaviour
#          (signed overflow, shifts past the width, misaligned or null accesses, bad enum or bool values)
#   tsan   thread: data races between the audio thread, the Host's worker and the thread driving it
#
#   sh shared/tests/sanitize.sh [--only asan|tsan] [--jobs N] [MACHINE ...]
#
# MACHINE: machine folders (dp4 sg323 ...); default every machine in machines.tsv. A machine's ROMs come from
# where its plugin looks first, <ID>_ROMPATH (DP4_ROMPATH, ...), else from the roms folder in its settings
# folder, where the installed plugins' ROMs are usually kept (macOS ~/Library/Application Support/<product>/roms,
# Linux ~/.config/<product>/roms); a machine with neither is skipped, and named. <ID>_CHECK_ARGS passes a
# machine's own options after the ROM folder, e.g. VVERB_CHECK_ARGS=--quick, or DP4_CHECK_ARGS=4567 for the
# sections that drive the machine's threads (the kit's host checks, live changes, the panel, a switch while
# running): the full checks of the DP/2, DP/4 and V-Verb take 40 to 70 minutes each under ASan.
# Builds go to build/sanitize-asan and build/sanitize-tsan, each tool's output to <build>/logs/<name>.log.
# A run fails if the tool exits non-zero or its log holds a sanitizer report (UBSan and TSan report and go on,
# so every report in a run is in the log). The machines run --jobs at a time (default 4: a tool under TSan
# takes several times its usual memory). Exit status 0 only if every run passed.
# The pull-request checks run check_kit the same way (.github/workflows/checks.yml).
set -u
cd "$(dirname "$0")/../.."

# The sanitizers' own settings, kept where a user set them. UBSan prints a stack with each report and
# skips the vendored code's reports listed in ubsan.supp.
UBSAN_OPTIONS=${UBSAN_OPTIONS:-print_stacktrace=1:suppressions=$PWD/shared/tests/ubsan.supp}
ASAN_OPTIONS=${ASAN_OPTIONS:-}
TSAN_OPTIONS=${TSAN_OPTIONS:-}
export UBSAN_OPTIONS ASAN_OPTIONS TSAN_OPTIONS
# macOS: the nano allocator cannot reserve its space next to ASan's and says so on every run
[ "$(uname)" = Darwin ] && export MallocNanoZone=0

# One run (the script calls itself, --jobs at a time): LOGS NAME BINARY [ROM_DIR =ARGS]. ARGS is one word list
# after an "=", as xargs on macOS drops an empty argument.
if [ "${1:-}" = --run-one ]; then
    logs=$2 name=$3 bin=$4
    shift 4
    start=$(date +%s)
    # shellcheck disable=SC2086
    (cd "$logs" && if [ $# -gt 0 ]; then exec "$bin" "$1" ${2#=}; else exec "$bin"; fi) > "$logs/$name.log" 2>&1
    status=$?
    reports=$(grep -c -E 'ERROR: (Address|Leak)Sanitizer|WARNING: ThreadSanitizer|runtime error:' "$logs/$name.log")
    first=$(grep -m 1 '^SUMMARY:' "$logs/$name.log" | sed 's/^SUMMARY: //')
    echo "$status $reports $(( $(date +%s) - start )) $first" > "$logs/$name.result"
    exit 0
fi

only="" jobs=4 machines=""
while [ $# -gt 0 ]; do
    case $1 in
    --only) only=$2; shift 2 ;;
    --jobs) jobs=$2; shift 2 ;;
    -h|--help) awk 'NR > 1 && !/^#/ { exit } NR > 1 { sub(/^# ?/, ""); print }' "$0"; exit 0 ;;
    -*) echo "sanitize.sh: unknown option $1 (see --help)" >&2; exit 2 ;;
    *) machines="$machines $1"; shift ;;
    esac
done
case $only in
"") sanitizers="asan tsan" ;;
asan|tsan) sanitizers=$only ;;
*) echo "sanitize.sh: --only asan or --only tsan" >&2; exit 2 ;;
esac
case $(uname) in
Darwin) settings="$HOME/Library/Application Support" ;;
*) settings="${XDG_CONFIG_HOME:-$HOME/.config}" ;;
esac
generator=""
command -v ninja > /dev/null && generator="-G Ninja"

# rom_dir MACHINE: sets roms to the folder its ROMs are read from and args to its <ID>_CHECK_ARGS ($tsv: that
# build's machines.tsv)
rom_dir() {
    product=$(grep -v '^#' "$tsv" | awk -F '\t' -v m="$1" '$1 == m { print $2 }')
    if [ -z "$product" ]; then
        echo "sanitize.sh: no machine $1 in $tsv" >&2
        return 1
    fi
    id=$(echo "$1" | tr 'a-z' 'A-Z')
    eval "roms=\${${id}_ROMPATH:-} args=\${${id}_CHECK_ARGS:-}"
    [ -n "$roms" ] || roms="$settings/$product/roms"
}

failed=0
for s in $sanitizers; do
    case $s in asan) flags=address,undefined ;; tsan) flags=thread ;; esac
    build=build/sanitize-$s
    logs=$PWD/$build/logs
    if [ ! -f "$build/CMakeCache.txt" ]; then
        # shellcheck disable=SC2086
        cmake -S . -B "$build" $generator -DKIT_CHECKS_ONLY=ON -DKIT_SANITIZE=$flags > /dev/null || exit 1
    else
        cmake "$build" > /dev/null || exit 1   # picks up new machine folders
    fi
    tsv=$build/machines.tsv
    [ -n "$machines" ] || machines=$(grep -v '^#' "$tsv" | cut -f1 | tr '\n' ' ')

    # what runs: check_kit, then each machine with ROMs (name, ROM folder)
    targets=check_kit runs="" skipped=""
    for m in $machines; do
        rom_dir "$m" || exit 2
        if [ -d "$roms" ]; then
            targets="$targets ${m}_check_machine"
            runs="$runs $m"
        else
            skipped="$skipped $m"
        fi
    done
    echo "== $s ($flags): building$(echo " $targets" | sed 's/ check_kit//; s/_check_machine//g') and check_kit"
    # shellcheck disable=SC2086
    cmake --build "$build" --target $targets > "$build/build.log" 2>&1 || {
        tail -30 "$build/build.log"
        echo "sanitize.sh: the $s build failed ($build/build.log)" >&2
        exit 1
    }
    mkdir -p "$logs"
    for name in check_kit $runs; do rm -f "$logs/$name.log" "$logs/$name.result"; done   # others' logs stay

    # check_kit alone first (it is quick), then the machines --jobs at a time
    sh "$0" --run-one "$logs" check_kit "$PWD/$build/shared/tests/check_kit"
    for m in $runs; do
        rom_dir "$m"
        printf '%s\0' --run-one "$logs" "$m" "$PWD/$build/$m/${m}_check_machine" "$roms" "=$args"
    done | xargs -0 -n 6 -P "$jobs" sh "$0"

    for name in check_kit $runs; do
        if [ ! -f "$logs/$name.result" ]; then
            printf '  %-4s %-10s FAIL  did not finish (%s)\n' "$s" "$name" "$logs/$name.log"
            failed=1
            continue
        fi
        read -r status reports secs first < "$logs/$name.result"
        if [ "$status" = 0 ] && [ "$reports" = 0 ]; then
            printf '  %-4s %-10s ok    %4ss\n' "$s" "$name" "$secs"
        else
            printf '  %-4s %-10s FAIL  %4ss  exit %s, %s report(s)%s\n' "$s" "$name" "$secs" "$status" "$reports" \
                "${first:+; first: $first}"
            failed=1
        fi
    done
    [ -z "$skipped" ] || echo "  $s: no ROMs for$skipped (set <ID>_ROMPATH or put them in the settings folder's roms/)"
    echo "  logs: $logs"
done
exit $failed
