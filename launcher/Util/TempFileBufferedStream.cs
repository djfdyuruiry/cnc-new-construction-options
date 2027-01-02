using System;
using System.IO;
using System.Threading;
using System.Threading.Tasks;

namespace CNC.NCO.Launcher.Util;

/// <summary>
/// Seekable view over a forward-only stream (e.g. a DEFLATE entry
/// read over HTTP). Bytes are spooled to a temp file only as far
/// as a read or seek demands, so CDReader can seek around without
/// downloading or holding the whole archive in memory.
///
/// Backward seeks read the spooled prefix; forward seeks spool up
/// to the target. The temp file is deleted on Dispose.
/// </summary>
public class TempFileBufferedStream : Stream, IDisposable
{
  private readonly Stream _inner;
  private readonly FileStream _spool;
  private readonly string _spoolPath;
  private readonly byte[] _fillBuffer = new byte[1024 * 1024];
  private bool _innerEof;
  private bool _disposed;

  public TempFileBufferedStream(Stream inner, long length, string? spoolPath = null)
  {
    _inner = inner;
    Length = length;
    _spoolPath = spoolPath ?? Path.GetTempFileName();
    _spool = new FileStream(_spoolPath, FileMode.Create, FileAccess.ReadWrite, FileShare.None);
  }

  public override bool CanRead => !_disposed;
  public override bool CanSeek => !_disposed;
  public override bool CanWrite => false;
  public override long Length { get; }
  public override long Position { get; set; }

  /// <summary>Bytes spooled from the inner stream so far.</summary>
  public long BufferedLength => _spool.Length;

  public override int Read(byte[] buffer, int offset, int count) => Read(new Span<byte>(buffer, offset, count));

  public override int Read(Span<byte> buffer)
  {
    if (_disposed)
    {
      throw new ObjectDisposedException(nameof(TempFileBufferedStream));
    }

    if (Position >= Length || buffer.IsEmpty)
    {
      return 0;
    }

    FillUpTo(Math.Min(Length, Position + buffer.Length));

    _spool.Position = Position;
    var read = _spool.Read(buffer);
    Position += read;
    return read;
  }

  public override Task<int> ReadAsync(byte[] buffer, int offset, int count, CancellationToken cancellationToken) =>
    Task.FromResult(Read(buffer, offset, count));

  public override ValueTask<int> ReadAsync(Memory<byte> buffer, CancellationToken cancellationToken = default) =>
    ValueTask.FromResult(Read(buffer.Span));

  public override long Seek(long offset, SeekOrigin origin)
  {
    var target = origin switch
    {
      SeekOrigin.Begin => offset,
      SeekOrigin.Current => Position + offset,
      SeekOrigin.End => Length + offset,
      _ => throw new ArgumentOutOfRangeException(nameof(origin))
    };

    if (target < 0 || target > Length)
    {
      throw new IOException($"Seek target {target} is outside the stream");
    }

    FillUpTo(target);
    Position = target;
    _spool.Position = target;
    return Position;
  }

  public override void Flush() { }
  public override void SetLength(long value) => throw new NotSupportedException();
  public override void Write(byte[] buffer, int offset, int count) => throw new NotSupportedException();

  protected override void Dispose(bool disposing)
  {
    if (!_disposed)
    {
      _disposed = true;

      if (disposing)
      {
        _spool.Dispose();
        _inner.Dispose();
        try
        {
          File.Delete(_spoolPath);
        }
        catch (IOException)
        {
          // Best effort: a leaked temp file is not fatal.
        }
      }
    }

    base.Dispose(disposing);
  }

  private void FillUpTo(long target)
  {
    while (!_innerEof && _spool.Length < target && _spool.Length < Length)
    {
      var want = (int)Math.Min(_fillBuffer.Length, Math.Min(target - _spool.Length, Length - _spool.Length));
      _spool.Position = _spool.Length;
      var read = _inner.Read(_fillBuffer, 0, want);

      if (read <= 0)
      {
        _innerEof = true;
        break;
      }

      _spool.Write(_fillBuffer, 0, read);
    }
  }
}
