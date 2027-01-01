#!/usr/bin/env python3
"""Generate Tiberian Dawn's SNOW hi-res cameo mix (SNOWICNH.MIX).

Cameos are 64x48 palette-indexed keyframe SHPs, one per buildable type.
Vanilla TD ships the same 53 basenames in every theatre's *icnh.mix, and
the winter and temperate mixes are byte-identical file-for-file: only the
file suffix changes. The desert mix differs because desert.pal differs.
snow.pal is byte-identical to winter.pal, so the SNOW cameos are winter's
cameos renamed from .win to .sno. (Civilian houses V01-V37 have no icnh
cameo in any theatre; their displays fall back to the theatre shape.)

Usage: generate_snow_icnh.py --winticnh-dir <extracted winticnh.mix>
       --out <output dir for *.sno and snowicnh.manifest>
The caller packs the output directory with nco-mix -c.
"""

import argparse
import struct
import sys
from pathlib import Path


def is_cameo_shape(data):
    """A cameo is a single-frame 64x48 keyframe shape."""
    if len(data) < 14:
        return False
    frames, _x, _y, width, height, _largest, _flags = struct.unpack_from("<HHHHHHh", data, 0)
    return frames == 1 and width == 64 and height == 48


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--winticnh-dir", required=True, help="directory of extracted winticnh.mix (*.win)")
    parser.add_argument("--out", required=True, help="output directory for *.sno and snowicnh.manifest")
    args = parser.parse_args()

    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)

    sources = sorted(Path(args.winticnh_dir).glob("*.win"))
    if not sources:
        sys.exit(f"no *.win files in {args.winticnh_dir}")
    copied, skipped = [], []
    for source in sources:
        data = source.read_bytes()
        if not is_cameo_shape(data):
            skipped.append((source.name, "not a single-frame 64x48 shape"))
            continue
        target = out_dir / (source.stem + ".sno")
        target.write_bytes(data)
        copied.append(target.name)

    (out_dir / "snowicnh.manifest").write_text("\n".join(sorted(copied)) + "\n")
    print(f"copied from winticnh: {len(copied)}")
    print(f"skipped: {len(skipped)}")
    for name, reason in skipped:
        print(f"  skip {name}: {reason}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
