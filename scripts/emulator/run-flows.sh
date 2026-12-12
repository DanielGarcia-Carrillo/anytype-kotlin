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
# Right after boot, system apps (Pixel Launcher, System UI) can stop responding on a
# 2-core runner, and their "isn't responding" dialog covers the app under test.
adb shell settings put global hide_error_dialogs 1 || true

status=0
maestro test --format junit --output "$OUT/report.xml" --test-output-dir "$OUT/maestro" "$@" || status=$?

adb exec-out screencap -p > "$OUT/final-screen.png" || true
adb shell uiautomator dump /sdcard/final-screen.xml >/dev/null 2>&1 && adb pull /sdcard/final-screen.xml "$OUT/" >/dev/null || true
adb logcat -d > "$OUT/logcat.txt" || true

echo "::group::Text on the last screen"
grep -o 'text="[^"]\+"' "$OUT/final-screen.xml" 2>/dev/null || true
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
