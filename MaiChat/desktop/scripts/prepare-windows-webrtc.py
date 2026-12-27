"""Compatibility entry point for the Windows x64 source build."""
from pathlib import Path
import subprocess
import sys

if __name__ == "__main__":
    driver = Path(__file__).resolve().parents[2] / "RemoteDesktop/webrtc/build.py"
    sys.exit(subprocess.call([sys.executable, str(driver), "build", "windows", *sys.argv[1:]]))
