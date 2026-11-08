#!/usr/bin/env python3
"""Merge new meshes / texture layers into Ashfall's world paks without a full rebuild.

Writes NEW files in --out-dir; never touches the inputs.

Formats are copied from the code, not guessed:

textures.pak -- common.write_texture_pak():
    header  = struct.pack("<4sIII", b"ASHT", 1, LAYER_SIZE, levels)
    entry   = u8 name-length + name, u32 flags, u32 reserved,
              u32 albedo offset, u32 albedo length, u32 normal offset, u32 normal length
    flags   = bit0 cutout, bit1 has-normal; reserved = total layer count (loader ignores it)
    blobs   = per layer, concatenated ETC2 RGBA8 mip chain then EAC RG11 mip chain.
              Offsets are absolute file offsets and alen/nlen are byte lengths.

textures.pak -- TexturePak::load() in engine/assets.cpp:
    "the header doesn't store the layer count up front: entries run until the first data offset"
    while (r.ok && (uint32_t)(r.p - blob.data()) < firstData) { ... firstData = min(firstData, ao); }

meshes.pak -- common.write_mesh_pak():
    header  = struct.pack("<4sIII", b"ASHM", 1, len(meshes), len(names))
    string table = u8 length + name, for every texture layer name used by any mesh
    mesh    = u8 name-length + name, struct.pack("<II6f", nv, ni, bbox lo, bbox hi),
              nv * 32-byte VERTEX, ni little-endian u32 indices
    Vertex.layer is a u8 index into the pak string table.

The texture merge never loads the 106 MB blobs: it parses the header, builds the new
directory (every offset changes) and stream-copies each old albedo/normal range in 4 MB
chunks. New layers (common.Layer) are the only blobs compressed in memory.
"""
import argparse
import hashlib
import os
import struct
import sys

import numpy as np

import common

COPY_CHUNK = 4 * 1024 * 1024


# ---------------------------------------------------------------- helpers

def _guard_distinct(in_path, out_path):
    """Refuse to write the output over its input (including symlinks/hard links)."""
    if os.path.realpath(in_path) == os.path.realpath(out_path):
        raise SystemExit(f"refusing to overwrite input pak: {out_path}")
    if os.path.exists(in_path) and os.path.exists(out_path) and os.path.samefile(in_path, out_path):
        raise SystemExit(f"refusing to overwrite input pak (same file): {out_path}")


def _copy_range(src, dst, offset, length):
    """Stream-copy [offset, offset+length) from an open source file to an open dest file."""
    src.seek(offset)
    left = length
    while left:
        chunk = src.read(min(COPY_CHUNK, left))
        if not chunk:
            raise EOFError(f"unexpected EOF at {src.tell()} (wanted {left} more bytes)")
        dst.write(chunk)
        left -= len(chunk)


def _hash_range(f, offset, length):
    f.seek(offset)
    h = hashlib.sha256()
    left = length
    while left:
        chunk = f.read(min(COPY_CHUNK, left))
        if not chunk:
            raise EOFError(f"unexpected EOF at {f.tell()} while hashing")
        h.update(chunk)
        left -= len(chunk)
    return h.hexdigest()


# ---------------------------------------------------------------- textures

def read_texture_header(path):
    """Parse only the header/directory; the layer blobs stay on disk."""
    size_on_disk = os.path.getsize(path)
    with open(path, "rb") as f:
        magic, version, size, levels = struct.unpack("<4sIII", f.read(16))
        if magic != b"ASHT" or version != 1:
            raise ValueError(f"{path}: bad texture pak header {magic!r} v{version}")
        entries = []
        first_data = 0xFFFFFFFF  # mirrors TexturePak::load()'s scan limit
        while f.tell() < first_data:
            b = f.read(1)
            if not b:
                break
            nlen = b[0]
            name = f.read(nlen).decode("utf-8")
            raw = f.read(24)
            if len(raw) != 24:
                raise ValueError(f"{path}: truncated texture pak entry")
            flags, reserved, ao, al, no, nl = struct.unpack("<IIIIII", raw)
            if ao + al > size_on_disk or no + nl > size_on_disk:
                raise ValueError(f"{path}: bad texture pak entry {name!r}")
            entries.append({
                "name": name, "flags": flags, "reserved": reserved,
                "ao": ao, "al": al, "no": no, "nl": nl,
            })
            first_data = min(first_data, ao)
        header_size = f.tell()
    expected = 16 + sum(1 + len(e["name"].encode()) + 24 for e in entries)
    if header_size != expected:
        raise ValueError(f"{path}: header ends at {header_size}, expected {expected}")
    return {"size": size, "levels": levels, "entries": entries}


