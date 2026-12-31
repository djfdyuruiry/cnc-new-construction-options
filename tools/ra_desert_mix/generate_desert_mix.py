#!/usr/bin/env python3
"""Manufacture a Red Alert DESERT theatre from Tiberian Dawn's desert data.

This is a port, not a recolour: TD's desert shapes are taken as the source
art and re-expressed in Red Alert's palette and container formats.

* Icon sets: a TD desert shape is converted only when its structure (cell
  count, unique-image count and Map) matches the RA template with the same
  base name exactly. Pixel bytes are remapped from the TD palette to the RA
  palette by nearest colour; the RA header and trailer (Map, TransFlag,
  ColorMap) are copied from the RA temperate file verbatim. Shapes whose
  structure differs (shores, rivers, cliffs, bridges) have no TD
  equivalent and are left unflagged in the destination code.
* Keyframe SHPs (smudges, terrain objects, buildings): decoded (LCW +
  XOR delta), pixel-remapped the same way, and re-encoded as all-keyframe
  shapes.
* Fallbacks: shapes that are theatre-gated by a bool in the destination
  code (overlays, animations, buildings, mines) and have no TD desert
  counterpart are copied byte-for-byte from the RA temperate mix, so
  loading the theatre never hits a missing file.

Special palette ranges are not remapped by nearest colour: index 0 stays
0 (transparency), system colours 0-15 stay themselves, and the water
cycle range maps TD 32-38 -> RA 96-102 (both games animate water with a
7-colour cycle, at different indices).

DESERT.PAL is a copy of the RA shared palette, packed inside DESERT.MIX:
DisplayClass::Init_Theater caches the theatre mix first, then retrieves
"<Root>.PAL" via MFCD::Retrieve, which only searches cached mixes.

Usage:
    nco-mix -x -d <work>/td-desert <td>/desert.mix
    nco-mix -e -x -d <work>/ra-tem <ra>/temperat.mix        # from MAIN.MIX
    nco-mix -e -x -d <work> -f local.mix <ra>/redalert.mix
    nco-mix -e -x -d <work> -f temperat.pal <work>/local.mix
    python3 generate_desert_mix.py --td-dir <work>/td-desert --ra-dir <work>/ra-tem \
        --td-pal <work>/td-desert/desert.pal --ra-pal <work>/temperat.pal --out <work>/desert
    nco-mix -e -c -d <work>/desert -m <work>/desert/desert.manifest resources/data/ra/desert.mix

Only shapes whose conversion is verified (structural match for icon sets,
successful decode/re-encode for SHPs) are written. The printed summary
lists what was converted, copied, or skipped.
"""

import argparse
import re
import struct
import sys
from pathlib import Path

HEADER_SIZE = 14  # KeyFrameHeaderType
ICON_PIXEL_SIZE = 24 * 24

# Keyframe shapes from TD desert that Red Alert actually references:
# smudges (cr/sc/bib), terrain (T08 plus the desert-only trees and rocks,
# which have appended TERRAIN_DESERT_* types), and V20-V37 civilian houses.
# Other TD keyframe shapes (tiberium, blossom) have no Red Alert
# counterpart and are skipped.
KEYFRAME_NAMES = {
    "bib1", "bib2", "bib3",
    "cr1", "cr2", "cr3", "cr4", "cr5", "cr6",
    "sc1", "sc2", "sc3", "sc4", "sc5", "sc6",
    "t04", "t08", "t09", "t18",
    "rock1", "rock2", "rock3", "rock4", "rock5", "rock6", "rock7",
    "v20", "v21", "v22", "v23", "v24", "v25", "v26", "v27",
    "v28", "v29", "v30", "v31", "v32", "v33", "v34", "v35", "v36", "v37",
}

