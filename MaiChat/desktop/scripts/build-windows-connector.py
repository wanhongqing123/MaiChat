"""Build the standalone Windows connector from an official OpenAI release.

The in-process engine uses its own checkout, Cargo graph and version.
"""
import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import tomllib
import zipfile

RELEASE = json.loads(Path(__file__).with_name("windows-connector-release.json").read_text(encoding="utf-8"))
VERSION = RELEASE["version"]
TAG = RELEASE["tag"]
TARGET = "x86_64-pc-windows-msvc"
# This tree still supports both Windows sandbox policies. Include their
# helpers as well as the code-mode host; never alter the sandbox settings.
BINS = ("codex", "codex-code-mode-host", "codex-command-runner",
        "codex-windows-sandbox-setup", "codex-exec-server")


def verify_archive(path):
    with path.open("rb") as stream:
        actual = hashlib.file_digest(stream, "sha256").hexdigest()
    if actual != RELEASE["archive_sha256"]:
        raise RuntimeError(f"Wrong Codex source archive for {TAG}: {actual}")
    with zipfile.ZipFile(path) as archive:
        if archive.comment != RELEASE["commit"].encode("ascii"):
            raise RuntimeError(f"Unexpected Codex commit in {TAG}")


def extract(cache, destination):
    # Verify even a cache hit, then unpack a clean source tree. Nothing
    # from an earlier custom build can supply a manifest or Cargo config.
    if (RELEASE["repository"] != "openai/codex" or TAG != f"rust-v{VERSION}"
            or VERSION == "0.0.0" or not re.fullmatch(r"[0-9]+[.][0-9]+[.][0-9]+", VERSION)):
        raise RuntimeError("Expected an official stable Codex release")
    archive = cache / f"{TAG}.zip"
    if not archive.exists():
        url = f"https://codeload.github.com/openai/codex/zip/refs/tags/{TAG}"
        with tempfile.TemporaryDirectory(dir=cache) as tmp:
            download = Path(tmp) / "source.zip"
            # Use the platform curl client for GitHub's large, chunked
            # response. Never trust a cached or partially transferred ZIP.
            curl = "curl.exe" if os.name == "nt" else "curl"
            subprocess.run([curl, "--disable", "--fail", "--location", "--silent", "--show-error",
                            "--proto", "=https", "--retry", "3", "--max-time", "300",
                            "--output", str(download), url], check=True)
            verify_archive(download)
            download.replace(archive)
    else:
        verify_archive(archive)
    with zipfile.ZipFile(archive) as files:
        files.extractall(destination)
    source = destination / f"codex-{TAG}"
    # The ZIP stores this symlink as text. Windows needs the license file.
    bubblewrap = source / "codex-rs/vendor/bubblewrap"
    shutil.copyfile(bubblewrap / "COPYING", bubblewrap / "LICENSE")
    return source


def prepare_workspace(workspace, cargo):
    with (workspace / "Cargo.toml").open("rb") as manifest:
        version = tomllib.load(manifest)["workspace"]["package"]["version"]
    if version != VERSION:
        raise RuntimeError(f"Codex workspace version {version} does not match {TAG}")

    # The upstream release workflow refreshes path packages after tagging.
    # Require the reviewed lockfile before compiling with --locked.
    subprocess.run([*cargo, "update", "--workspace"], cwd=workspace, check=True)
    lock = (workspace / "Cargo.lock").read_bytes().replace(b"\r\n", b"\n")
    if hashlib.sha256(lock).hexdigest() != RELEASE["workspace_lock_sha256"]:
        raise RuntimeError(f"Unexpected Cargo.lock after refreshing {TAG}")
    metadata = subprocess.check_output([*cargo, "metadata", "--locked", "--no-deps",
                                        "--offline", "--format-version", "1"], cwd=workspace)
    bins = {target["name"]: package["version"] for package in json.loads(metadata)["packages"]
            for target in package["targets"] if "bin" in target["kind"]}
    for name in BINS:
        if bins.get(name) != VERSION:
            raise RuntimeError(f"Expected {name} {VERSION}, found {bins.get(name)}")


def verify_version(executable):
    version = subprocess.check_output([str(executable), "--version"], cwd=executable.parent,
                                      text=True, timeout=30).strip()
    if version != f"codex-cli {VERSION}":
        raise RuntimeError(f"Expected codex-cli {VERSION}, got {version!r}")
    return version


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cache", required=True, type=Path)
    parser.add_argument("--rustup", default="rustup")
    parser.add_argument("--jobs", default="3")
    parser.add_argument("--check-source", action="store_true")
    args = parser.parse_args()
    cache = args.cache.resolve()
    cache.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(dir=cache) as tmp:
        build(args, cache, extract(cache, Path(tmp)))


def build(args, cache, source):
    workspace = source / "codex-rs"
    os.environ["CODEX_REPO_ROOT"] = str(source)
    sys.path.insert(0, str(source / "scripts"))
    from codex_package.targets import TARGET_SPECS
    from codex_package.v8 import resolve_codex_v8_cargo_env, resolved_v8_crate_version

    cargo = [args.rustup, "run", "1.99.1", "cargo"]
    spec = TARGET_SPECS[TARGET]
    prepare_workspace(workspace, cargo)
    print(f"OpenAI Codex {TAG} ({RELEASE['commit']}), {TARGET}, rusty_v8 {resolved_v8_crate_version()}")
    if args.check_source:
        return
    if os.name != "nt":
        raise RuntimeError("Run the Windows packaging build on a Windows x64 host")
    env = dict(os.environ, CARGO_TARGET_DIR=str(cache / "target" / TAG), CARGO_INCREMENTAL="0")
    env.update(resolve_codex_v8_cargo_env(spec, cache_root=cache / "v8"))
    command = [*cargo, "build", "--release", "--locked", "--target", TARGET, "--jobs", args.jobs]
    for name in BINS:
        command.extend(["--bin", name])
    subprocess.run(command, env=env, cwd=workspace, check=True)
    built = cache / "target" / TAG / TARGET / "release"
    output = cache / "dist"
    output.mkdir(exist_ok=True)
    hashes = {}
    for name in BINS:
        file = built / (name + ".exe")
        if file.stat().st_size == 0:
            raise RuntimeError(f"Empty connector executable: {file.name}")
        shutil.copyfile(file, output / file.name)
        with file.open("rb") as stream:
            hashes[file.name] = hashlib.file_digest(stream, "sha256").hexdigest()
    for name in ("LICENSE", "NOTICE"):
        shutil.copyfile(source / name, output / name)
    version = verify_version(output / "codex.exe")
    (output / "manifest.json").write_text(json.dumps({
        **RELEASE, "cli_version": version, "target": TARGET, "sha256": hashes
    }, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
