"""Run an ESP-IDF Python entry point after removing Git Bash's MSYSTEM marker."""
from __future__ import annotations

import os
import runpy
import sys

if len(sys.argv) < 2:
    raise SystemExit("usage: idf_no_msys.py <script.py> [args ...]")

script = os.path.abspath(sys.argv[1])
sys.argv = sys.argv[1:]
sys.path.insert(0, os.path.dirname(script))
os.environ.pop("MSYSTEM", None)
runpy.run_path(script, run_name="__main__")
