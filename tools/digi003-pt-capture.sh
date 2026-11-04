#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu
base=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
if ! command -v clang >/dev/null 2>&1; then
    echo "Apple command-line compiler required. Install compatible Xcode tools first." >&2
    exit 1
fi
scratch=$(mktemp -d "${TMPDIR:-/tmp}/digi003-pt-capture.XXXXXX")
trap 'rm -f "$scratch/capture"; rmdir "$scratch"' EXIT
clang -std=c99 -Wall -Wextra -Werror -Wno-deprecated-declarations \
    "$base/digi003-pt-capture.c" -framework CoreMIDI -framework CoreFoundation \
    -o "$scratch/capture"
"$scratch/capture" "$@"
