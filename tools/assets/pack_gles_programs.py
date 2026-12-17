#!/usr/bin/env python3
r"""Pack a known Redmi Note 8 (Adreno 610, V@0502.0) Balanced gles-programs directory.

To refresh on that driver: use the updated headless with the shipping woodland
flags, and a test copy of the updated unpacked assets WITHOUT the old program
pack (pack hits are not written to the local cache). In a fresh device shell:
  prime=$(mktemp -d /data/local/tmp/ash-prime.XXXXXX)
  ASH_CACHE_DIR="$prime" ASH_ASSETS=/path/to/test-assets ASH_EGL_DEFAULT=1 \
    ASH_SAMPLES=0 ASH_SHOTS= /path/to/headless "$prime" 1280 720 1
Pull only "$prime/gles-programs", then run from the repo root:
  python3 tools/assets/pack_gles_programs.py /path/to/gles-programs \
      app/src/main/assets/gles-programs-e7f62ed6845acd7a.pak
AGPB has a combined driver+source key, not a separate device ID. Do not mix
captures. Update SLOTS if the renderer adds or removes normal program roles.
"""
import argparse
import os
from pathlib import Path
import stat
import struct

# Little-endian AGPB v1 from ProgramCache::store. AGPK v1 has a fixed header
# (magic, version, driver, count, total bytes), then entries sorted by key
# (key, checksum, payload offset, GL format, payload bytes), then 8-aligned data.
RECORD = struct.Struct('<4sIQQII')
HEADER = struct.Struct('<4sIQII')
ENTRY = struct.Struct('<QQQII')
DRIVER = 0xe7f62ed6845acd7a
ADRENO_FORMAT = 0x8740
MAX_PROGRAM = 2 << 20
MAX_PACK = 4 << 20
MAX_ENTRIES = 64
SLOTS = [f'lit-{i}' for i in range(13)] + (
    'combat-mark glow line particle post post-fxaa shadow shadow-cut sky sword '
    'up-linear up-sgsr water').split()


def checksum(key, fmt, data):
    h = key
    for b in struct.pack('<I', fmt) + data:
        h = ((h ^ b) * 1099511628211) & 0xffffffffffffffff
    return h


def read_record(path):
    # Never follow a slot symlink or block on a FIFO. Do not enumerate the cache.
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    with os.fdopen(fd, 'rb') as f:
        st = os.fstat(fd)
        if not stat.S_ISREG(st.st_mode) or not RECORD.size < st.st_size <= RECORD.size + MAX_PROGRAM:
            raise ValueError(f'{path}: not a bounded AGPB file')
        magic, version, key, check, fmt, size = RECORD.unpack(f.read(RECORD.size))
        if (magic, version, fmt) != (b'AGPB', 1, ADRENO_FORMAT) or size != st.st_size - RECORD.size:
            raise ValueError(f'{path}: invalid AGPB header')
        data = f.read(size)
        if len(data) != size or f.read(1) or checksum(key, fmt, data) != check:
            raise ValueError(f'{path}: truncated or corrupt program')
    return key, check, fmt, data


def pack(directory):
    if not 0 < len(SLOTS) <= MAX_ENTRIES:
        raise ValueError('invalid slot count')
    start = HEADER.size + ENTRY.size * len(SLOTS)
    records = {}
    total = start
    for slot in SLOTS:
        key, check, fmt, data = read_record(directory / slot)
        if key in records:
            raise ValueError(f'{slot}: duplicate key')
        total += len(data)
        if total > MAX_PACK:
            raise ValueError('pack too large')
        records[key] = (check, fmt, data)

    index, payload = bytearray(), bytearray()
    for key, (check, fmt, data) in sorted(records.items()):
        payload.extend(bytes(-(start + len(payload)) % 8))
        index.extend(ENTRY.pack(key, check, start + len(payload), fmt, len(data)))
        payload.extend(data)
    size = start + len(payload)
    if size > MAX_PACK:
        raise ValueError('pack too large')
    return HEADER.pack(b'AGPK', 1, DRIVER, len(records), size) + index + payload


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('primed_dir', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    try:
        args.output.write_bytes(pack(args.primed_dir))
    except (OSError, ValueError, struct.error) as e:
        parser.exit(1, f'{parser.prog}: {e}\n')
