"""Build the Windows connector from the full CLI tree in CodexAgent history.

This is a separate Cargo workspace and output directory. The embedded
maichat-agent library stays on its own trimmed, offline dependency graph.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile

REVISION = "ae5b4edbadaf62760a69d7a829eff2d15cae958e"
TARGET = "x86_64-pc-windows-msvc"
# This tree still supports both Windows sandbox policies. Include their
# helpers as well as the code-mode host; never alter the sandbox settings.
BINS = ("codex", "codex-code-mode-host", "codex-command-runner",
        "codex-windows-sandbox-setup", "codex-exec-server")


def extract(repo, cache):
    source = cache / REVISION
    if not source.exists():
        # git archive reads the exact commit without checking out a different
        # branch or changing the native agent's working tree.
        with tempfile.TemporaryDirectory(dir=cache) as tmp:
            archive = Path(tmp) / "source.zip"
            subprocess.run(["git", "-C", str(repo), "archive", "--format=zip",
                            "--output", str(archive), REVISION], check=True)
            tree = Path(tmp) / "src"
            with zipfile.ZipFile(archive) as files:
                files.extractall(tree)
            # ZIP exports this upstream symlink as a plain text file on Windows.
            bubblewrap = tree / "codex-rs/vendor/bubblewrap"
            shutil.copyfile(bubblewrap / "COPYING", bubblewrap / "LICENSE")
            tree.rename(source)
    return source


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cache", required=True, type=Path)
    parser.add_argument("--rustup", default="rustup")
    parser.add_argument("--jobs", default="3")
    parser.add_argument("--check-source", action="store_true")
    args = parser.parse_args()
    cache = args.cache.resolve()
    cache.mkdir(exist_ok=True, parents=True)
    repo = Path(__file__).resolve().parents[3] / "CodexAgent"
    source = extract(repo, cache)
    workspace = source / "codex-rs"
    os.environ["CODEX_REPO_ROOT"] = str(source)
    sys.path.insert(0, str(source / "scripts"))
    from codex_package.targets import TARGET_SPECS
    from codex_package.v8 import resolve_codex_v8_cargo_env, resolved_v8_crate_version

    cargo = [args.rustup, "run", "1.99.1", "cargo"]
    spec = TARGET_SPECS[TARGET]
    metadata = subprocess.check_output([*cargo, "metadata", "--locked", "--no-deps",
                                        "--offline", "--format-version", "1"], cwd=workspace)
    bins = {target["name"] for package in json.loads(metadata)["packages"]
            for target in package["targets"] if "bin" in target["kind"]}
    if set(BINS) - bins:
        raise RuntimeError(f"Missing Cargo binaries: {sorted(set(BINS) - bins)}")
    print(f"Codex connector {REVISION}, {TARGET}, rusty_v8 {resolved_v8_crate_version()}")
    if args.check_source:
        return
    if os.name != "nt":
        raise RuntimeError("Run the Windows packaging build on a Windows x64 host")
    env = dict(os.environ, CARGO_TARGET_DIR=str(cache / "target"), CARGO_INCREMENTAL="0")
    env.update(resolve_codex_v8_cargo_env(spec, cache_root=cache / "v8"))
    command = [*cargo, "build", "--release", "--locked", "--target", TARGET, "--jobs", args.jobs]
    for name in BINS:
        command.extend(["--bin", name])
    subprocess.run(command, env=env, cwd=workspace, check=True)
    built = cache / "target" / TARGET / "release"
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
    version = subprocess.check_output([str(output / "codex.exe"), "--version"], cwd=output,
                                      text=True, timeout=30).strip()
    if not version:
        raise RuntimeError("Packaged connector did not report a version")
    (output / "manifest.json").write_text(json.dumps({
        "commit": REVISION, "version": version, "target": TARGET, "sha256": hashes
    }, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
