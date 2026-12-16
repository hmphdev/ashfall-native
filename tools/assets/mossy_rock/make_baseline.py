#!/usr/bin/env python3
"""Keep all six original meshes/UVs/materials; rename only the scatter family for A/B."""
import sys
sys.dont_write_bytecode = True
from pathlib import Path
from build import records, clone_meshes
if __name__ == '__main__':
    dest = Path(sys.argv[1]); assert not dest.exists()
    clone_meshes(dest, records(), baseline=True)