def _compress_layer(layer):
    alb, nrm = layer.compress()
    a_bytes = b"".join(alb)
    n_bytes = b"".join(nrm)
    flags = (common.Layer.CUTOUT if getattr(layer, "cutout", False) else 0)
    if getattr(layer, "normal", None) is not None:
        flags |= common.Layer.HAS_NORMAL
    return a_bytes, n_bytes, flags


def merge_textures(in_path, out_path, new_layers):
    old = read_texture_header(in_path)

    # Old layers keep their order; new layers are appended. A name collision drops the old
    # entry (spec: replace) and prints a note.
    entries = []
    by_name = {}
    for e in old["entries"]:
        item = {"name": e["name"], "flags": e["flags"], "old": e}
        entries.append(item)
        by_name[item["name"]] = item

    for layer in new_layers:
        a_bytes, n_bytes, flags = _compress_layer(layer)
        if layer.name in by_name:
            prev = by_name.pop(layer.name)
            entries.remove(prev)
            print(f"textures: replacing existing layer {layer.name!r}")
        item = {"name": layer.name, "flags": flags, "data": (a_bytes, n_bytes)}
        entries.append(item)
        by_name[item["name"]] = item

    # Every offset moves because the directory size changes.
    header_size = 16 + sum(1 + len(e["name"].encode()) + 24 for e in entries)
    offset = 0
    for e in entries:
        if "old" in e:
            e["al"] = e["old"]["al"]
            e["nl"] = e["old"]["nl"]
        else:
            e["al"] = len(e["data"][0])
            e["nl"] = len(e["data"][1])
        e["ao"] = header_size + offset
        e["no"] = e["ao"] + e["al"]  # writer keeps albedo then normal contiguous
        offset += e["al"] + e["nl"]

    with open(in_path, "rb") as src, open(out_path, "wb") as out:
        # Same layout as common.write_texture_pak().
        out.write(struct.pack("<4sIII", b"ASHT", 1, old["size"], old["levels"]))
        for e in entries:
            nb = e["name"].encode()
            out.write(struct.pack("<B", len(nb)) + nb)
            out.write(struct.pack("<II", e["flags"], len(entries)))  # reserved = layer count
            out.write(struct.pack("<IIII", e["ao"], e["al"], e["no"], e["nl"]))
        if out.tell() != header_size:
            raise AssertionError((out.tell(), header_size))
        for e in entries:
            if "old" in e:
                _copy_range(src, out, e["old"]["ao"], e["al"])
                _copy_range(src, out, e["old"]["no"], e["nl"])
            else:
                a_bytes, n_bytes = e["data"]
                out.write(a_bytes)
                out.write(n_bytes)

    print(f"textures: {len(old['entries'])} old + {len(new_layers)} new -> "
          f"{len(entries)} layers, {os.path.getsize(out_path)} bytes")


# ---------------------------------------------------------------- meshes

def read_mesh_pak(path):
    """Meshes are small enough (59 MB) to parse whole."""
    with open(path, "rb") as f:
        data = f.read()
    magic, version, count, nnames = struct.unpack_from("<4sIII", data, 0)
    if magic != b"ASHM" or version != 1:
        raise ValueError(f"{path}: bad mesh pak header {magic!r} v{version}")

    off = 16
    names = []
    for _ in range(nnames):
        n = data[off]
        off += 1
        names.append(data[off:off + n].decode("utf-8"))
        off += n

    meshes = []
    for _ in range(count):
        n = data[off]
        off += 1
        name = data[off:off + n].decode("utf-8")
        off += n
        nv, ni, lo0, lo1, lo2, hi0, hi1, hi2 = struct.unpack_from("<II6f", data, off)
        off += 32  # "<II6f" = 2*4 + 6*4
        verts = np.frombuffer(data, dtype=common.VERTEX, count=nv, offset=off).copy()
        off += nv * 32
        idx = np.frombuffer(data, dtype="<u4", count=ni, offset=off).copy()
        off += ni * 4
        meshes.append({
            "name": name, "verts": verts, "idx": idx,
            "lo": np.array([lo0, lo1, lo2], np.float32),
            "hi": np.array([hi0, hi1, hi2], np.float32),
        })
    if off != len(data):
        raise ValueError(f"{path}: {len(data) - off} trailing bytes")
    return {"names": names, "meshes": meshes, "size": len(data)}


