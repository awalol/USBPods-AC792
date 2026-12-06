"""Invalidate objects when switching between the SDK's UAC1/UAC2 builds."""
from pathlib import Path
import sys

path = Path(".uac-config")
value = sys.argv[1] + "\n"
if not path.exists() or path.read_text() != value:
    path.write_text(value)
