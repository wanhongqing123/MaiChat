#!/bin/bash
# The two Apple platforms share the WebRTC gitlink and use separate GN outputs.
set -euo pipefail
cd "$(dirname "$0")"
if [[ $# == 0 ]]; then set -- macos ios; fi
for target in "$@"; do
    case "$target" in
        ios|macos) python3 webrtc/build.py build "$target" ;;
        *) echo "Usage: fetch-apple.sh [macos] [ios]" >&2; exit 2 ;;
    esac
done
