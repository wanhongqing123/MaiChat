"""Export the exact header verified by release.py, independent of checkout line endings."""
import sys
from pathlib import Path

from release import public_header

output = Path(sys.argv[1])
output.parent.mkdir(parents=True, exist_ok=True)
output.write_bytes(public_header())