def write_mesh_pak_merged(path, records, names):
    """Mirror common.write_mesh_pak(), but records carry their own local layer-name table.

    Old records use the old pak string table as their local table (Vertex.layer already
    indexes it); new records use common.Mesh.layers. Every vertex layer byte is remapped
    old-local -> merged-table exactly as write_mesh_pak() does:
        remap = np.array([names.index(t) for t in m.layers], np.uint8)
        v["layer"] = remap[v["layer"]]
    """
    if len(names) >= 256:
        raise ValueError(f"merged string table has {len(names)} entries (must stay < 256)")
    with open(path, "wb") as f:
        f.write(struct.pack("<4sIII", b"ASHM", 1, len(records), len(names)))
        for t in names:
            tb = t.encode()
            f.write(struct.pack("<B", len(tb)) + tb)
        for r in records:
            v = r["verts"].copy()
            remap = np.array([names.index(t) for t in r["layers"]], np.uint8)
            v["layer"] = remap[v["layer"]]
            if r["lo"] is None:  # new mesh: bbox from vertices
                lo, hi = v["p"].min(0), v["p"].max(0)
            else:                # old mesh: keep its stored bbox byte for byte
                lo, hi = r["lo"], r["hi"]
            nb = r["name"].encode()
            f.write(struct.pack("<B", len(nb)) + nb)
            f.write(struct.pack("<II6f", len(v), len(r["idx"]), *lo, *hi))
            f.write(v.tobytes())
            f.write(r["idx"].astype("<u4").tobytes())


def merge_meshes(in_path, out_path, new_meshes):
    old = read_mesh_pak(in_path)
    print(f"meshes: {len(old['meshes'])} meshes, {len(old['names'])} texture names, "
          f"{old['size']} bytes ({old['size'] / 1e6:.1f} MB)")

    records = []
    for m in old["meshes"]:
        records.append({
            "name": m["name"], "verts": m["verts"], "idx": m["idx"],
            "lo": m["lo"], "hi": m["hi"], "layers": old["names"],
        })
    by_name = {r["name"]: r for r in records}

    names = list(old["names"])  # old names in old order ...
    name_index = {n: i for i, n in enumerate(names)}

    for mesh in new_meshes:
        if mesh.name in by_name:  # replace
            prev = by_name.pop(mesh.name)
            records.remove(prev)
            print(f"meshes: replacing existing mesh {mesh.name!r}")
        v, i = mesh.merged()
        for t in mesh.layers:     # ... then any new names
            if t not in name_index:
                name_index[t] = len(names)
                names.append(t)
        rec = {"name": mesh.name, "verts": v, "idx": i, "lo": None, "hi": None,
               "layers": list(mesh.layers)}
        records.append(rec)
        by_name[rec["name"]] = rec

    write_mesh_pak_merged(out_path, records, names)
    print(f"meshes: {len(records)} meshes, {len(names)} texture names, "
          f"{os.path.getsize(out_path)} bytes")


# ---------------------------------------------------------------- selftest

def verify_textures(a_path, b_path):
    a = read_texture_header(a_path)
    b = read_texture_header(b_path)
    bad = []
    if a["size"] != b["size"] or a["levels"] != b["levels"]:
        bad.append(f"header size/levels {a['size']}/{a['levels']} != {b['size']}/{b['levels']}")
    an = [e["name"] for e in a["entries"]]
    bn = [e["name"] for e in b["entries"]]
    if an != bn:
        bad.append(f"layer names/order differ ({len(an)} vs {len(bn)})")
    if len(an) != len(bn):
        return bad, 0, 0

    hashes_ok = hashes_total = 0
    with open(a_path, "rb") as fa, open(b_path, "rb") as fb:
        for ea, eb in zip(a["entries"], b["entries"]):
            if ea["name"] != eb["name"]:
                bad.append(f"layer {ea['name']!r} != {eb['name']!r}")
                continue
            if ea["flags"] != eb["flags"]:
                bad.append(f"{ea['name']}: flags {ea['flags']} != {eb['flags']}")
            for label, oa, la, ob, lb in (
                ("albedo", ea["ao"], ea["al"], eb["ao"], eb["al"]),
                ("normal", ea["no"], ea["nl"], eb["no"], eb["nl"]),
            ):
                hashes_total += 1
                if la != lb:
                    bad.append(f"{ea['name']}: {label} length {la} != {lb}")
                    continue
                ha = _hash_range(fa, oa, la)
                hb = _hash_range(fb, ob, lb)
                if ha == hb:
                    hashes_ok += 1
                else:
                    bad.append(f"{ea['name']}: {label} hash {ha[:12]} != {hb[:12]}")
    return bad, hashes_ok, hashes_total


