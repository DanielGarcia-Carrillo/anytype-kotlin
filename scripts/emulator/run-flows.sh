#!/usr/bin/env bash
# Installs the debug app on the running emulator (-t: an ABI-injected build is marked test-only), runs Maestro flows, and collects
# screenshots, a UI dump, logcat and a JUnit report into $OUT for the workflow to upload.
# Usage: scripts/emulator/run-flows.sh <apk> <flow file or folder> [more flows...]
set -uo pipefail
apk=$1; shift
OUT=${OUT:-emulator-out}
mkdir -p "$OUT"

adb install -r -t "$apk" || { echo "::error::Install failed"; exit 1; }
adb logcat -c || true

status=0
maestro test --format junit --output "$OUT/report.xml" --test-output-dir "$OUT/maestro" "$@" || status=$?

# The last screen, for a look at where a flow stopped.
adb exec-out screencap -p > "$OUT/final-screen.png" || true
adb exec-out uiautomator dump /dev/tty > "$OUT/final-screen.xml" 2>/dev/null || true
adb logcat -d > "$OUT/logcat.txt" || true
find "$OUT" -name '*.png' -newer "$apk" -print | sort
exit $status
