#!/usr/bin/env python3
"""Generate Tiberian Dawn's SNOW theatre mix from Red Alert's snow theatre.

Ports RA snow data into TD container formats, following the same principle
as tools/ra_desert_mix/generate_desert_mix.py (in reverse):

- Icon sets: only converted where the RA snow shape and the TD shape have
  identical structure (cell count, unique-image count and Map). Pixels are
  remapped RA palette -> TD snow palette by nearest colour, and the result
  is written as a 32-byte TD icon set.
- Keyframe SHPs (terrain, smudges, theatre-specific buildings): frames are
  decoded to raw pixels, remapped, and re-encoded all-keyframe.
- Shapes with no RA snow counterpart that TD needs (winter-only shapes,
  walls, GUN/SAM) are copied from TD's winter/conquer mixes, whose
  palettes are byte-identical to TD's snow palette. V20-V37 are desert-only
  civilian buildings and are deliberately not generated for SNOW.
- The s*.mrf fading tables are copied from winter.mix (renamed w* -> s*):
  snow.pal is byte-identical to winter.pal, and the winter and temperate
  tables are byte-identical to each other.
- RA snow shores with no structural TD equivalent (SH01-SH04, SH07, SH08,
  SH10-SH18, SH32-SH35) become new TD types (IniNames SS01, SS02, SS03,
  SS04, SS07, SS08, SS10-SS18, SS32-SS35) with Land/AltLand/slope derived
  from the RA ColorMap.

Only shapes whose conversion is verified (structural match for icon sets,
successful decode/re-encode for SHPs) are written. The printed summary
lists what was converted, copied, or skipped.
"""

import argparse
import re
import struct
import sys
from collections import Counter
from pathlib import Path

HEADER_SIZE = 14  # KeyFrameHeaderType
ICON_PIXEL_SIZE = 24 * 24
TD_ICONSET_REMAPS = 219873279  # constant bitfield present in TD icon sets

# Keyframe shapes converted from RA snow: terrain and smudges.
KEYFRAME_FROM_RA = {
    "t01", "t02", "t03", "t05", "t06", "t07", "t08", "t10", "t11", "t12",
    "t13", "t14", "t15", "t16", "t17",
    "tc01", "tc02", "tc03", "tc04", "tc05",
    "cr1", "cr2", "cr3", "cr4", "cr5", "cr6",
    "sc1", "sc2", "sc3", "sc4", "sc5", "sc6",
    "bib1", "bib2", "bib3",
    "v01", "v02", "v03", "v04", "v05", "v06", "v07", "v08", "v09", "v10",
    "v11", "v12", "v13", "v14", "v15", "v16", "v17", "v18",
}

# Shapes copied verbatim from TD winter (palette is byte-identical to snow).
# Templates are handled in step 1 (RA structural conversion, then winter
# fallback); this list is for the remaining keyframe shapes.
WINTER_FALLBACKS = {"split2", "split3"}

# Shapes copied verbatim from TD conquer.mix (walls, GUN, SAM).
CONQUER_FALLBACKS = {"sbag", "cycl", "brik", "barb", "wood", "gun", "sam"}

# RA snow shores with no structural TD equivalent, as new TD types.
# New IniName -> RA IniName. Width, height, Land, AltLand and slope are
# derived from the RA ColorMap by derive_snow_shore(); see step 2 in main().
EXTRA_SNOW_SHORES = {
    "SS01": "SH01", "SS02": "SH02", "SS03": "SH03", "SS04": "SH04",
    "SS07": "SH07", "SS08": "SH08",
    "SS10": "SH10", "SS11": "SH11", "SS12": "SH12", "SS13": "SH13",
    "SS14": "SH14", "SS15": "SH15", "SS16": "SH16", "SS17": "SH17",
    "SS18": "SH18",
    "SS32": "SH32", "SS33": "SH33", "SS34": "SH34", "SS35": "SH35",
}

