#!/usr/bin/env bash
# Installs the debug app on the running emulator, runs Maestro flows, and collects
# screenshots, a UI dump, logcat and a JUnit report into $OUT for the workflow to upload.
# The job log also gets the text of the last screen, app errors, and every screenshot as
# base64, for readers that can reach the job log but not the artifact storage.
# Usage: scripts/emulator/run-flows.sh <apk> <flow file or folder> [more flows...]
set -uo pipefail
apk=$1; shift
OUT=${OUT:-emulator-out}
mkdir -p "$OUT"

# -t: an APK built with an injected ABI is marked test-only.
adb install -r -t "$apk" || { echo "::error::Install failed"; exit 1; }
adb logcat -c || true

# PROBE: trace file syscalls of the app process to find why objects.db can't open on x86_64.
adb root >/dev/null 2>&1; sleep 3; adb wait-for-device
adb shell 'which strace; getprop ro.build.type; getprop ro.product.cpu.abilist; uname -a'
adb shell 'nohup sh -c "while ! pid=\$(pidof io.anytype.app.dev); do sleep 0.2; done; strace -f -tt -s 200 -o /data/local/tmp/st.txt -p \$pid" >/data/local/tmp/strace.log 2>&1 &'

status=0
maestro test --format junit --output "$OUT/report.xml" --test-output-dir "$OUT/maestro" "$@" || status=$?

adb exec-out screencap -p > "$OUT/final-screen.png" || true
adb shell uiautomator dump /sdcard/final-screen.xml >/dev/null 2>&1 && adb pull /sdcard/final-screen.xml "$OUT/" >/dev/null || true
adb logcat -d > "$OUT/logcat.txt" || true

echo "::group::Text on the last screen"
grep -o 'text="[^"]\+"' "$OUT/final-screen.xml" 2>/dev/null || true
echo "::endgroup::"
echo "::group::PROBE strace"
adb shell cat /data/local/tmp/strace.log
adb shell "grep -nE 'objectstore|objects.db|ENOSYS|EPERM|EACCES|EINVAL|SIGSYS|statx' /data/local/tmp/st.txt | grep -v 'EAGAIN' | head -300"
adb shell "grep -n 'objectstore' -A3 /data/local/tmp/st.txt | head -200"
echo "::endgroup::"
echo "::group::PROBE files and avc"
adb shell "ls -laZR /data/data/io.anytype.app.dev/files | head -80"
grep -iE "avc.*anytype|SignalHandler" "$OUT/logcat.txt" | head -50
echo "::endgroup::"
echo "::group::App errors in logcat"
grep -E ' E (AndroidRuntime|GoLog|Onboarding)|FATAL' "$OUT/logcat.txt" | tail -n 80 || true
echo "::endgroup::"
find "$OUT" -name '*.png' -print0 | sort -z | while IFS= read -r -d '' png; do
	echo "::group::screenshot ${png#"$OUT"/}"
	base64 -w0 "$png"; echo
	echo "::endgroup::"
done
exit $status