def verify_meshes(a_path, b_path):
    a = read_mesh_pak(a_path)
    b = read_mesh_pak(b_path)
    bad = []
    if a["names"] != b["names"]:
        bad.append(f"string table differs ({len(a['names'])} vs {len(b['names'])})")

    # Resolve every vertex's layer byte to its NAME and compare those name sequences.
    code = {}
    ca = np.array([code.setdefault(n, len(code)) for n in a["names"]], np.uint16)
    cb = np.array([code.setdefault(n, len(code)) for n in b["names"]], np.uint16)

    if len(a["meshes"]) != len(b["meshes"]):
        bad.append(f"mesh count {len(a['meshes'])} != {len(b['meshes'])}")
    checked = 0
    for ma, mb in zip(a["meshes"], b["meshes"]):
        checked += 1
        if ma["name"] != mb["name"]:
            bad.append(f"mesh {ma['name']!r} != {mb['name']!r}")
            continue
        nv, nv2 = len(ma["verts"]), len(mb["verts"])
        ni, ni2 = len(ma["idx"]), len(mb["idx"])
        if nv != nv2 or ni != ni2:
            bad.append(f"{ma['name']}: nv/ni {nv}/{ni} != {nv2}/{ni2}")
            continue
        ra = ca[ma["verts"]["layer"]]
        rb = cb[mb["verts"]["layer"]]
        if not np.array_equal(ra, rb):
            bad.append(f"{ma['name']}: resolved layer names differ per vertex")
        # every other vertex field and the index buffer must be byte-identical after a pure remap
        for field in ma["verts"].dtype.names:
            if field == "layer":
                continue
            if not np.array_equal(ma["verts"][field], mb["verts"][field]):
                bad.append(f"{ma['name']}: vertex field {field} differs")
        if not np.array_equal(ma["idx"], mb["idx"]):
            bad.append(f"{ma['name']}: index buffer differs")
        if not (np.array_equal(ma["lo"], mb["lo"]) and np.array_equal(ma["hi"], mb["hi"])):
            bad.append(f"{ma['name']}: bbox differs")
    return bad, checked


# ---------------------------------------------------------------- new content

def new_content():
    """Return (meshes, layers) to append: MegaKit trees (megakit.py) + far fill meshes
    (farkit.py). Only megakit contributes texture layers; the far meshes reuse
    layers already in the pak."""
    import farkit
    import megakit
    import lush
    meshes, layers = megakit.build()
    far_meshes, _ = farkit.build()
    import grass_lush
    lush_meshes, lush_layers = lush.build()
    return meshes + far_meshes + lush_meshes + grass_lush.build(), layers + lush_layers


# ---------------------------------------------------------------- main

def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--meshes-in", required=True)
    ap.add_argument("--textures-in", required=True)
    ap.add_argument("--out-dir", required=True)
    ap.add_argument("--selftest", action="store_true",
                    help="merge empty content and verify the output against the input")
    args = ap.parse_args(argv)

    out_dir = os.path.abspath(args.out_dir)
    mesh_out = os.path.join(out_dir, "meshes.pak")
    tex_out = os.path.join(out_dir, "textures.pak")
    _guard_distinct(args.textures_in, tex_out)
    _guard_distinct(args.meshes_in, mesh_out)
    os.makedirs(out_dir, exist_ok=True)

    print(f"old {args.textures_in}: {os.path.getsize(args.textures_in)} bytes "
          f"({os.path.getsize(args.textures_in) / 1e6:.1f} MB)")
    print(f"old {args.meshes_in}: {os.path.getsize(args.meshes_in)} bytes "
          f"({os.path.getsize(args.meshes_in) / 1e6:.1f} MB)")

    if args.selftest:
        new_meshes, new_layers = [], []
    else:
        new_meshes, new_layers = new_content()
    print(f"new content: {len(new_layers)} layers, {len(new_meshes)} meshes")

    merge_textures(args.textures_in, tex_out, new_layers)
    merge_meshes(args.meshes_in, mesh_out, new_meshes)

    if args.selftest:
        tex_bad, hashes_ok, hashes_total = verify_textures(args.textures_in, tex_out)
        mesh_bad, meshes_checked = verify_meshes(args.meshes_in, mesh_out)
        print(f"CHECK textures: {len(read_texture_header(tex_out)['entries'])} layers, "
              f"{hashes_ok}/{hashes_total} albedo+normal blob hashes match")
        print(f"CHECK meshes:   {meshes_checked} meshes, names/counts/resolved-layer-per-vertex checked")
        bad = tex_bad + mesh_bad
        if bad:
            print("SELFTEST FAIL")
            for line in bad:
                print("  MISMATCH:", line)
            return 1
        print("SELFTEST PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
