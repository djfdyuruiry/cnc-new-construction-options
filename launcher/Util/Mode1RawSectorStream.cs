using System;
using System.IO;
using System.Threading;
using System.Threading.Tasks;

namespace CNC.NCO.Launcher.Util;

/// <summary>
/// Bridges a raw MODE1/2352 dump (a `.bin` file) to the contiguous
/// 2048-byte block stream DiscUtils' CDReader expects. Each physical
/// sector is sync (12) + header (4) + user data (2048) + EDC (4) +
/// ECC (276); only the user data is exposed.
///
/// Audio tracks demux the same way but are never read, since
/// CDReader only accesses extents within the volume space size.
/// The first sector is validated (sync pattern, mode byte 1).
///
/// Seeking works when the inner stream is seekable. Over a
/// forward-only stream, wrap this in TempFileBufferedStream.
/// </summary>
public class Mode1RawSectorStream : Stream
{
  private const int RawSectorSize = 2352;
  private const int HeaderSize = 16;
  private const int UserDataSize = 2048;

  private static readonly byte[] SyncPattern =
    [0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00];

  private readonly Stream _inner;
  private readonly byte[] _rawBuffer = new byte[RawSectorSize];
  private readonly byte[] _sectorBuffer = new byte[UserDataSize];
  private int _sectorOffset;
  private int _sectorCount;
  private bool _disposed;

  public Mode1RawSectorStream(Stream inner, long? logicalLength = null)
  {
    _inner = inner;
    if (logicalLength is null)
    {
      if (!inner.CanSeek)
      {
        throw new InvalidDataException("Mode1RawSectorStream needs a seekable stream to determine its length");
      }

      Length = (inner.Length / RawSectorSize) * (long)UserDataSize;
    }
    else
    {
      Length = logicalLength.Value;
    }

    FillSector();
  }

  public override bool CanRead => !_disposed;
  public override bool CanSeek => !_disposed && _inner.CanSeek;
  public override bool CanWrite => false;
  public override long Length { get; }
  public override long Position
  {
    get => _position;
    set => Seek(value, SeekOrigin.Begin);
  }

  private long _position;

  public override int Read(byte[] buffer, int offset, int count) => Read(new Span<byte>(buffer, offset, count));

  public override int Read(Span<byte> buffer)
  {
    if (_disposed)
    {
      throw new ObjectDisposedException(nameof(Mode1RawSectorStream));
    }

    int total = 0;
    while (total < buffer.Length && Position < Length)
    {
      if (_sectorOffset >= _sectorCount)
      {
        FillSector();
        if (_sectorCount == 0)
        {
          break;
        }
      }

      var take = Math.Min(buffer.Length - total, _sectorCount - _sectorOffset);
      _sectorBuffer.AsSpan(_sectorOffset, take).CopyTo(buffer.Slice(total));
      _sectorOffset += take;
      _position += take;
      total += take;
    }

    return total;
  }

  public override Task<int> ReadAsync(byte[] buffer, int offset, int count, CancellationToken cancellationToken) =>
    Task.FromResult(Read(buffer, offset, count));

  public override ValueTask<int> ReadAsync(Memory<byte> buffer, CancellationToken cancellationToken = default) =>
    ValueTask.FromResult(Read(buffer.Span));

  public override long Seek(long offset, SeekOrigin origin)
  {
    if (!_inner.CanSeek)
    {
      throw new NotSupportedException("Cannot seek a MODE1 raw stream over a forward-only source stream");
    }

    var target = origin switch
    {
      SeekOrigin.Begin => offset,
      SeekOrigin.Current => Position + offset,
      SeekOrigin.End => Length + offset,
      _ => throw new ArgumentOutOfRangeException(nameof(origin))
    };

    if (target < 0 || target > Length)
    {
      throw new IOException($"Seek target {target} is outside the logical stream");
    }

    // Jump to the raw sector holding the target, then let Read()
    // walk forward from the start of that sector.
    var rawPosition = (target / UserDataSize) * RawSectorSize + HeaderSize;
    _inner.Position = rawPosition - HeaderSize;
    _sectorOffset = 0;
    _sectorCount = 0;
    _position = (target / UserDataSize) * (long)UserDataSize;

    if (target % UserDataSize != 0)
    {
      FillSector();
      _sectorOffset = (int)(target % UserDataSize);
      _position = target;
    }

    return Position;
  }

  public override void Flush() { }
  public override void SetLength(long value) => throw new NotSupportedException();
  public override void Write(byte[] buffer, int offset, int count) => throw new NotSupportedException();

  protected override void Dispose(bool disposing)
  {
    _disposed = true;
    base.Dispose(disposing);
  }

  private void FillSector()
  {
    int read = 0;
    while (read < RawSectorSize)
    {
      var n = _inner.Read(_rawBuffer, read, RawSectorSize - read);
      if (n <= 0)
      {
        break;
      }

      read += n;
    }

    if (read == 0)
    {
      _sectorCount = 0;
      return;
    }

    if (read != RawSectorSize)
    {
      throw new InvalidDataException($"Truncated CD sector: read {read} of {RawSectorSize} bytes");
    }

    if (!_rawBuffer.AsSpan(0, SyncPattern.Length).SequenceEqual(SyncPattern) || _rawBuffer[15] != 1)
    {
      throw new InvalidDataException(
        $"Not a MODE1/2352 sector (sync or mode byte mismatch at raw offset {_inner.Position - RawSectorSize})"
      );
    }

    _rawBuffer.AsSpan(HeaderSize, UserDataSize).CopyTo(_sectorBuffer);
    _sectorOffset = 0;
    _sectorCount = UserDataSize;
  }
}
