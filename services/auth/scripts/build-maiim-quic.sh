#!/usr/bin/env bash
# Reuse the host's build of the repository OpenSSL sources. Never link the
# Node runtime's bundled libssl into the QUIC gateway.
set -euo pipefail
if [[ $# -lt 2 || $# -gt 3 || (${3:-} != "" && ${3:-} != --with-test-client) ]]; then
  echo "Usage: $0 <host-openssl-build> <output-directory> [--with-test-client]" >&2
  exit 2
fi
root=$(cd "$(dirname "$0")/../../.." && pwd)
ssl=$(cd "$1" && pwd)
out=$2
vendor="$root/MaiAgent/third_party"
cxx=${CXX:-c++}
mkdir -p "$out"
flags=(-std=c++17 -O2 -pthread "-I$ssl/include" "-I$vendor/openssl/include")
libs=("$ssl/libssl.a" "$ssl/libcrypto.a")
if [[ $(uname -s) == Linux ]]; then libs+=(-ldl); fi
"$cxx" "${flags[@]}" "$root/services/auth/maiim-quic-gateway.cpp" "${libs[@]}" -o "$out/maiim-quic-gateway"
if [[ ${3:-} == --with-test-client ]]; then
  sync="$root/MaiChat/SessionSync"
  "$cxx" "${flags[@]}" -DASIO_STANDALONE "-I$vendor/asio/asio/include" \
    "$sync/tests/MaiSessionProbeTest.cpp" "${libs[@]}" -o "$out/maiim-route-test"
  "$cxx" "${flags[@]}" -DMAICHAT_SESSION_SYNC_TEST -DASIO_STANDALONE -D_WEBSOCKETPP_CPP11_STRICT_ \
    "-I$sync" "-I$root/MaiAgent/include" "-I$vendor/websocketpp" "-I$vendor/asio/asio/include" \
    "$sync/../MaiIM/SessionClient.cpp" "$sync/tests/QuicSessionClient.cpp" \
    "${libs[@]}" -lcurl -lsqlite3 -o "$out/maiim-quic-client-test"
fi