# Shapes gated by a bool (not a THEATERF mask) in the destination code, with
# no TD desert counterpart. Copied from the RA temperate mix unchanged.
FALLBACK_NAMES = {
    "hbox", "hboxmake", "mslo", "mslomake",          # buildings
    "v01", "v02", "v03", "v04", "v05", "v06", "v07",  # buildings
    "v08", "v09", "v10", "v11", "v12", "v13", "v14",  # (TD desert has only
    "v15", "v16", "v17", "v18",                      #  v20-v37)
    "gold01", "gold02", "gold03", "gold04",          # overlays
    "gem01", "gem02", "gem03", "gem04", "v12", "v13",
    "v14", "v15", "v16", "v17", "v18",
    "electro", "moveflsh", "corpse1", "corpse2", "corpse3",  # anims
    "mine",                                          # terrain
}


# ---------------------------------------------------------------- LCW -----

def lcw_decompress(src, length):
    out = bytearray()
    p = 0
    while len(out) < length:
        op = src[p]
        p += 1
        if not op & 0x80:
            count = min((op >> 4) + 3, length - len(out))
            offset = src[p] + ((op & 0x0F) << 8)
            p += 1
            start = len(out) - offset
            for _ in range(count):
                out.append(out[start])
                start += 1
        elif not op & 0x40:
            if op == 0x80:
                break
            count = min(op & 0x3F, length - len(out))
            out += src[p:p + count]
            p += count
        elif op == 0xFE:
            count = min(src[p] + (src[p + 1] << 8), length - len(out))
            p += 2
            out += bytes([src[p]]) * count
            p += 1
        elif op == 0xFF:
            count = min(src[p] + (src[p + 1] << 8), length - len(out))
            p += 2
            start = src[p] + (src[p + 1] << 8)
            p += 2
            for _ in range(count):
                out.append(out[start])
                start += 1
        else:
            count = min((op & 0x3F) + 3, length - len(out))
            start = src[p] + (src[p + 1] << 8)
            p += 2
            for _ in range(count):
                out.append(out[start])
                start += 1
    return bytes(out)


def lcw_compress_literal(data):
    """Literal-only LCW stream: opcode 0x80|count (1..63 raw bytes), then 0x80."""
    out = bytearray()
    for i in range(0, len(data), 63):
        chunk = data[i:i + 63]
        out.append(0x80 | len(chunk))
        out += chunk
    out.append(0x80)
    return bytes(out)


def xor_delta(dst, src):
    put = bytearray(dst)
    p = 0
    pos = 0
    while True:
        cmd = src[p]
        p += 1
        count = cmd
        xorval = False
        value = 0
        if not cmd & 0x80:
            if cmd == 0:
                count = src[p]
                p += 1
                value = src[p]
                p += 1
                xorval = True
        else:
            count &= 0x7F
            if count:
                pos += count
                continue
            count = src[p] + (src[p + 1] << 8)
            p += 2
            if count == 0:
                return bytes(put)
            if not count & 0x8000:
                pos += count
                continue
            if count & 0x4000:
                count &= 0x3FFF
                value = src[p]
                p += 1
                xorval = True
            else:
                count &= 0x3FFF
        if xorval:
            for _ in range(count):
                put[pos] ^= value
                pos += 1
        else:
            for _ in range(count):
                put[pos] ^= src[p]
                p += 1
                pos += 1


# ------------------------------------------------------------- SHP -----

def decode_shape(data):
    """Decode a keyframe SHP to (width, height, [frame bytes])."""
    frames, _x, _y, width, height, _largest, flags = struct.unpack_from("<HHHHHHh", data, 0)
    size = width * height
    result = []
    for n in range(frames):
        offs = struct.unpack_from("<III", data, HEADER_SIZE + 8 * n)
        fflags = offs[0] >> 24
        if fflags & 0x80:  # KF_KEYFRAME
            ptr = offs[0] & 0xFFFFFF
            if flags & 1:
                ptr += 768
            result.append(lcw_decompress(data[ptr:], size))
        else:  # keydelta / delta chain
            keydelta_frame = n
            if fflags & 0x20:  # KF_DELTA: offsets belong to the keydelta frame
                keydelta_frame = offs[1] & 0xFFFF
                offs = struct.unpack_from("<7I", data, HEADER_SIZE + 8 * keydelta_frame)
            key_ptr = offs[1] & 0xFFFFFF
            if flags & 1:
                key_ptr += 768
            buf = bytearray(xor_delta(lcw_decompress(data[key_ptr:], size), data[offs[0] & 0xFFFFFF:]))
            steps = n - keydelta_frame
            sub = 2
            while steps > 1:
                if sub >= 6:  # table exhausted: reload the next frame's offset table
                    keydelta_frame += sub // 2
                    offs = struct.unpack_from("<7I", data, HEADER_SIZE + 8 * keydelta_frame)
                    sub = 0
                buf = bytearray(xor_delta(bytes(buf), data[offs[sub] & 0xFFFFFF:]))
                steps -= 1
                sub += 2
            result.append(bytes(buf))
    return width, height, result


