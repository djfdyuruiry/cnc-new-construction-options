using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;

using CNC.NCO.Launcher.Model;

namespace CNC.NCO.Launcher.Util;

/// <summary>
/// Extracts raw (ADD) entries from a Pocket Soft RTPatch Professional 3.00
/// .rtp patch file, streamed from the open ISO disc image.
///
/// File layout (see docs/rtp/README.md):
///   30-byte header: u16 magic 0x2a4b, u16 version (<= 0x12c), u16 flags,
///   then unknown fixed fields ending at offset 30.
///   Optional comment block (present when flags &amp; 0x0100): u16 count,
///   then that many length-prefixed strings (length includes the NUL).
///   Entries follow. ADD payloads are stored verbatim; MODIFY payloads are
///   deltas and are not supported here.
///
/// Two ADD entry families are recognised:
///   41 24 ... - fixed 41-byte header, three identical u32 size fields,
///               14-byte filename field.
///   e2 02 01  - fixed 31-byte short header, three identical u32 sizes,
///               14-byte filename field.
/// After the fixed header there is either a 14-byte block (header is
/// fixed + 14) or a 20-byte block followed by a trailing record
/// "00 00 len name NUL" (header is fixed + 20 + 4 + name length).
/// The correct header length is the one whose start + header + size
/// lands exactly on the next entry start or on the 2-byte EOF tail.
/// </summary>
public class RtpPatchFileExtractor : IDisposable
{
  private const ushort Magic = 0x2a4b;
  private const ushort MaxVersion = 0x12c;
  private const int HeaderSize = 30;
  private const int EntryFixedSize41 = 41;
  private const int EntryFixedSizeE2 = 31;

  public string Name { get; }
  public RtpPatchFileHeader Header { get; }
  public IReadOnlyList<string> Comments { get; }
  public IEnumerable<string> Contents => Index.Keys;

  private readonly Dictionary<string, RtpPatchFileEntry> Index;
  private readonly Dictionary<string, RtpPatchEntryKind> NonAddEntries;
  private readonly Stream Stream;
  private readonly long StreamLength;

  public RtpPatchFileExtractor(Stream stream, string filename)
  {
    Name = filename;
    Stream = stream;

    if (!Stream.CanSeek)
    {
      throw new InvalidDataException("RTP patch stream must be seekable");
    }

    StreamLength = Stream.Length;

    try
    {
      Header = ParseHeader(out var comments);
      Comments = comments;
      Index = BuildIndex(out NonAddEntries);
    }
    catch
    {
      Dispose();
      throw;
    }
  }

  public Stream? GetStream(string filename)
  {
    if (!Index.TryGetValue(filename, out var entry))
    {
      // A name that only appears as a non-ADD entry is a different failure
      // from "not in this patch": say so instead of reporting it as absent.
      if (NonAddEntries.TryGetValue(filename, out var kind))
      {
        throw new InvalidDataException(
          $"'{filename}' is a {kind} entry in the RTP patch, not an ADD entry - " +
          "its payload cannot be extracted"
        );
      }

      return null;
    }

    Stream.Seek(entry.Offset, SeekOrigin.Begin);

    var ret = new MemoryStream((int)entry.Length);
    var buffer = new byte[Math.Min(81920, Math.Max(1, entry.Length))];
    long remaining = entry.Length;
    while (remaining > 0)
    {
      int read = Stream.Read(buffer, 0, (int)Math.Min(buffer.Length, remaining));
      if (read <= 0)
      {
        throw new EndOfStreamException($"RTP patch stream ended early while reading {filename}");
      }

      ret.Write(buffer, 0, read);
      remaining -= read;
    }

    ret.Seek(0, SeekOrigin.Begin);
    return ret;
  }

  public bool Contains(string filename) => Index.ContainsKey(filename);

  public void Dispose()
  {
    GC.SuppressFinalize(this);
    Stream.Dispose();
  }

  private RtpPatchFileHeader ParseHeader(out List<string> comments)
  {
    Stream.Seek(0, SeekOrigin.Begin);

    var head = new byte[HeaderSize];
    ReadExact(Stream, head);

    ushort magic = BitConverter.ToUInt16(head, 0);
    if (magic != Magic)
    {
      throw new InvalidDataException($"bad RTP magic 0x{magic:x4} (expected 0x{Magic:x4})");
    }

    ushort version = BitConverter.ToUInt16(head, 2);
    if (version > MaxVersion)
    {
      throw new InvalidDataException($"RTP version 0x{version:x4} exceeds 0x{MaxVersion:x4}");
    }

    ushort flags = BitConverter.ToUInt16(head, 4);

    comments = new List<string>();
    if ((flags & 0x0100) != 0)
    {
      var countBuffer = new byte[2];
      ReadExact(Stream, countBuffer);
      int count = BitConverter.ToUInt16(countBuffer, 0);
      for (int i = 0; i < count; i++)
      {
        int len = Stream.ReadByte();
        if (len <= 0)
        {
          break;
        }

        var line = new byte[len];
        ReadExact(Stream, line);
        // Length includes the terminating NUL.
        comments.Add(Encoding.ASCII.GetString(line, 0, len - 1));
      }
    }

    return new RtpPatchFileHeader(version, flags);
  }

