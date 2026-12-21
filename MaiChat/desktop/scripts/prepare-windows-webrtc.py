"""Prepare Google WebRTC M161 and its matched libc++ headers for clang-cl x64."""
import hashlib
from pathlib import Path
import shutil
import sys
import tarfile
import urllib.request
import zipfile


def verified(directory, name, url, digest):
    path = directory / name
    if not path.exists():
        partial = path.with_suffix(".partial")
        with urllib.request.urlopen(url, timeout=120) as stream, partial.open("wb") as output:
            shutil.copyfileobj(stream, output)
        partial.replace(path)
    with path.open("rb") as data:
        if hashlib.file_digest(data, "sha256").hexdigest() != digest:
            raise ValueError(f"Unexpected SDK archive: {name}")
    return path


def prepare(directory):
    directory.mkdir(parents=True, exist_ok=True)
    archive = verified(directory, "webrtc.windows_x86_64.zip",
        "https://github.com/shiguredo-webrtc-build/webrtc-build/releases/download/"
        "m161.8219.0.0/webrtc.windows_x86_64.zip",
        "213324fe085b06c3a278d427a16a8e86ce5374924fc137f80753d054f191ed8e")
    headers = verified(directory, "libcxx.tgz",
        "https://chromium.googlesource.com/external/github.com/llvm/llvm-project/libcxx/"
        "+archive/9eef546d253af069690a233e59cb7951cbd1a181/include.tar.gz",
        "4f022efca5d2f96eff7324ef065282f3f6d667d2fc104473823f0ab434a09c52")
    with zipfile.ZipFile(archive) as sdk:
        for name in sdk.namelist():
            if name.startswith("webrtc/include/") or name in (
                    "webrtc/lib/webrtc.lib", "webrtc/NOTICE", "webrtc/VERSIONS"):
                sdk.extract(name, directory)
    cxx = directory / "cxx"
    with tarfile.open(headers) as src:
        src.extractall(cxx, filter="data")
    # The archive contains the libc++ binary, but omits extensionless headers.
    # Match its Chromium ABI namespace, Win32 thread backend and hardening.
    (cxx / "__config_site").write_text("""#pragma once
#define _LIBCPP_ABI_VERSION 2
#define _LIBCPP_ABI_NAMESPACE __Cr
#define _LIBCPP_ABI_NAMESPACE_LEN 4
#define _LIBCPP_ABI_FORCE_ITANIUM 0
#define _LIBCPP_ABI_FORCE_MICROSOFT 0
#define _LIBCPP_HAS_THREADS 1
#define _LIBCPP_HAS_MONOTONIC_CLOCK 1
#define _LIBCPP_HAS_MUSL_LIBC 0
#define _LIBCPP_HAS_THREAD_API_PTHREAD 0
#define _LIBCPP_HAS_THREAD_API_EXTERNAL 0
#define _LIBCPP_HAS_THREAD_API_WIN32 1
#define _LIBCPP_HAS_THREAD_API_C11 0
#define _LIBCPP_DISABLE_VISIBILITY_ANNOTATIONS
#define _LIBCPP_HAS_VENDOR_AVAILABILITY_ANNOTATIONS 0
#define _LIBCPP_HAS_FILESYSTEM 1
#define _LIBCPP_HAS_RANDOM_DEVICE 1
#define _LIBCPP_HAS_LOCALIZATION 1
#define _LIBCPP_HAS_UNICODE 1
#define _LIBCPP_HAS_WIDE_CHARACTERS 1
#define _LIBCPP_HAS_TIME_ZONE_DATABASE 0
#define _LIBCPP_INSTRUMENTED_WITH_ASAN 0
#define _LIBCPP_HARDENING_MODE_DEFAULT _LIBCPP_HARDENING_MODE_EXTENSIVE
#define _LIBCPP_ASSERTION_SEMANTIC_DEFAULT _LIBCPP_ASSERTION_SEMANTIC_HARDENING_DEPENDENT
#define _LIBCPP_LIBC_PICOLIBC 0
#define _LIBCPP_LIBC_NEWLIB 0
#define _LIBCPP_LIBC_LLVM_LIBC 0
""", encoding="ascii")
    (cxx / "__assertion_handler").write_text(
        "#define _LIBCPP_ASSERTION_HANDLER(msg) __builtin_trap()\n", encoding="ascii")


if __name__ == "__main__":
    prepare(Path(sys.argv[1]) if len(sys.argv) > 1 else
            Path(__file__).resolve().parents[3] / ".cache/webrtc/m161")