# Tie-break order when ColorMap land counts are equal.
LAND_PRIORITY = {"LAND_WATER": 0, "LAND_BEACH": 1, "LAND_CLEAR": 2, "LAND_ROCK": 3, "LAND_ROAD": 4}


def derive_snow_shore(ra_icon):
    """Derive (width, height, land, altland, slope) for a new snow shore type.

    TD templates have only Land and AltLand, so a shore is encoded as
    Land=WATER with AltLand the most common non-water ColorMap land
    (ties broken by LAND_PRIORITY), and slope lists every non-blank
    non-water logical cell index (row-major), matching
    CellClass::Recalc_Attributes, which compares TIcon against the
    slope table. Without any water cells, Land/AltLand are simply the
    two most common lands. (TD has no RIVER/ROUGH, so those ColorMap
    values map to WATER/CLEAR respectively.)
    """
    counts = Counter(COLOR_TO_LAND[cm] for cm, mp in zip(ra_icon[6], ra_icon[5]) if mp != 255)
    if "LAND_WATER" in counts:
        land = "LAND_WATER"
        non_water = [l for l in counts if l != land]
        altland = sorted(non_water, key=lambda l: (-counts[l], LAND_PRIORITY[l]))[0]
        slope = [i for i, (cm, mp) in enumerate(zip(ra_icon[6], ra_icon[5]))
                 if mp != 255 and COLOR_TO_LAND[cm] != land]
    else:
        ordered = sorted(counts, key=lambda l: (-counts[l], LAND_PRIORITY[l]))
        land, altland = ordered[0], ordered[1]
        slope = [i for i, (cm, mp) in enumerate(zip(ra_icon[6], ra_icon[5]))
                 if mp != 255 and COLOR_TO_LAND[cm] == altland]
    return ra_icon[7], ra_icon[8], land, altland, slope

# RA ColorMap control-colour -> TD LandType (TD has no RIVER/ROUGH, so
# those map to the closest TD equivalents).
COLOR_TO_LAND = {
    0: "LAND_CLEAR", 1: "LAND_CLEAR", 2: "LAND_CLEAR", 3: "LAND_CLEAR",
    4: "LAND_CLEAR", 5: "LAND_CLEAR", 6: "LAND_BEACH", 7: "LAND_CLEAR",
    8: "LAND_ROCK", 9: "LAND_ROAD", 10: "LAND_WATER", 11: "LAND_WATER",
    12: "LAND_CLEAR", 13: "LAND_CLEAR", 14: "LAND_CLEAR", 15: "LAND_CLEAR",
}


# ------------------------------------------------------------- LCW -----

def lcw_decompress(src, length):
    out = bytearray(); p = 0
    while len(out) < length:
        op = src[p]; p += 1
        if not (op & 0x80):
            count = min((op >> 4) + 3, length - len(out))
            start = len(out) - (src[p] + ((op & 0x0F) << 8)); p += 1
            for _ in range(count):
                out.append(out[start]); start += 1
        elif not (op & 0x40):
            if op == 0x80:
                break
            count = min(op & 0x3F, length - len(out))
            out += src[p:p + count]; p += count
        elif op == 0xFE:
            count = min(src[p] + (src[p + 1] << 8), length - len(out)); p += 2
            out += bytes([src[p]]) * count; p += 1
        elif op == 0xFF:
            count = min(src[p] + (src[p + 1] << 8), length - len(out)); p += 2
            start = src[p] + (src[p + 1] << 8); p += 2
            for _ in range(count):
                out.append(out[start]); start += 1
        else:
            count = min((op & 0x3F) + 3, length - len(out))
            start = src[p] + (src[p + 1] << 8); p += 2
            for _ in range(count):
                out.append(out[start]); start += 1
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
    """Return (width, height, count, icons_off, unique_count, map_bytes, color_map, map_width, map_height) or None."""
    if len(data) < 40:
        return None
    width, height, count, _alloc, mw, mh, size, icons, _pal, _remaps, _trans, _cm, map_off = struct.unpack_from(
        "<HHHHHH7i", data, 0)
    if icons != 0x28 or size != len(data) or width != 24 or height != 24:
        return None
    trans_off, cm_off = struct.unpack_from("<2i", data, 28)
    return width, height, count, icons, (trans_off - icons) // ICON_PIXEL_SIZE, data[map_off:map_off + count], data[cm_off:cm_off + count], mw, mh