  private sealed record Candidate(long Start, RtpPatchEntryKind Kind, int FixedSize);

  private Dictionary<string, RtpPatchFileEntry> BuildIndex(out Dictionary<string, RtpPatchEntryKind> nonAddEntries)
  {
    nonAddEntries = new Dictionary<string, RtpPatchEntryKind>(StringComparer.OrdinalIgnoreCase);
    var starts = new List<Candidate>();

    Stream.Seek(0, SeekOrigin.Begin);
    long pos = 0;
    int b;
    while ((b = Stream.ReadByte()) != -1)
    {
      if (b == 0x41)
      {
        if (IsEntry41(pos))
        {
          // High nibble is the action: 2 = ADD, 3 = DELETE, 4 = MODIFY.
          var kind = (ReadByteAt(pos + 1) >> 4) switch
          {
            2 => RtpPatchEntryKind.Add,
            3 => RtpPatchEntryKind.Delete,
            4 => RtpPatchEntryKind.Modify,
            _ => RtpPatchEntryKind.Add
          };
          starts.Add(new Candidate(pos, kind, EntryFixedSize41));
        }
      }
      else if (b == 0xe2)
      {
        if (IsEntryE2(pos))
        {
          starts.Add(new Candidate(pos, RtpPatchEntryKind.Add, EntryFixedSizeE2));
        }
      }

      // Candidate checks seek the stream for look-ahead; resume the scan here.
      Stream.Seek(pos + 1, SeekOrigin.Begin);
      pos++;
    }

    var result = new Dictionary<string, RtpPatchFileEntry>(StringComparer.OrdinalIgnoreCase);
    foreach (var start in starts)
    {
      if (start.Kind != RtpPatchEntryKind.Add)
      {
        // DELETE / MODIFY payloads are not raw files. Record DELETE names
        // (filename at +13 for the 41 form) so GetStream can report them
        // honestly instead of claiming the file is absent. MODIFY filename
        // positions are not reliably decoded, so they are not recorded.
        if (start.Kind == RtpPatchEntryKind.Delete && start.FixedSize == EntryFixedSize41)
        {
          string deleteName = AsciiField(ReadAt(start.Start, EntryFixedSize41), 13, 14);
          if (deleteName.Length > 0 && IsValidFileName(deleteName))
          {
            nonAddEntries[deleteName] = RtpPatchEntryKind.Delete;
          }
        }

        continue;
      }

      int headerLength = ChooseHeaderLength(start);
      if (headerLength < 0)
      {
        continue;
      }

      var head = ReadAt(start.Start, start.FixedSize);
      uint size = ReadUInt32(head, start.FixedSize == EntryFixedSize41 ? 13 : 3);
      long payloadStart = start.Start + headerLength;
      if (payloadStart < 0 || payloadStart + size > StreamLength)
      {
        continue;
      }

      string name = AsciiField(head, start.FixedSize == EntryFixedSize41 ? 21 : 11, 14);
      if (name.Length == 0)
      {
        continue;
      }

      // Use index syntax to overwrite any duplicate entries with the last value
      result[name] = new RtpPatchFileEntry(payloadStart, size);
    }

    result.TrimExcess();
    return result;
  }

  // Strict prefix pattern: 41, u16 zero, 8 zero bytes, 0x01 at +12.
  private bool IsEntry41(long pos)
  {
    if (pos + EntryFixedSize41 > StreamLength)
    {
      return false;
    }

    var head = ReadAt(pos, EntryFixedSize41);
    if (head[2] != 0 || head[3] != 0 || head[12] != 0x01)
    {
      return false;
    }

    for (int i = 4; i < 12; i++)
    {
      if (head[i] != 0)
      {
        return false;
      }
    }

    // High nibble is the action: 2 = ADD, 3 = DELETE, 4 = MODIFY.
    return (head[1] >> 4) is 2 or 3 or 4;
  }

