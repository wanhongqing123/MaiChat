"""Retain the pre-existing Windows build command for external release jobs."""
from pathlib import Path
import runpy
import sys

if __name__ == "__main__":
    sys.argv[1:1] = ["--platform", "windows"]
    runpy.run_path(str(Path(__file__).with_name("stage-codex-connector.py")), run_name="__main__")
