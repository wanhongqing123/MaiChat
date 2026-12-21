"""Stage the complete official OpenAI connector release without rebuilding it."""
import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import shutil
import subprocess
import tarfile
import tempfile


def release(platform):
    pin = Path(__file__).with_name(platform + "-connector-release.json")
    info = json.loads(pin.read_text(encoding="utf-8"))
    target = {"windows": "x86_64-pc-windows-msvc", "macos": "aarch64-apple-darwin"}[platform]
    if (info["repository"] != "openai/codex" or info["target"] != target or
            info["version"] == "0.0.0" or info["tag"] != "rust-v" + info["version"] or
            info["asset"] != f"codex-package-{target}.tar.gz"):
        raise RuntimeError(f"Expected a pinned OpenAI {target} release")
    return info


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def fetch(cache, info):
    """Only promote a complete, verified release to the reusable cache."""
    tag, asset = info["tag"], info["asset"]
    archive = cache / tag / asset
    if archive.is_file():
        if sha256(archive) != info["archive_sha256"]:
            raise RuntimeError(f"Corrupt Codex cache: {archive}")
        return archive
    archive.parent.mkdir(parents=True, exist_ok=True)
    url = f"https://github.com/openai/codex/releases/download/{tag}/{asset}"
    with tempfile.TemporaryDirectory(dir=cache) as tmp:
        download = Path(tmp) / asset
        curl = "curl.exe" if os.name == "nt" else "curl"
        # Large release downloads can be interrupted. Resume only within the
        # private staging directory, then verify the complete pinned archive.
        for attempt in range(5):
            try:
                subprocess.run([curl, "--disable", "--http1.1", "--fail", "--location",
                                "--silent", "--show-error", "--proto", "=https", "--proto-redir", "=https",
                                "--max-time", "900", "--continue-at", "-", "--output", str(download), url],
                               check=True)
                break
            except subprocess.CalledProcessError as error:
                if attempt == 4 or error.returncode not in (6, 7, 16, 18, 28, 33, 52, 56):
                    raise
                if error.returncode == 33:
                    download.unlink(missing_ok=True)
        if sha256(download) != info["archive_sha256"]:
            raise RuntimeError(f"Unexpected SHA-256 for {tag}/{asset}")
        download.replace(archive)
    return archive


def verify(folder, info):
    files = info["files"]
    mac = info["target"] == "aarch64-apple-darwin"
    suffix = "" if mac else ".exe"
    if folder.is_symlink() or any(path.is_symlink() for path in folder.rglob("*")):
        raise RuntimeError(f"Unexpected link in connector at {folder}")
    """Use the reviewed inventory, including all voice DLLs and notices."""
    paths = {p.relative_to(folder).as_posix() for p in folder.rglob("*") if not p.is_dir()}
    if paths != files.keys():
        raise RuntimeError(f"Codex file list differs: {sorted(paths ^ files.keys())}")
    for name, digest in files.items():
        path = folder / name
        if path.is_symlink() or not path.is_file() or sha256(path) != digest:
            raise RuntimeError(f"Codex file verification failed: {name}")
    manifest = json.loads((folder / "codex-package.json").read_text(encoding="utf-8"))
    expected = dict(layoutVersion=1, version=info["version"], target=info["target"], variant="codex",
                    entrypoint="bin/codex" + suffix, execServer="bin/codex-exec-server" + suffix,
                    resourcesDir="codex-resources", pathDir="codex-path")
    if any(manifest.get(k) != v for k, v in expected.items()):
        raise RuntimeError("Unexpected official Codex package layout or version")

    if mac:
        for name in ("bin/codex", "bin/codex-exec-server", "bin/codex-code-mode-host",
                     "codex-path/rg", "codex-resources/voice/bin/codex-voice-host"):
            if not os.access(folder / name, os.X_OK):
                raise RuntimeError(f"Missing executable permission for {name}")
            subprocess.run(["/usr/bin/codesign", "--verify", "--strict", "-R",
                            '=anchor apple generic and certificate leaf[subject.OU] = "2DC432GLL2"',
                            str(folder / name)], check=True)


def extract(archive, folder, info):
    files = info["files"]
    # Never unpack links, paths outside the inventory or duplicate entries.
    seen = set()
    with tarfile.open(archive, "r|gz") as package:
        for member in package:
            if member.isdir():
                continue
            name = member.name
            path = PurePosixPath(name)
            if (not member.isfile() or name not in files or name in seen or path.is_absolute()
                    or ".." in path.parts or "\\" in name or ":" in name):
                raise RuntimeError(f"Unexpected Codex archive entry: {name}")
            seen.add(name)
            target = folder / path
            target.parent.mkdir(parents=True, exist_ok=True)
            with package.extractfile(member) as source, target.open("xb") as stream:
                shutil.copyfileobj(source, stream)
            if info["target"] == "aarch64-apple-darwin":
                target.chmod(0o755 if member.mode & 0o111 else 0o644)
    verify(folder, info)


def stage(cache, output, info):
    files = info["files"]
    if output.is_symlink() or (output.exists() and not output.is_dir()):
        raise RuntimeError(f"Expected a dedicated connector directory at {output}")
    if output.exists():
        try:
            verify(output, info)
            return
        except RuntimeError:
            # Replace only known build outputs, including the previous flat
            # five-executable layout. Never discard unrelated files.
            legacy = {"codex.exe", "codex-code-mode-host.exe", "codex-command-runner.exe",
                      "codex-windows-sandbox-setup.exe", "codex-exec-server.exe",
                      "LICENSE", "NOTICE", "manifest.json"}
            known = files.keys() | (legacy if info["target"].endswith("-msvc") else set())
            parents = {parent.as_posix() for name in files for parent in PurePosixPath(name).parents}
            for path in output.rglob("*"):
                allowed = parents if path.is_dir() else known
                if path.is_symlink() or path.relative_to(output).as_posix() not in allowed:
                    raise
    archive = fetch(cache, info)
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        ready = Path(tmp) / "ready"
        previous = Path(tmp) / "previous"
        extract(archive, ready, info)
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
    parser.add_argument("--platform", choices=("windows", "macos"), required=True)
    parser.add_argument("--cache", type=Path)
    parser.add_argument("--verify-only", action="store_true")
    parser.add_argument("--output", type=Path, help="Dedicated connector output directory")
    args = parser.parse_args()
    info = release(args.platform)
    if args.verify_only:
        if not args.output:
            parser.error("--verify-only requires --output")
        output = args.output.absolute()
        verify(output, info)
    else:
        if not args.cache:
            parser.error("staging requires --cache")
        cache = args.cache.resolve()
        output = args.output.absolute() if args.output else cache / "dist"
        stage(cache, output, info)
    print(f"Verified official {info['tag']} {info['target']}: {len(info['files'])} files in {output}")


if __name__ == "__main__":
    main()