def write_td_iconset(unique_pixels, map_bytes, unique_count):
    """Build a 32-byte TD icon set from unique image bytes and a Map table."""
    pixels = bytes(unique_pixels)
    map_off = 32 + len(pixels)
    trans_off = map_off + len(map_bytes)
    size = trans_off + unique_count
    header = struct.pack("<HHHH6i", 24, 24, len(map_bytes), 0, size, 32, 0, TD_ICONSET_REMAPS, trans_off, map_off)
    return header + pixels + bytes(map_bytes) + bytes(unique_count)


def build_remap_table(src_pal, dst_pal):
    """Nearest-colour index remap; index 0 (transparency) stays fixed."""
    def rgb(pal, i):
        return (pal[i * 3], pal[i * 3 + 1], pal[i * 3 + 2])

    table = bytearray(256)
    for i in range(256):
        if i == 0:
            table[i] = 0
            continue
        sr, sg, sb = rgb(src_pal, i)
        best, best_dist = 0, None
        for j in range(256):
            dr, dg, db = sr - rgb(dst_pal, j)[0], sg - rgb(dst_pal, j)[1], sb - rgb(dst_pal, j)[2]
            dist = dr * dr + dg * dg + db * db
            if best_dist is None or dist < best_dist:
                best, best_dist = j, dist
        table[i] = best
    return bytes(table)


# --------------------------------------------------------- TD cdata -----

def parse_td_snow_templates(cdata_path):
    """Extract TD templates flagged THEATERF_SNOW.

    Returns {IniName.lower(): (width, height, land, altland, slope_name)}.
    """
    text = Path(cdata_path).read_text()
    pattern = re.compile(
        r"static TemplateTypeClass const\s+(\w+)\s*\(\s*(\w+)\s*,\s*([^,]+?)\s*,\s*\"([^\"]*)\"\s*,\s*\"([^\"]*)\"\s*,\s*TXT_\w+\s*,\s*"
        r"(LAND_\w+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*(LAND_\w+)\s*,\s*"
        r"(?:\(char const\*\)(\w+)|NULL)\)\s*;", re.S)
    templates = {}
    for _name, _tpl, flags, ini, _image, land, width, height, altland, slope in pattern.findall(text):
        if "THEATERF_SNOW" in flags:
            templates[ini.lower()] = (int(width), int(height), land, altland, slope)
    return templates


def find_td_reference(td_dirs, ini_name):
    """Find a TD icon set for ini_name in winter, then temperate, then desert."""
    for directory, suffix in td_dirs:
        candidate = Path(directory) / f"{ini_name.lower()}.{suffix}"
        if candidate.exists():
            return candidate.read_bytes()
    return None


# -------------------------------------------------------------- main -----

