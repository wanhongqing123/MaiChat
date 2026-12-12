#!/usr/bin/env python3
"""Build the pinned original in-process SDK; Android staging only, no tool execution.

Reuses Cargo and the ordinary Android CMake OpenSSL output. The optional module
path is another clean checkout of the same parent gitlink, never a second SDK.
"""
from pathlib import Path
import argparse
import hashlib
import json
import os
import platform
import re
import shutil
import struct
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[4]
APP = ROOT / "MaiChat/android/MaiChat/app"


def git(directory, *args):
    return subprocess.check_output(["git", "-C", str(directory), *args]).decode().strip()


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def elf(path, machine):
    with path.open("rb") as stream:
        header = stream.read(64)
        if header[:4] != b"\x7fELF" or header[5] != 1 or struct.unpack_from("<H", header, 18)[0] != machine:
            raise RuntimeError("Wrong Android native ELF architecture")
        wide = header[4] == 2
        offset = struct.unpack_from("<Q" if wide else "<I", header, 32 if wide else 28)[0]
        size, count = struct.unpack_from("<HH", header, 54 if wide else 42)
        if count < 1 or count > 128 or size < (56 if wide else 32):
            raise RuntimeError("Invalid Android ELF program headers")
        stream.seek(offset)
        table = stream.read(size * count)
        alignments = []
        for index in range(count):
            item = table[index * size:(index + 1) * size]
            if struct.unpack_from("<I", item)[0] != 1:
                continue
            file_offset, address = struct.unpack_from("<QQ" if wide else "<II", item, 8 if wide else 4)
            alignment = struct.unpack_from("<Q" if wide else "<I", item, 48 if wide else 28)[0]
            if alignment < 16384 or file_offset % alignment != address % alignment:
                raise RuntimeError("Codex library is not 16KB ELF aligned")
            alignments.append(alignment)
        if not alignments:
            raise RuntimeError("Codex library has no LOAD segments")
        return alignments


def openssl_build(abi, preferred, ndk, api, target_dir, target):
    base = APP / ".cxx/mobile-agent-adapter"
    candidates = sorted(base.glob(preferred + "/*/" + abi + "/CMakeCache.txt"))
    valid = []
    for cache in candidates:
        values = {}
        for line in cache.read_text(encoding="utf8", errors="replace").splitlines():
            if line and not line.startswith(("#", "//")) and ":" in line and "=" in line:
                key, value = line.split("=", 1)
                values[key.split(":")[0]] = value
        if values.get("CMAKE_HOME_DIRECTORY", "").replace("\\", "/") != (APP / "src/main/cpp").as_posix():
            continue
        if (values.get("CMAKE_ANDROID_ARCH_ABI") != abi
                or values.get("CMAKE_SYSTEM_VERSION") != str(api)
                or Path(values.get("CMAKE_ANDROID_NDK", "")).resolve() != ndk.resolve()):
            continue
        include = Path(values.get("OPENSSL_INCLUDE_DIR", ""))
        if not include.is_absolute():
            continue
        library = include.parent
        if (library / "libssl.a").is_file() and (library / "libcrypto.a").is_file():
            valid.append(library.resolve())
    # Cargo records the exact crypto input used by its last successful build.
    # Treat that only as a cache hint, validated against the normal CMake ABI /
    # NDK / API inputs above. A new CMake hash must not force another full SDK
    # rebuild merely because an equivalent existing crypto directory moved.
    outputs = sorted((target_dir / target / "release/build").glob("openssl-sys-*/output"),
                     key=lambda path: path.stat().st_mtime_ns, reverse=True)
    for output in outputs:
        for line in output.read_text(encoding="utf8", errors="replace").splitlines():
            prefix = "cargo:rustc-link-search=native="
            if line.startswith(prefix):
                previous = Path(line[len(prefix):]).resolve()
                if previous in valid:
                    return previous
    if valid:
        return valid[0]
    raise RuntimeError("Build the ordinary Android native target first; matching OpenSSL cache is missing")


