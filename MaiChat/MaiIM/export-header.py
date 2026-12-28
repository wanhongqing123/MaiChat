"""Export the exact header verified by release.py, independent of checkout line endings."""
import sys
from pathlib import Path

from release import common_bytes, public_header

output = Path(sys.argv[1])
output.parent.mkdir(parents=True, exist_ok=True)
output.write_bytes(public_header())
if len(sys.argv) > 2:
    Path(sys.argv[2]).write_bytes(common_bytes('LICENSE.MaiChat'))