def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--ra-snow-dir", required=True, help="directory of extracted RA snow.mix (*.sno)")
    parser.add_argument("--ra-pal", required=True, help="RA shared palette (SNOW.PAL == TEMPERAT.PAL)")
    parser.add_argument("--td-winter-dir", required=True, help="directory of extracted TD winter.mix (*.win)")
    parser.add_argument("--td-desert-dir", required=True, help="directory of extracted TD desert.mix (*.des)")
    parser.add_argument("--td-temperat-dir", required=True, help="directory of extracted TD temperat.mix (*.tem)")
    parser.add_argument("--td-conquer-dir", required=True, help="directory of extracted TD conquer.mix (*.shp)")
    parser.add_argument("--td-pal", required=True, help="TD snow.pal (identical to winter.pal)")
    parser.add_argument("--td-cdata", required=True, help="TD cdata.cpp, for SNOW-flagged template data")
    parser.add_argument("--out", required=True, help="output directory for *.sno, snow.pal, manifest")
    args = parser.parse_args()

    ra_pal = Path(args.ra_pal).read_bytes()
    td_pal = Path(args.td_pal).read_bytes()
    if len(ra_pal) != 768 or len(td_pal) != 768:
        sys.exit("palettes must be 768 bytes")
    table_ra_td = build_remap_table(ra_pal, td_pal)

    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)

    converted, copied, skipped = [], [], []

    def ra_snow_path(ini):
        """RA snow files zero-pad numeric suffixes (SH5 -> sh05.sno)."""
        direct = Path(args.ra_snow_dir) / f"{ini.lower()}.sno"
        if direct.exists():
            return direct
        m = re.match(r"^([a-z]+)(\d+)$", ini.lower())
        if m:
            padded = Path(args.ra_snow_dir) / f"{m.group(1)}{int(m.group(2)):02d}.sno"
            if padded.exists():
                return padded
        return None

    # 1. SNOW-flagged templates: structural conversion from RA snow, falling
    #    back to a verbatim winter copy (palette is byte-identical to snow)
    #    when RA's shape is a different construction.
    td_ref_dirs = [(args.td_winter_dir, "win"), (args.td_temperat_dir, "tem"), (args.td_desert_dir, "des")]
    for ini, (width, height, land, altland, slope) in sorted(parse_td_snow_templates(args.td_cdata).items()):
        if ini.upper() in EXTRA_SNOW_SHORES:
            continue  # handled in step 2 from the RA shape directly
        target = out_dir / f"{ini}.sno"
        ra_path = ra_snow_path(ini)
        reference = find_td_reference(td_ref_dirs, ini)
        td_icon = parse_td_iconset(reference) if reference is not None else None
        ra_icon = parse_ra_iconset(ra_path.read_bytes()) if ra_path is not None else None
        if ra_icon is not None and td_icon is not None and ra_icon[:3] == td_icon[:3] \
                and ra_icon[4] == td_icon[4] and ra_icon[5] == td_icon[5]:
            unique = ra_icon[4]
            pixels = bytes(table_ra_td[b] for b in ra_path.read_bytes()[ra_icon[3]:ra_icon[3] + unique * ICON_PIXEL_SIZE])
            target.write_bytes(write_td_iconset(pixels, ra_icon[5], unique))
            converted.append(ini)
            continue
        # Same unique images, but RA's Map has extra trailing entries (RA
        # CLEAR1 has 20 logical slots over the same 16 unique images TD
        # uses). TD's Map is a prefix of RA's, so the unique images line
        # up one-to-one and RA's snow art can be used with TD's Map.
        if ra_icon is not None and td_icon is not None and ra_icon[4] == td_icon[4] \
                and len(td_icon[5]) <= len(ra_icon[5]) and ra_icon[5][:len(td_icon[5])] == td_icon[5]:
            unique = ra_icon[4]
            pixels = bytes(table_ra_td[b] for b in ra_path.read_bytes()[ra_icon[3]:ra_icon[3] + unique * ICON_PIXEL_SIZE])
            target.write_bytes(write_td_iconset(pixels, td_icon[5], unique))
            converted.append(ini)
            continue
        winter = Path(args.td_winter_dir) / f"{ini.lower()}.win"
        if winter.exists():
            target.write_bytes(winter.read_bytes())
            copied.append(ini)
        elif ra_path is None:
            skipped.append((ini, "no RA snow counterpart and no winter version"))
        else:
            skipped.append((ini, f"structure mismatch: RA {ra_icon[:3]} unique={ra_icon[4]} "
                                 f"vs TD {td_icon[:3]} unique={td_icon[4]}"))

    # 2. New types: RA snow shores with no structural TD equivalent.
    for new_ini, ra_ini in sorted(EXTRA_SNOW_SHORES.items()):
        target = out_dir / f"{new_ini.lower()}.sno"
        ra_path = Path(args.ra_snow_dir) / f"{ra_ini.lower()}.sno"
        if not ra_path.exists():
            skipped.append((new_ini, "RA snow shape missing"))
            continue
        ra_icon = parse_ra_iconset(ra_path.read_bytes())
        if ra_icon is None:
            skipped.append((new_ini, "not an icon set"))
            continue
        width, height, land, altland, slope = derive_snow_shore(ra_icon)
        print(f"  new type {new_ini} from {ra_ini}: {width}x{height} {land} alt {altland} slope={slope}")
        unique = ra_icon[4]
        pixels = bytes(table_ra_td[b] for b in ra_path.read_bytes()[ra_icon[3]:ra_icon[3] + unique * ICON_PIXEL_SIZE])
        target.write_bytes(write_td_iconset(pixels, ra_icon[5], unique))
        converted.append(new_ini.lower())

    # 3. Keyframe shapes from RA snow (terrain, smudges, buildings V01-V18).
    for name in sorted(KEYFRAME_FROM_RA):
        target = out_dir / f"{name}.sno"
        source = Path(args.ra_snow_dir) / f"{name}.sno"
        if not source.exists():
            skipped.append((name, "RA snow shape missing"))
            continue
        try:
            width, height, frames = decode_shape(source.read_bytes())
        except Exception as exc:
            skipped.append((name, f"decode failed: {exc}"))
            continue
        result = encode_shape(width, height, [bytes(table_ra_td[b] for b in frame) for frame in frames])
        if decode_shape(result)[2] != [bytes(table_ra_td[b] for b in frame) for frame in frames]:
            skipped.append((name, "round-trip verification failed"))
            continue
        target.write_bytes(result)
        converted.append(name)

    # 4. Winter fallbacks: palette is byte-identical to snow, copy verbatim.
    for name in sorted(WINTER_FALLBACKS):
        target = out_dir / f"{name}.sno"
        source = Path(args.td_winter_dir) / f"{name}.win"
        if not source.exists():
            skipped.append((name, "TD winter shape missing"))
        elif target.exists():
            skipped.append((name, "already converted"))
        else:
            target.write_bytes(source.read_bytes())
            copied.append(name)

    # 5. Conquer.mix fallbacks (walls, GUN, SAM): palette is byte-identical.
    for name in sorted(CONQUER_FALLBACKS):
        target = out_dir / f"{name}.sno"
        source = Path(args.td_conquer_dir) / f"{name}.shp"
        if not source.exists():
            skipped.append((name, "TD conquer shape missing"))
        elif target.exists():
            skipped.append((name, "already converted"))
        else:
            target.write_bytes(source.read_bytes())
            copied.append(name)

    # 6. Fading tables: _RETRIEVE builds read s*.mrf from the theatre mix.
    #    snow.pal is byte-identical to winter.pal (and the winter/temperate
    #    tables are byte-identical), so copy winter's tables renamed w* -> s*.
    for source in sorted(Path(args.td_winter_dir).glob("w*.mrf")):
        target = out_dir / ("s" + source.name[1:])
        target.write_bytes(source.read_bytes())
        copied.append(target.name)

    (out_dir / "snow.pal").write_bytes(td_pal)
    manifest = (["snow.pal"]
                + sorted(p.name for p in out_dir.glob("*.sno"))
                + sorted(p.name for p in out_dir.glob("*.mrf")))
    (out_dir / "snow.manifest").write_text("\n".join(manifest) + "\n")

    print(f"converted from RA snow: {len(converted)}")
    print(f"copied verbatim (winter/conquer): {len(copied)} -> {copied}")
    print(f"skipped: {len(skipped)}")
    for name, reason in skipped:
        print(f"  skip {name}: {reason}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