def build(args, abi, module, pin, tools, toolchain):
    target, triple, machine = {
        "arm64-v8a": ("aarch64-linux-android", "aarch64-linux-android", 183),
        "armeabi-v7a": ("armv7-linux-androideabi", "armv7a-linux-androideabi", 40),
    }[abi]
    ssl = openssl_build(abi, args.variant, args.ndk, args.api, args.target_dir, target)
    headers = ROOT / "MaiAgent/third_party/openssl/include"
    inputs = {"moduleCommit": pin, "rustTree": git(module, "rev-parse", "HEAD:codex-rs"),
              "abi": abi, "api": args.api, "toolchain": toolchain,
              "ndkRevision": (args.ndk / "source.properties").read_text().strip(),
              "openssl": {name: digest(ssl / name) for name in ["libssl.a", "libcrypto.a"]},
              "opensslGeneratedHeaders": {str(p.relative_to(ssl / "include")): digest(p)
                                           for p in sorted((ssl / "include").rglob("*.h"))},
              "opensslPublicHeaders": {str(p.relative_to(headers)): digest(p)
                                       for p in sorted(headers.rglob("*.h"))},
              "linkPageSize": 16384, "profile": "release"}
    destination = args.output / abi
    destination.mkdir(parents=True, exist_ok=True)
    library = destination / "libcodex_maichat_agent.so"
    stamp = destination / "build-manifest.json"
    if stamp.is_file() and library.is_file():
        previous = json.loads(stamp.read_text(encoding="utf8"))
        if previous.get("inputs") == inputs and previous.get("sha256") == digest(library):
            elf(library, machine)
            print(json.dumps({"abi": abi, "cacheHit": True, "sha256": previous["sha256"]}), flush=True)
            return
    env = os.environ.copy()
    windows = platform.system() == "Windows"
    suffix = ".cmd" if windows else ""
    executable = ".exe" if windows else ""
    key = target.replace("-", "_")
    env["PATH"] = str(tools) + os.pathsep + env.get("PATH", "")
    env["CC_" + key] = str(tools / (triple + str(args.api) + "-clang" + suffix))
    env["CXX_" + key] = str(tools / (triple + str(args.api) + "-clang++" + suffix))
    env["AR_" + key] = str(tools / ("llvm-ar" + executable))
    env["RANLIB_" + key] = str(tools / ("llvm-ranlib" + executable))
    env["CARGO_TARGET_" + key.upper() + "_LINKER"] = env["CC_" + key]
    env[key.upper() + "_OPENSSL_LIB_DIR"] = str(ssl)
    env[key.upper() + "_OPENSSL_INCLUDE_DIR"] = str(ssl / "include")
    env[key.upper() + "_OPENSSL_STATIC"] = "1"
    header_path = str(headers)
    env["CFLAGS_" + key] = '-I"' + header_path + '"' if any(c.isspace() for c in header_path) else '-I' + header_path
    env.update(CARGO_TARGET_DIR=str(args.target_dir), CARGO_INCREMENTAL="0", ANDROID_NDK_HOME=str(args.ndk))
    command = [args.rustup, "run", toolchain, "cargo", "rustc", "--offline", "--locked", "--profile", "release",
               "--jobs", str(args.jobs), "--target", target, "-p", "codex-maichat-agent", "--lib", "--",
               "-C", "link-arg=-Wl,-z,max-page-size=16384", "-C", "link-arg=-Wl,-z,common-page-size=16384"]
    log = destination / ("build-" + str(time.time_ns()) + ".log")
    with log.open("wb") as stream:
        result = subprocess.run(command, cwd=module / "codex-rs", env=env, stdout=stream, stderr=subprocess.STDOUT)
    if result.returncode:
        raise RuntimeError("Original Codex target build failed; retained log: " + str(log))
    raw = args.target_dir / target / "release/libcodex_maichat_agent.so"
    elf(raw, machine)
    temporary = destination / "libcodex_maichat_agent.so.tmp"
    subprocess.run([str(tools / ("llvm-strip" + executable)), "--strip-unneeded", "-o", str(temporary), str(raw)], check=True)
    alignments = elf(temporary, machine)
    os.replace(temporary, library)
    stamp.write_bytes((json.dumps({"inputs": inputs, "opensslInputDirectory": str(ssl),
                                  "bytes": library.stat().st_size, "sha256": digest(library),
                                  "elfLoadAlignments": alignments, "rawSHA256": digest(raw), "log": str(log)}, indent=2) + "\n").encode())
    print(json.dumps({"abi": abi, "bytes": library.stat().st_size, "sha256": digest(library), "cacheHit": False}), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--module", type=Path, default=ROOT / "CodexAgent")
    parser.add_argument("--target-dir", type=Path, default=APP / ".cxx/codex-native")
    parser.add_argument("--ndk", type=Path)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--licenses", type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--licenses-only", action="store_true")
    mode.add_argument("--native-only", action="store_true")
    parser.add_argument("--variant", choices=["Debug", "RelWithDebInfo"], default="Debug")
    parser.add_argument("--api", type=int, default=26)
    parser.add_argument("--jobs", type=int, default=2)
    parser.add_argument("--abi", action="append", choices=["arm64-v8a", "armeabi-v7a"])
    parser.add_argument("--rustup", default=shutil.which("rustup"))
    args = parser.parse_args()
    if args.api < 26 or args.jobs < 1:
        raise RuntimeError("Pinned Rust/Android build prerequisites are missing")
    module = args.module.resolve()
    pin = git(ROOT, "rev-parse", "HEAD:CodexAgent")
    if git(module, "rev-parse", "HEAD") != pin or git(module, "diff", "--name-only", "HEAD"):
        raise RuntimeError("Codex sources must be a clean checkout of the exact parent gitlink")
    if not args.licenses_only:
        if args.ndk is None or args.output is None or not args.rustup:
            raise RuntimeError("Pinned Rust/Android build prerequisites are missing")
        args.ndk = args.ndk.resolve(); args.target_dir = args.target_dir.resolve()
        toolchain_file = next((p for p in [module / "codex-rs/rust-toolchain.toml", module / "rust-toolchain.toml"] if p.is_file()), None)
        if toolchain_file is None:
            raise RuntimeError("Pinned SDK toolchain manifest is missing")
        channel = re.search(r'channel\s*=\s*"([^"]+)"', toolchain_file.read_text())
        if channel is None:
            raise RuntimeError("Pinned SDK toolchain channel is missing")
        toolchain = channel.group(1)
        host = {"Windows": "windows-x86_64", "Darwin": "darwin-x86_64", "Linux": "linux-x86_64"}[platform.system()]
        tools = args.ndk / "toolchains/llvm/prebuilt" / host / "bin"
        for abi in args.abi or ["arm64-v8a", "armeabi-v7a"]:
            build(args, abi, module, pin, tools, toolchain)
    if args.native_only:
        return
    if args.licenses is None:
        raise RuntimeError("Codex license output is required")
    args.licenses.mkdir(parents=True, exist_ok=True)
    for source, name in [("LICENSE", "CODEX_LICENSE"), ("NOTICE", "CODEX_NOTICE"), ("MAI_CRATES.json", "CODEX_CRATES.json")]:
        shutil.copyfile(module / source, args.licenses / name)
    subprocess.run([sys.executable, str(ROOT / "MaiChat/desktop/cmake/WriteCodexNotices.py"), "--source", str(module),
                    "--output", str(args.licenses / "CODEX_THIRD_PARTY_NOTICES.txt")], check=True)


if __name__ == "__main__":
    main()