def encode_shape(width, height, frames):
    """Encode as all-keyframe shapes. Table is 2 u32 per frame (own offset,
    keyframe offset); Build_Frame reads 3 sliding words."""
    blobs = [lcw_compress_literal(frame) for frame in frames]
    offs = []
    pos = HEADER_SIZE + 8 * len(frames)
    largest = 0
    for blob in blobs:
        offs.append((0x80 << 24) | pos)
        largest = max(largest, len(blob))
        pos += len(blob)
    out = bytearray(struct.pack("<HHHHHHh", len(frames), 0, 0, width, height, largest, 0))
    for offset in offs:
        out += struct.pack("<II", offset, 0)
    for blob in blobs:
        out += blob
    return bytes(out)


# -------------------------------------------------------- icon sets -----

def parse_td_iconset(data):
    """Return (width, height, count, icons_off, unique_count, map_bytes) or None."""
    if len(data) < 32:
        return None
    width, height, count, _alloc, size, icons, _pal, _remaps, _trans, map_off = struct.unpack_from("<HHHH6i", data, 0)
    if icons != 0x20 or size != len(data) or width != 24 or height != 24:
        return None
    return width, height, count, icons, (map_off - icons) // ICON_PIXEL_SIZE, data[map_off:map_off + count]


def parse_ra_iconset(data):
    """Return (width, height, count, icons_off, unique_count, map_bytes) or None."""
    if len(data) < 40:
        return None
    width, height, count, _alloc, _mw, _mh, size, icons, _pal, _remaps, _trans, _cm, map_off = struct.unpack_from(
        "<HHHHHH7i", data, 0)
    if icons != 0x28 or size != len(data) or width != 24 or height != 24:
        return None
    return width, height, count, icons, (map_off - icons) // ICON_PIXEL_SIZE, data[map_off:map_off + count]


def is_iconset(data):
    return parse_td_iconset(data) is not None or parse_ra_iconset(data) is not None


# ------------------------------------------------------------ remap -----

def build_remap_table(td_palette, ra_palette):
    """Map TD palette indices to RA palette indices by nearest colour."""
    def rgb(palette, index):
        return tuple(palette[index * 3:index * 3 + 3])

    table = list(range(256))
    for source in range(16, 256):
        table[source] = min(range(256), key=lambda t: sum((a - b) ** 2 for a, b in zip(rgb(td_palette, source), rgb(ra_palette, t))))
    # System colours stay themselves (palettes agree on 0-15); the water
    # cycle maps TD 32-38 onto RA's cycle range 96-102.
    for index in range(16):
        table[index] = index
    for index in range(32, 39):
        table[index] = 96 + (index - 32)
    return table


# ------------------------------------------------- desert-only templates -----

# RA Land_Type control values (redalert/cdata.cpp, _land[] table).
LAND_CONTROL = {
    "LAND_CLEAR": 0, "LAND_BEACH": 6, "LAND_ROCK": 8,
    "LAND_ROAD": 9, "LAND_WATER": 10, "LAND_RIVER": 11, "LAND_ROUGH": 14,
}

def _desert_ini_name(ini):
    """New RA IniName for a TD desert-only template, e.g. SH19 -> DSH19."""
    for prefix, replacement in (("BRIDGE", "DBDG"), ("SH", "DSH"), ("BR", "DBRS"),
                                ("RV", "DRV"), ("P", "DP"), ("B", "DBLD")):
        if ini.startswith(prefix):
            return replacement + ini[len(prefix):]
    return "D" + ini


