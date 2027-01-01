# RTPatch `.rtp` patch file format

This document describes the `.rtp` patch file format produced by Pocket
Soft's RTPatch Professional 3.00 patcher. All integers are little-endian
unless stated otherwise. Parts of the format that are not established
are marked **unknown** or **unverified**.

## Header (30 bytes)

| Offset | Size | Meaning | Observed |
|--------|------|---------|----------|
| 0 | u16 | Magic, must be `0x2a4b` | `0x2a4b` |
| 2 | u16 | Version. Patcher rejects values above `0x12c`. | `0x012c` |
| 4 | u16 | Flags. Individual bit meanings are **unknown**, except as noted below. | `0x90e4`, `0x95e6` |
| 6 | u32 | Read by the patcher only when version != `0xd2` **and** bit 7 of the flags high byte is set. Meaning **unknown**. | `0x00000000`, `0x00010000` |
| 10 | u16 | Meaning **unknown**. | `0x0020` |
| 12 | u32 | Meaning **unknown**. | `0x00251543`, `0x0052917e` |
| 16 | u32 | Meaning **unknown**. | `0x0068e713`, `0x00e2ffa6` |
| 20 | u16 | Meaning **unknown**. | `0x0000` |
| 22 | 8 bytes | Reserved, all zero in observed samples. | zeros |

Flag bits observed in the patcher:

- Bit 7 of the flags **high** byte gates the conditional u32 at offset 6.
- Bit 7 of the flags **low** byte is copied to a global flag. Its purpose
  is **unknown**.
- Bit 0 of the flags low byte gates a call to a print routine. What it
  controls is **unverified**.

## Comment block (optional)

Present in some files, absent in others. Correlation with flag `0x0100`
is observed but **not proven**; treat it as the working rule:

- u16 count of comment lines.
- That many length-prefixed strings: a u8 length byte followed by that
  many bytes, **including the terminating NUL**. The length byte counts
  the NUL, so a line of `n` visible characters is stored as length
  `n + 1`.

The block ends immediately before the first entry.

## Entries

Entries follow the header (and comment block, if present). The action
kind is encoded in the entry prefix: the high nibble of the flag byte,
where present, is `2` = ADD, `3` = DELETE, `4` = MODIFY (low nibble `4`
in all observed cases).

### `0x41` entry prefix

| Offset | Size | Meaning |
|--------|------|---------|
| 0 | u8 | `0x41` |
| 1 | u8 | Kind: `0x24` = ADD, `0x34` = DELETE, `0x44` = MODIFY (other values not seen) |
| 2 | u16 | Zero in observed samples |
| 4 | 8 bytes | Zero in all observed entries. Meaning **unknown** (possibly an empty old-name field) |
| 12 | u8 | `0x01` in all observed entries. Meaning **unknown** |

Short prefixes for the same bodies also occur:

- `e2 02 01` for ADD and `e3 02 01` for DELETE. The `e3` form carries
  the filename and a u32 (apparently the old file size) with no size
  pair. The short ADD form has a 31-byte fixed header (two size u32s, a
  14-byte filename field, a u16, then a third size u32), where the `41`
  form has a 41-byte fixed header.

### ADD entries (`0x24` / `e2 02 01`)

- Three u32 size fields are identical and equal the payload length in
  every observed ADD (at +13, +17 and +37 for the `41` form; at +3, +7
  and +27 for the `e2` form). Which one the patcher uses is
  **unverified**.
- Filename: 14-byte NUL-padded field (+21 for `41`, +11 for `e2`).
- u16 after the filename: `0x0020` or `0x0000`. Meaning **unknown**.
- Variable block after the fixed header, in one of two observed shapes:
  - **14 bytes**, payload starts at fixed size + 14.
  - **20 bytes**, followed by a trailing record `00 00 <len> <name> NUL`
    where `<len>` is the filename length plus one; payload starts at
    fixed size + 20 + 4 + name length.
- Payload: stored **verbatim**. No decompression is needed for ADD
  entries.

The contents of the 14/20-byte block and the trailing record are
**unknown**. An extractor can pick the header shape whose
`start + header length + size` lands exactly on the next entry start or
on the 2-byte EOF tail.

### DELETE entries (`0x34` / `e3 02 01`)

- Filename: 14-byte NUL-padded field at +13 for the `41` form.
- u16 at +27, then u32 at +29. Meanings **unknown**.
- Then a 20-byte block and a trailing `00 00 <len> <name> NUL` record.
  What follows a DELETE entry is **not fully mapped**.

### MODIFY entries

MODIFY entries share the ADD body shape (two identical u32 sizes, a
14-byte filename field, u16, u32, a 14- or 20-byte block, a trailing
`00 00 <len> <name> NUL` record, then payload), but their header is
longer and contains a second header copy (old file and new file). By
entry-span arithmetic against the next entry start, MODIFY headers
measure 93-126 bytes. The payload is a delta, not the new file. The
delta encoding itself is **unknown**.

Observed MODIFY prefixes:

- `41 44 00 00` + 8 zero bytes + `09 00 01` (plus an extra `01` byte in
  the first observed entry), then the two sizes.
- `e4 02 09 00 01`, then the two sizes. Some entries then carry a
  10-byte field before the filename; the first entry in a group instead
  carries an extra `01` byte. The exact sub-layout of the remainder is
  **not fully decoded**.

### HISTORY blocks

The 4-byte marker `06 50 20 00` introduces a block of:

- one or more `<len> <name> NUL` records (length includes the NUL)
- a u32
- `02 00`, then zero padding to a 4-byte boundary

What the records link (old/new file versions, checksums) is **not fully
decoded**.

### RENAME

No RENAME entries have been found in observed samples (no `0x54` flag,
no short-form prefix). If RENAME exists in the format it is unused by
those samples.

## Known limitations

- `MODIFY` header sub-layout (the second header copy and the
  10-byte / extra-`01` variants): **not fully decoded**.
- `MODIFY` delta encoding: **unknown**.
- `HISTORY` block semantics: **not fully decoded**.
- Header fields at offsets 6, 10, 12, 16, 20 and most flag bits:
  **unknown**.
- The 14/20-byte block after ADD/DELETE headers: **unknown**.
- Some patches ship companion files describing the patch (expected
  target file dates/times, a human-readable manifest of actions, sizes
  and percent-reduced). Their formats are not described here.

---

[^1]: Implementation: the NCO launcher extracts ADD entries from `.rtp`
    files streamed out of ISO disc images with
    [`RtpPatchFileExtractor`](../../launcher/Util/RtpPatchFileExtractor.cs);
    see the [launcher README](../../launcher/README.md) for how the
    extraction is configured.
