#!/bin/bash
# 在 macOS 直接运行手机收件箱及生产分片合并器，不启动账号服务或 IM SDK。
set -euo pipefail
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
for source in ../../SessionIM/MaiStudioConversation.cpp ../../Conversation/MaiConversationWire.cpp; do
    xcrun clang++ -std=c++20 -c "$source" -o "$out/$(basename "$source").o"
done
xcrun swiftc -swift-version 6 -import-objc-header ../../SessionIM/MaiStudioConversation.h \
    MaiChat/IM/Studio{SessionFrame,Inbox}.swift scripts/test-studio-inbox.swift \
    "$out"/*.o -lc++ -o "$out/test"
"$out/test"
