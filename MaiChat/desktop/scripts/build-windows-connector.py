"""Stage the complete official OpenAI Windows release without rebuilding it."""
import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import shutil
import subprocess
import tarfile
import tempfile

RELEASE = json.loads(Path(__file__).with_name("windows-connector-release.json").read_text(encoding="utf-8"))
TARGET = "x86_64-pc-windows-msvc"
VERSION = RELEASE["version"]
ASSET = f"codex-package-{TARGET}.tar.gz"
TAG = f"rust-v{VERSION}"
FILES = RELEASE["files"]


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def fetch(cache):
    """Only promote a complete, verified release to the reusable cache."""
    archive = cache / TAG / ASSET
    if archive.is_file():
        if sha256(archive) != RELEASE["archive_sha256"]:
            raise RuntimeError(f"Corrupt Codex cache: {archive}")
        return archive
    archive.parent.mkdir(parents=True, exist_ok=True)
    url = f"https://github.com/openai/codex/releases/download/{TAG}/{ASSET}"
    with tempfile.TemporaryDirectory(dir=cache) as tmp:
        download = Path(tmp) / ASSET
        curl = "curl.exe" if os.name == "nt" else "curl"
        subprocess.run([curl, "--disable", "--fail", "--location", "--silent", "--show-error",
                        "--proto", "=https", "--retry", "3", "--max-time", "900",
                        "--output", str(download), url], check=True)
        if sha256(download) != RELEASE["archive_sha256"]:
            raise RuntimeError(f"Unexpected SHA-256 for {TAG}/{ASSET}")
        download.replace(archive)
    return archive


def verify(folder):
    """Use the reviewed inventory, including all voice DLLs and notices."""
    paths = {p.relative_to(folder).as_posix() for p in folder.rglob("*") if not p.is_dir()}
    if paths != FILES.keys():
        raise RuntimeError(f"Codex file list differs: {sorted(paths ^ FILES.keys())}")
    for name, digest in FILES.items():
        path = folder / name
        if path.is_symlink() or not path.is_file() or sha256(path) != digest:
            raise RuntimeError(f"Codex file verification failed: {name}")
    manifest = json.loads((folder / "codex-package.json").read_text(encoding="utf-8"))
    expected = dict(layoutVersion=1, version=VERSION, target=TARGET, variant="codex",
                    entrypoint="bin/codex.exe", execServer="bin/codex-exec-server.exe",
                    resourcesDir="codex-resources", pathDir="codex-path")
    if any(manifest.get(k) != v for k, v in expected.items()):
        raise RuntimeError("Unexpected official Codex package layout or version")


def extract(archive, folder):
    # Never unpack links, paths outside the inventory or duplicate entries.
    seen = set()
    with tarfile.open(archive, "r|gz") as package:
        for member in package:
            if member.isdir():
                continue
            name = member.name
            path = PurePosixPath(name)
            if (not member.isfile() or name not in FILES or name in seen or path.is_absolute()
                    or ".." in path.parts or "\\" in name or ":" in name):
                raise RuntimeError(f"Unexpected Codex archive entry: {name}")
            seen.add(name)
            target = folder / path
            target.parent.mkdir(parents=True, exist_ok=True)
            with package.extractfile(member) as source, target.open("xb") as stream:
                shutil.copyfileobj(source, stream)
    verify(folder)


def stage(cache, output):
    if (RELEASE["repository"] != "openai/codex" or RELEASE["tag"] != TAG or
            RELEASE["target"] != TARGET or RELEASE["asset"] != ASSET or VERSION == "0.0.0"):
        raise RuntimeError("Expected a pinned OpenAI Windows x64 Codex release")
    if output.is_symlink() or (output.exists() and not output.is_dir()):
        raise RuntimeError(f"Expected a dedicated connector directory at {output}")
    if output.exists():
        try:
            verify(output)
            return
        except RuntimeError:
            # Replace only known build outputs, including the previous flat
            # five-executable layout. Never discard unrelated files.
            legacy = {"codex.exe", "codex-code-mode-host.exe", "codex-command-runner.exe",
                      "codex-windows-sandbox-setup.exe", "codex-exec-server.exe",
                      "LICENSE", "NOTICE", "manifest.json"}
            known = FILES.keys() | legacy
            parents = {parent.as_posix() for name in FILES for parent in PurePosixPath(name).parents}
            for path in output.rglob("*"):
                allowed = parents if path.is_dir() else known
                if path.is_symlink() or path.relative_to(output).as_posix() not in allowed:
                    raise
    archive = fetch(cache)
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        ready = Path(tmp) / "ready"
        previous = Path(tmp) / "previous"
        extract(archive, ready)
        if output.exists():
            output.rename(previous)
        try:
            ready.rename(output)
        except OSError:
            if previous.exists():
                previous.rename(output)
            raise


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cache", type=Path, required=True)
    parser.add_argument("--output", type=Path, help="Dedicated connector output directory")
    args = parser.parse_args()
    cache = args.cache.resolve()
    output = args.output.absolute() if args.output else cache / "dist"
    stage(cache, output)
    print(f"Verified official {TAG} {TARGET}: {len(FILES)} files in {output}")


if __name__ == "__main__":
    main()
