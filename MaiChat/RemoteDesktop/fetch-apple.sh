#!/bin/bash
# Both Apple targets use the same Google WebRTC build and license.
set -euo pipefail
version=159.0.0
sha=34c3be7fbb40818e1f56215d58998811771692c8324d4583a1237ecc6fbaffa7
root="$(cd "$(dirname "$0")"/../.. && pwd)/.cache/webrtc"
out="$root/$version"
if [[ -f "$out/.verified" && "$(cat "$out/.verified")" = "$sha" &&
      -f "$out/WebRTC.xcframework/Info.plist" ]]; then exit 0; fi
mkdir -p "$root"
stage=$(mktemp -d "$root/stage.XXXXXXXX")
trap 'rm -rf "$stage"' EXIT
cd "$stage"
if [[ $# -gt 0 ]]; then
    cp "$1" rtc.zip
else
    curl --proto '=https' --proto-redir '=https' --retry 2 --fail --location \
        "https://github.com/stasel/WebRTC/releases/download/$version/WebRTC-M159.xcframework.zip" -o rtc.zip
fi
echo "$sha  rtc.zip" | shasum -a 256 -c -
/usr/bin/ditto -x -k rtc.zip unpack
test -f unpack/WebRTC.xcframework/LICENSE
test -f unpack/WebRTC.xcframework/macos-x86_64_arm64/WebRTC.framework/WebRTC
test -f unpack/WebRTC.xcframework/ios-arm64/WebRTC.framework/WebRTC
echo "$sha" > unpack/.verified
[[ ! -e "$out" ]] || { echo 'Unexpected WebRTC cache directory' >&2;exit 1; }
mv unpack "$out"