  // The 3-byte prefix false-positives inside payloads, so require the
  // three identical size fields, a printable filename and a known u16.
  private bool IsEntryE2(long pos)
  {
    if (pos + EntryFixedSizeE2 > StreamLength)
    {
      return false;
    }

    var head = ReadAt(pos, EntryFixedSizeE2);
    if (head[1] != 0x02 || head[2] != 0x01)
    {
      return false;
    }

    uint size = ReadUInt32(head, 3);
    if (ReadUInt32(head, 7) != size || ReadUInt32(head, 27) != size)
    {
      return false;
    }

    ushort marker = BitConverter.ToUInt16(head, 25);
    if (marker is not (0x0000 or 0x0020))
    {
      return false;
    }

    string name = AsciiField(head, 11, 14);
    return name.Length > 0 && IsValidFileName(name);
  }

  private int ChooseHeaderLength(Candidate candidate)
  {
    if (candidate.Start + candidate.FixedSize > StreamLength)
    {
      return -1;
    }

    var head = ReadAt(candidate.Start, candidate.FixedSize);
    int sizeOffset = candidate.FixedSize == EntryFixedSize41 ? 13 : 3;
    int nameOffset = candidate.FixedSize == EntryFixedSize41 ? 21 : 11;
    uint size = ReadUInt32(head, sizeOffset);
    // Third size follows the 14-byte filename and a u16, at nameOffset + 16.
    if (ReadUInt32(head, sizeOffset + 4) != size || ReadUInt32(head, nameOffset + 16) != size)
    {
      return -1; // the three size fields agree on every observed ADD
    }

    string name = AsciiField(head, nameOffset, 14);
    if (name.Length == 0 || !IsValidFileName(name))
    {
      return -1;
    }

    int[] lengths =
    [
      candidate.FixedSize + 14,
      candidate.FixedSize + 20 + 4 + name.Length
    ];
    foreach (int headerLength in lengths)
    {
      long end = candidate.Start + headerLength + size;
      if (end != StreamLength - 2 && !IsEntryStartAt(end))
      {
        continue;
      }

      if (headerLength == lengths[1] && !TrailingRecordMatches(candidate.Start + candidate.FixedSize + 20, name))
      {
        continue;
      }

      return headerLength;
    }

    return -1;
  }

  // True when a new entry (or a HISTORY block) starts at offset: the
  // strict 41 prefix, an e2/e3/e4 short prefix, or the HISTORY marker.
  private bool IsEntryStartAt(long pos)
  {
    if (pos < 0 || pos >= StreamLength)
    {
      return false;
    }

    byte first = (byte)ReadByteAt(pos);
    switch (first)
    {
      case 0x41:
        return IsEntry41(pos);
      case 0xe2:
      case 0xe3:
      case 0xe4:
        return pos + 2 < StreamLength && ReadByteAt(pos + 1) == 0x02;
      case 0x06:
        return pos + 3 < StreamLength
          && ReadAt(pos, 4).SequenceEqual(new byte[] { 0x06, 0x50, 0x20, 0x00 });
      default:
        return false;
    }
  }

  private bool TrailingRecordMatches(long recordPos, string name)
  {
    int recordLength = 2 + 1 + name.Length + 1;
    if (recordPos + recordLength > StreamLength)
    {
      return false;
    }

    var record = ReadAt(recordPos, recordLength);
    return record[0] == 0
      && record[1] == 0
      && record[2] == (byte)(name.Length + 1)
      && Encoding.ASCII.GetString(record, 3, name.Length) == name
      && record[record.Length - 1] == 0;
  }

  private static bool IsValidFileName(string name)
  {
    foreach (char c in name)
    {
      if (!char.IsLetterOrDigit(c) && c is not ('.' or '-' or '_'))
      {
        return false;
      }
    }

    return true;
  }

  private static string AsciiField(byte[] head, int offset, int length) =>
    Encoding.ASCII.GetString(head, offset, length).Split('\0')[0];

  private static uint ReadUInt32(byte[] buffer, int offset) => BitConverter.ToUInt32(buffer, offset);

  private byte[] ReadAt(long offset, int count)
  {
    Stream.Seek(offset, SeekOrigin.Begin);
    var buffer = new byte[count];
    ReadExact(Stream, buffer);
    return buffer;
  }

  private int ReadByteAt(long offset)
  {
    Stream.Seek(offset, SeekOrigin.Begin);
    return Stream.ReadByte();
  }

  private static void ReadExact(Stream stream, byte[] buffer)
  {
    int offset = 0;
    while (offset < buffer.Length)
    {
      int read = stream.Read(buffer, offset, buffer.Length - offset);
      if (read <= 0)
      {
        throw new EndOfStreamException("unexpected end of RTP patch stream");
      }

      offset += read;
    }
  }
}
