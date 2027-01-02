using System;
using System.IO;
using System.Threading;
using System.Threading.Tasks;

namespace CNC.NCO.Launcher.Util;

/// <summary>
/// EXPERIMENTAL: minimal reader for plain-format Westwood
/// MIX archives (the kind found on the DOS discs). The index is a
/// 6-byte header (u16 count, u32 data size) followed by 12-byte entries
/// (i32 CRC, i32 offset-from-data-section, i32 size), sorted by signed
/// CRC. Entries are named only by the Westwood CRC of their uppercased
/// filename, so lookup computes that hash and binary-searches.
/// Extended (first u16 == 0), encrypted and digested archives are not
/// supported.
/// </summary>
public class MixFileReader : IDisposable
{
  private const int HeaderSize = 6;
  private const int SubBlockSize = 12;

  private readonly Stream _stream;
  private readonly (int Crc, int Offset, int Size)[] _index;
  private bool _disposed;

  public MixFileReader(Stream stream)
  {
    if (!stream.CanSeek)
    {
      throw new InvalidDataException("MIX stream must be seekable");
    }

    _stream = stream;
    _stream.Seek(0, SeekOrigin.Begin);

    var head = new byte[HeaderSize];
    ReadExact(_stream, head);

    int count = BitConverter.ToUInt16(head, 0);
    DataSize = BitConverter.ToUInt32(head, 2);

    if (count == 0)
    {
      throw new InvalidDataException("MIX uses extended header format, which is not supported");
    }

    DataStart = HeaderSize + (long)count * SubBlockSize;

    _index = new (int, int, int)[count];
    for (int i = 0; i < count; i++)
    {
      var entry = new byte[SubBlockSize];
      ReadExact(_stream, entry);
      _index[i] = (
        BitConverter.ToInt32(entry, 0),
        BitConverter.ToInt32(entry, 4),
        BitConverter.ToInt32(entry, 8)
      );
    }
  }

  /// <summary>Total size of all embedded entries, excluding the index.</summary>
  public uint DataSize { get; }

  /// <summary>Absolute offset of the first entry byte within the MIX stream.</summary>
  public long DataStart { get; }

  public int EntryCount => _index.Length;

  /// <summary>
  /// Seeks the underlying stream to the start of the named entry and
  /// returns it as a length-bounded stream that reads at most the
  /// entry's bytes. The underlying stream is not disposed.
  /// </summary>
  public Stream OpenEntry(string filename)
  {
    int crc = WestwoodCrc(filename.ToUpperInvariant());
    int lo = 0;
    int hi = _index.Length - 1;
    while (lo <= hi)
    {
      int mid = lo + ((hi - lo) >> 1);
      if (_index[mid].Crc == crc)
      {
        return OpenEntryByIndex(mid);
      }

      if (_index[mid].Crc < crc)
      {
        lo = mid + 1;
      }
      else
      {
        hi = mid - 1;
      }
    }

    throw new FileNotFoundException($"Entry '{filename}' not found in MIX archive", filename);
  }

  /// <summary>
  /// Same as OpenEntry but by index into the (CRC-sorted) index, for
  /// entries whose filename cannot be recovered from their CRC.
  /// </summary>
  public Stream OpenEntryByIndex(int index)
  {
    if (index < 0 || index >= _index.Length)
    {
      throw new ArgumentOutOfRangeException(nameof(index));
    }

    var (_, offset, size) = _index[index];
    long entryStart = DataStart + offset;
    _stream.Seek(entryStart, SeekOrigin.Begin);
    return new BoundedStream(_stream, entryStart, size);
  }

  /// <summary>
  /// The Westwood filename hash (common/crc.h CRCEngine): accumulate
  /// little-endian 4-byte blocks with a rotate-left-by-one plus add;
  /// a trailing partial block is zero-padded and folded in the same way.
  /// </summary>
  public static int WestwoodCrc(string name)
  {
    byte[] bytes = System.Text.Encoding.ASCII.GetBytes(name);
    uint crc = 0;
    int i = 0;
    while (i + 4 <= bytes.Length)
    {
      crc = unchecked(((crc << 1) | (crc >> 31)) + BitConverter.ToUInt32(bytes, i));
      i += 4;
    }

    if (i < bytes.Length)
    {
      var pending = new byte[4];
      Buffer.BlockCopy(bytes, i, pending, 0, bytes.Length - i);
      crc = unchecked(((crc << 1) | (crc >> 31)) + BitConverter.ToUInt32(pending, 0));
    }

    return unchecked((int)crc);
  }

  public void Dispose()
  {
    if (!_disposed)
    {
      _disposed = true;
      _stream.Dispose();
    }
  }

  private static void ReadExact(Stream stream, byte[] buffer)
  {
    int offset = 0;
    while (offset < buffer.Length)
    {
      int read = stream.Read(buffer, offset, buffer.Length - offset);
      if (read <= 0)
      {
        throw new EndOfStreamException("Unexpected end of MIX stream");
      }

      offset += read;
    }
  }

  /// <summary>
  /// Forwards reads to the underlying stream but never past the
  /// entry's size, and supports seeking within the entry.
  /// </summary>
  private sealed class BoundedStream : Stream
  {
    private readonly Stream _inner;
    private readonly long _entryStart;
    private readonly long _length;

    public BoundedStream(Stream inner, long entryStart, long length)
    {
      _inner = inner;
      _entryStart = entryStart;
      _length = length;
    }

    public override bool CanRead => true;
    public override bool CanSeek => true;
    public override bool CanWrite => false;
    public override long Length => _length;
    public override long Position
    {
      get => _inner.Position - _entryStart;
      set => Seek(value, SeekOrigin.Begin);
    }

    public override int Read(byte[] buffer, int offset, int count) => Read(new Span<byte>(buffer, offset, count));

    public override int Read(Span<byte> buffer)
    {
      long remaining = _length - Position;
      if (remaining <= 0 || buffer.IsEmpty)
      {
        return 0;
      }

      return _inner.Read(buffer.Slice(0, (int)Math.Min((long)buffer.Length, remaining)));
    }

    public override Task<int> ReadAsync(byte[] buffer, int offset, int count, CancellationToken cancellationToken) =>
      Task.FromResult(Read(buffer, offset, count));

    public override ValueTask<int> ReadAsync(Memory<byte> buffer, CancellationToken cancellationToken = default) =>
      ValueTask.FromResult(Read(buffer.Span));

    public override long Seek(long offset, SeekOrigin origin)
    {
      long target = origin switch
      {
        SeekOrigin.Begin => offset,
        SeekOrigin.Current => Position + offset,
        SeekOrigin.End => _length + offset,
        _ => throw new ArgumentOutOfRangeException(nameof(origin))
      };

      if (target < 0 || target > _length)
      {
        throw new IOException($"Seek target {target} is outside the MIX entry");
      }

      _inner.Seek(_entryStart + target, SeekOrigin.Begin);
      return target;
    }

    public override void SetLength(long value) => throw new NotSupportedException();
    public override void Write(byte[] buffer, int offset, int count) => throw new NotSupportedException();
    public override void Flush() { }

    protected override void Dispose(bool disposing)
    {
      base.Dispose(disposing);
    }
  }
}
