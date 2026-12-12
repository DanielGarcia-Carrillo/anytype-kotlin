#!/usr/bin/env bash
# Builds and runs the host test of the x86_64 SIGSYS emulation (needs x86_64 Linux and a C compiler).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
${CC:-cc} -std=c11 -Wall -Wextra -Werror -O1 \
	"$here/sigsys_emulation_test.c" "$here/../../main/cpp/sigsys_emulation.c" \
	-o "$out/sigsys_emulation_test"
"$out/sigsys_emulation_test"