def parse_td_desert_templates(cdata_path):
    """Extract TD desert-only templates: IniName -> (width, height, land, altland, slope).

    slope is the set of unique-image indices that use altland, from the
    _slope* tables at the top of TD's cdata.cpp (NULL means none).
    """
    text = Path(cdata_path).read_text()
    slopes = {}
    for name, body in re.findall(r"static char const (_slope\w+)\[\] = \{([^}]*)\}", text):
        slopes[name] = {int(v) for v in body.replace(",", " ").split() if v.lstrip("-").isdigit()}

    templates = {}
    pattern = re.compile(
        r"static TemplateTypeClass const\s+(\w+)\s*\((\w+),\s*"
        r"THEATERF_DESERT\s*,\s*\"([^\"]*)\",\s*\"[^\"]*\",\s*TXT_\w+,\s*"
        r"(LAND_\w+),\s*(\d+),\s*(\d+),\s*(LAND_\w+),\s*"
        r"(?:\(char const\*\)(\w+)|NULL)\)\s*;", re.S)
    for _name, _tpl, ini, land, width, height, altland, slope in pattern.findall(text):
        templates[ini] = (int(width), int(height), land, altland,
                          slopes.get(slope, set()) if slope else set())
    return templates


def convert_desert_only_template(td_data, td_info, ra_palette, table):
    """Build an RA icon set from a TD desert-only icon set.

    Pixels are remapped TD->RA palette; the RA header/trailer is synthesized:
    Map and TransFlag are copied from the TD file, and the ColorMap is built
    per cell from the template's Land/AltLand and slope table.
    """
    width, height, land, altland, slope = td_info
    parsed = parse_td_iconset(td_data)
    if parsed is None:
        return None
    _w, _h, count, icons_off, unique, map_bytes = parsed
    if width * height != count:
        return None  # MapWidth x MapHeight must cover every cell
    pixels = bytes(table[b] for b in td_data[icons_off:icons_off + unique * ICON_PIXEL_SIZE])
    # TD TransFlag follows the Map table; it is per unique image, not per cell.
    trans_off = icons_off + unique * ICON_PIXEL_SIZE + count
    trans = td_data[trans_off:trans_off + unique]
    if len(trans) != unique:
        return None
    color_map = bytes(
        LAND_CONTROL[altland] if map_bytes[c] in slope else LAND_CONTROL[land]
        for c in range(count)
    )
    size = 40 + len(pixels) + count + unique + len(color_map)
    # First pair is the pixel dimensions of one unique image (always 24x24);
    # the third pair is the MapWidth x MapHeight in cells.
    header = struct.pack(
        "<HHHHHH7i", 24, 24, count, 0, width, height, size, 40, 0, 0,
        40 + len(pixels) + count, 40 + len(pixels) + count + unique, 40 + len(pixels))
    return header + pixels + map_bytes + trans + color_map


# -------------------------------------------------------------- main -----

