"""Regenerate the FFVII resident catalog from USA disc 1 and the disc 2 variant.

Run once as a developer with the two original CUEs as positional arguments.
Only file names, sizes and hashes are emitted. The player build reads its own
mounted disc through psxrecomp, including effective mod replacements.
"""
import argparse
import hashlib
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "psxrecomp" / "tools"))
from aot_overlay_pipeline import Disc

VARIANT = "FIELD/TUNNEL_6.MIM"
CODE = ((0x800339FC, 0x80034CF0), (0x80034D18, 0x80034F80),
        (0x8004A634, 0x8004A688))


def group(path):
    directory, _, name = path.partition("/")
    if directory in ("ENEMY1", "ENEMY2", "ENEMY3", "ENEMY4", "ENEMY5", "ENEMY6",
                     "STAGE1", "STAGE2") and name.endswith(".LZS"):
        return "Battle"
    if directory == "BATTLE" and name.endswith((".X", ".BIN")):
        return "Program" if name != "SCENE.BIN" else "Battle"
    if directory == "INIT" and name.endswith(".BIN"):
        return "Program"
    # EXE 80025E34 and 80026188 block on table 80048FE8 and drain portrait
    # uploads at 80025E9C / 800261A8 before reusing the stack buffer.
    if directory == "MENU" and name.endswith((".MNU", ".TIM")):
        return "Program"
    if directory == "FIELD":
        if name.endswith((".MIM", ".DAT", ".BSX")):
            return "Map"
        if name.endswith(".BCX") or name == "FIELD.TDB":
            return "Field"
        if name in ("DSCHANGE.X", "ENDING.X", "FIELD.BIN"):
            return "Program"
    if directory == "WORLD":
        return "Program" if name == "WORLD.BIN" else "World"
    if directory == "MAGIC" and name.endswith((".LZS", ".BIN")):
        return "Magic"
    return None


def identity(exe):
    base, = struct.unpack_from("<I", exe, 0x18)
    if exe[:8] != b"PS-X EXE" or base != 0x80010000:
        raise ValueError("Expected US SCUS_941.63")
    h = hashlib.sha256()
    for start, end in CODE:
        h.update(exe[start - base + 2048:end - base + 2048])
    return h.hexdigest()


def sector_hash(data):
    return hashlib.sha256(data + bytes(-len(data) % 2048)).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("disc1", type=Path)
    parser.add_argument("disc2", type=Path)
    args = parser.parse_args()
    first, second = Disc(args.disc1), Disc(args.disc2)
    if "SCUS_941.63" not in first.files or "SCUS_941.64" not in second.files:
        raise ValueError("Expected FFVII USA disc 1 followed by disc 2")
    loader = identity(first.read("SCUS_941.63"))
    if loader != identity(second.read("SCUS_941.64")):
        raise ValueError("Inconsistent loader code")
    variant = sector_hash(second.read(VARIANT))
    rows = ["/* Regenerate with tools/ff7_seamless_catalog.py. Metadata only. */",
            f'static const char loader_hash[] = "{loader}";',
            f'static const char tunnel_later_hash[] = "{variant}";',
            "static const CatalogEntry catalog[] = {"]
    selected = sorted((lba, path, size, kind) for path, (lba, size) in first.files.items()
                      if (kind := group(path)) is not None)
    for lba, path, size, kind in selected:
        if second.files.get(path) != (lba, size) or not size:
            raise ValueError(f"Unexpected extent for {path}")
        digest = sector_hash(first.reader.read_file_bytes(lba, size))
        rows.append(f'    {{FileClass::{kind}, {lba}, {{"{path}", {size}, "{digest}"}}}},')
    rows.append("};")
    (ROOT / "src/ff7_seamless_catalog.inc").write_text(
        "\n".join(rows) + "\n", encoding="ascii", newline="\n")


if __name__ == "__main__":
    main()
