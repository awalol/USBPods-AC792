"""Invalidate SDK objects when switching USB or codec build options."""
from pathlib import Path
import sys

path = Path(".uac-config")
value = " ".join(sys.argv[1:]) + "\n"
if not path.exists() or path.read_text() != value:
    path.write_text(value)