def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--td-dir", required=True, help="directory of extracted TD desert.mix (*.des, desert.pal)")
    parser.add_argument("--ra-dir", required=True, help="directory of extracted RA temperat.mix (*.tem)")
    parser.add_argument("--td-pal", required=True, help="TD desert.pal (inside td-dir)")
    parser.add_argument("--ra-pal", required=True, help="RA shared palette, e.g. temperat.pal")
    parser.add_argument("--td-cdata", required=True, help="TD cdata.cpp, for desert-only template land/slope data")
    parser.add_argument("--out", required=True, help="output directory for *.des, desert.pal, manifest")
    args = parser.parse_args()

    td_palette = Path(args.td_pal).read_bytes()
    ra_palette = Path(args.ra_pal).read_bytes()
    if len(td_palette) != 768 or len(ra_palette) != 768:
        sys.exit("palettes must be 768 bytes")
    table = build_remap_table(td_palette, ra_palette)

    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)

    converted, copied, skipped = [], [], []

    # 1. Convert every TD desert shape.
    for source in sorted(Path(args.td_dir).glob("*.des")):
        name = source.stem.lower()
        data = source.read_bytes()
        target = out_dir / f"{name}.des"
        td_icon = parse_td_iconset(data)
        if td_icon is not None:
            ra_file = Path(args.ra_dir) / f"{name}.tem"
            if not ra_file.exists():
                skipped.append((name, "no RA counterpart"))
                continue
            ra_icon = parse_ra_iconset(ra_file.read_bytes())
            if ra_icon is None:
                skipped.append((name, "RA counterpart is not an icon set"))
                continue
            if td_icon[:3] != ra_icon[:3] or td_icon[4] != ra_icon[4] or td_icon[5] != ra_icon[5]:
                skipped.append((name, f"structure mismatch: TD {td_icon[:3]} unique={td_icon[4]} "
                                      f"vs RA {ra_icon[:3]} unique={ra_icon[4]}"))
                continue
            ra_data = ra_file.read_bytes()
            unique = ra_icon[4]
            pixels = bytes(table[b] for b in data[td_icon[3]:td_icon[3] + unique * ICON_PIXEL_SIZE])
            # RA header/trailer verbatim; only the pixel region is replaced.
            result = ra_data[:ra_icon[3]] + pixels + ra_data[ra_icon[3] + unique * ICON_PIXEL_SIZE:]
            target.write_bytes(result)
            converted.append(name)
        elif name not in KEYFRAME_NAMES:
            skipped.append((name, "no Red Alert counterpart"))
            continue
        else:
            try:
                width, height, frames = decode_shape(data)
            except Exception as exc:
                skipped.append((name, f"decode failed: {exc}"))
                continue
            result = encode_shape(width, height, [bytes(table[b] for b in frame) for frame in frames])
            # Verify the round trip before writing.
            if decode_shape(result)[2] != [bytes(table[b] for b in frame) for frame in frames]:
                skipped.append((name, "round-trip verification failed"))
                continue
            target.write_bytes(result)
            converted.append(name)

    # 1b. Desert-only TD templates: no RA template exists for these, so the
    # generator emits RA icon sets under new IniNames ("D" + TD name) and the
    # destination code gains matching TEMPLATE_DESERT_* types.
    # parse_td_desert_templates only matches templates flagged THEATERF_DESERT
    # alone; these three are flagged for several theatres but their RA
    # counterparts differ structurally (SH17, SH18) or in unique count (P07),
    # so they still need new types. Values are from TD's cdata.cpp.
    extra_templates = {
        "SH17": (2, 2, "LAND_WATER", "LAND_WATER", set()),
        "SH18": (2, 2, "LAND_WATER", "LAND_WATER", set()),
        "P07": (4, 2, "LAND_CLEAR", "LAND_CLEAR", set()),
    }
    desert_templates = parse_td_desert_templates(args.td_cdata)
    desert_templates.update(extra_templates)
    for ini, info in desert_templates.items():
        target = out_dir / f"{_desert_ini_name(ini)}.des"
        source = Path(args.td_dir) / f"{ini.lower()}.des"
        if not source.exists():
            skipped.append((ini, "TD desert shape missing"))
            continue
        result = convert_desert_only_template(source.read_bytes(), info, ra_palette, table)
        if result is None:
            skipped.append((ini, "desert-only conversion failed"))
            continue
        target.write_bytes(result)
        converted.append(target.name[:-4])

    # 2. Fallbacks: theatre-gated shapes with no TD desert counterpart.
    for name in sorted(FALLBACK_NAMES):
        source = Path(args.ra_dir) / f"{name}.tem"
        target = out_dir / f"{name}.des"
        if not source.exists():
            skipped.append((name, "no RA temperate source"))
        elif target.exists():
            skipped.append((name, "already converted from TD"))
        else:
            target.write_bytes(source.read_bytes())
            copied.append(name)

    (out_dir / "desert.pal").write_bytes(ra_palette)
    manifest = ["desert.pal"] + sorted(p.name for p in out_dir.glob("*.des"))
    (out_dir / "desert.manifest").write_text("\n".join(manifest) + "\n")

    print(f"converted from TD: {len(converted)}")
    print(f"copied from RA temperate (fallback): {len(copied)} -> {copied}")
    print(f"skipped: {len(skipped)}")
    for name, reason in skipped:
        print(f"  skip {name}: {reason}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
