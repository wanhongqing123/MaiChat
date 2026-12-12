#!/bin/bash
set -euo pipefail
repo_dir="$(cd "$PROJECT_DIR/../../.." && pwd)"
case "$PLATFORM_NAME" in
  iphoneos) codex_target="aarch64-apple-ios" ;;
  iphonesimulator) codex_target="aarch64-apple-ios-sim" ;;
  *) echo "Unsupported Codex Apple platform: $PLATFORM_NAME" >&2; exit 1 ;;
esac
if [[ "${ARCHS:-arm64}" != arm64 ]]; then
  echo "This Codex mobile build requires the actual arm64 product/simulator target." >&2
  exit 1
fi
export CARGO_TARGET_DIR="${MAICHAT_CODEX_CARGO_TARGET_DIR:-$repo_dir/.cache/codex-mobile-rust}"
export CARGO_INCREMENTAL=0
export IPHONEOS_DEPLOYMENT_TARGET="${IPHONEOS_DEPLOYMENT_TARGET:-16.0}"
rustup="${MAICHAT_RUSTUP:-$HOME/.cargo/bin/rustup}"
cd "$repo_dir/CodexAgent/codex-rs"
"$rustup" run 1.99.1 cargo build --offline --locked --release --jobs 3 \
  --target "$codex_target" -p codex-maichat-agent --lib
source_library="$CARGO_TARGET_DIR/$codex_target/release/libcodex_maichat_agent.dylib"
target_library="$TARGET_BUILD_DIR/$FRAMEWORKS_FOLDER_PATH/libcodex_maichat_agent.dylib"
mkdir -p "$(dirname "$target_library")"
cp "$source_library" "$target_library"
install_name_tool -id '@rpath/libcodex_maichat_agent.dylib' "$target_library"
if [[ "${CODE_SIGNING_ALLOWED:-YES}" != NO && -n "${EXPANDED_CODE_SIGN_IDENTITY:-}" ]]; then
  codesign --force --sign "$EXPANDED_CODE_SIGN_IDENTITY" "$target_library"
else
  codesign --force --sign - "$target_library"
fi
notices="$TARGET_BUILD_DIR/$UNLOCALIZED_RESOURCES_FOLDER_PATH/ThirdPartyLicenses"
mkdir -p "$notices"
cp "$repo_dir/CodexAgent/LICENSE" "$notices/CODEX_LICENSE"
cp "$repo_dir/CodexAgent/NOTICE" "$notices/CODEX_NOTICE"
cp "$repo_dir/CodexAgent/MAI_CRATES.json" "$notices/CODEX_CRATES.json"
"${MAICHAT_PYTHON:-/usr/bin/python3}" "$repo_dir/MaiChat/desktop/cmake/WriteCodexNotices.py" \
  --source "$repo_dir/CodexAgent" --output "$notices/CODEX_THIRD_PARTY_NOTICES.txt"
