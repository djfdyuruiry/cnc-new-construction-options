using System;
using System.Buffers.Binary;
using System.IO;
using System.Threading;
using System.Threading.Tasks;

namespace CNC.NCO.Launcher.Util;

/// <summary>
/// EXPERIMENTAL: presents a Westwood SOS-compressed .AUD
/// entry (as opened from a MIX) as a seekable PCM WAV stream, decoding
/// one SOS chunk at a time on demand. The WAV header is built from the
/// AUD header up front (rate and uncompressed size are known before any
/// audio is decoded), so no seek-back is needed to patch it later.
/// Seeking restarts decoding from the entry start and discards forward.
/// Only the subset used by the DOS installer clips is supported:
/// 22050 Hz, mono, 16-bit, compression 99 (SOS).
/// </summary>
public class SosAudWavStream : Stream
{
  private static readonly short[] IndexTab =
    [-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8];

  private static readonly short[] StepTab =
  [
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55,
    60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411,
    1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
    5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500,
    20350, 22385, 24623, 27086, 29794, 32767
  ];

  // Precomputed (diff, nextIndex) for every index (0..88) and nibble (0..15).
  private static readonly (int Diff, short NextIndex)[][] DecodeTable = BuildDecodeTable();

  private readonly Stream _input;
  private readonly long _payloadStart;
  private readonly byte[] _header;
  private readonly byte[] _chunkHeader = new byte[8];
  private readonly byte[] _pcmBuffer = new byte[4096];
  private int _pcmOffset;
  private int _pcmCount;
  private int _sosIndex;
  private int _sosPredicted;
  private long _payloadRemaining;
  private bool _disposed;

  public SosAudWavStream(Stream input)
  {
    _input = input;
    long entryStart = input.Position;

    var head = new byte[12];
    ReadExact(_input, head);

    Rate = BinaryPrimitives.ReadUInt16LittleEndian(head);
    CompressedSize = BinaryPrimitives.ReadInt32LittleEndian(head.AsSpan(2));
    UncompSize = BinaryPrimitives.ReadInt32LittleEndian(head.AsSpan(6));
    byte flags = head[10];
    byte compression = head[11];

    if (Rate != 22050 || flags != 2 || compression != 99)
    {
      throw new InvalidDataException(
        $"Unsupported AUD format: rate={Rate} flags={flags} compression={compression} (expected 22050/mono/16-bit/SOS)"
      );
    }

    if (CompressedSize < 0 || UncompSize < 0)
    {
      throw new InvalidDataException("AUD header has negative size");
    }

    _payloadRemaining = CompressedSize;
    // Chunk data starts after the 12-byte AUD header; seeks restart here.
    _payloadStart = entryStart + 12;
    _header = BuildWavHeader(Rate, UncompSize);
  }

  public int Rate { get; }
  public int CompressedSize { get; }
  public int UncompSize { get; }

  /// <summary>Set the first time a PCM byte (after the WAV header) leaves Read().</summary>
  public DateTimeOffset? FirstPcmReadUtc { get; private set; }

  public override bool CanRead => !_disposed;
  public override bool CanSeek => !_disposed;
  public override bool CanWrite => false;
  public override long Length => 44L + UncompSize;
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
      throw new ObjectDisposedException(nameof(SosAudWavStream));
    }

    int total = 0;
    while (total < buffer.Length && Position < Length)
    {
      if (Position < 44)
      {
        int n = Math.Min(buffer.Length - total, (int)(44 - Position));
        _header.AsSpan((int)Position, n).CopyTo(buffer.Slice(total));
        _position += n;
        total += n;
        continue;
      }

      if (_pcmOffset >= _pcmCount)
      {
        if (!RefillDecodedChunk())
        {
          break;
        }
      }

      int take = Math.Min(buffer.Length - total, _pcmCount - _pcmOffset);
      _pcmBuffer.AsSpan(_pcmOffset, take).CopyTo(buffer.Slice(total));
      _pcmOffset += take;
      _position += take;
      total += take;

      if (FirstPcmReadUtc is null)
      {
        FirstPcmReadUtc = DateTimeOffset.UtcNow;
      }
    }

    return total;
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
      SeekOrigin.End => Length + offset,
      _ => throw new ArgumentOutOfRangeException(nameof(origin))
    };

    if (target < 0 || target > Length)
    {
      throw new IOException($"Seek target {target} is outside the WAV stream");
    }

    // Restart decoding from the chunk payload, then discard forward.
    _input.Seek(_payloadStart, SeekOrigin.Begin);
    _payloadRemaining = CompressedSize;
    _sosIndex = 0;
    _sosPredicted = 0;
    _pcmOffset = 0;
    _pcmCount = 0;
    _position = 0;

    if (target > 0)
    {
      var scratch = new byte[8192];
      long toDiscard = target;
      while (toDiscard > 0)
      {
        int read = Read(scratch, 0, (int)Math.Min(scratch.Length, toDiscard));
        if (read <= 0)
        {
          throw new EndOfStreamException("Ran out of decoded audio while seeking");
        }

        toDiscard -= read;
      }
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

  // Reads the next SOS chunk (8-byte header + payload) and decodes it
  // into _pcmBuffer. Returns false at the end of the payload.
  private bool RefillDecodedChunk()
  {
    if (_payloadRemaining <= 0)
    {
      return false;
    }

    ReadExact(_input, _chunkHeader);
    _payloadRemaining -= _chunkHeader.Length;

    int fsize = BinaryPrimitives.ReadUInt16LittleEndian(_chunkHeader);
    int dsize = BinaryPrimitives.ReadUInt16LittleEndian(_chunkHeader.AsSpan(2));
    uint magic = BinaryPrimitives.ReadUInt32LittleEndian(_chunkHeader.AsSpan(4));
    if (magic != 0xDEAF)
    {
      throw new InvalidDataException($"Bad SOS chunk magic 0x{magic:x8} (expected 0xdeaf)");
    }

    if (fsize < 0 || dsize < 0 || fsize > _payloadRemaining || dsize > _pcmBuffer.Length)
    {
      throw new InvalidDataException($"SOS chunk sizes out of range: fsize={fsize} dsize={dsize}");
    }

    var payload = new byte[fsize];
    ReadExact(_input, payload);
    _payloadRemaining -= fsize;

    if (fsize == dsize)
    {
      // Uncompressed chunk: copy verbatim (soundio_common Sample_Copy).
      payload.CopyTo(_pcmBuffer, 0);
    }
    else
    {
      int produced = DecodeSos(payload, _pcmBuffer, dsize);
      // Trailing chunk with dsize % 4 != 0: the C++ template writes
      // only bytes/4*4 bytes, the caller advances by dsize. Pad zeros.
      if (produced < dsize)
      {
        Array.Clear(_pcmBuffer, produced, dsize - produced);
      }
    }

    _pcmOffset = 0;
    _pcmCount = dsize;
    return dsize > 0;
  }

  // 16-bit mono SOS decompress: each source byte yields two samples,
  // one per nibble. State (_sosIndex, _sosPredicted) persists across chunks.
  private int DecodeSos(byte[] source, byte[] dest, int outBytes)
  {
    int written = 0;
    int srcPos = 0;
    while (written + 4 <= outBytes && srcPos < source.Length)
    {
      byte code = source[srcPos++];

      // Low nibble first, then the high nibble.
      written = DecodeNibble(dest, written, code & 0x0F);
      written = DecodeNibble(dest, written, code >> 4);
    }

    return written;
  }

  private int DecodeNibble(byte[] dest, int written, int nibble)
  {
    (int diff, short nextIndex) = DecodeTable[_sosIndex][nibble];
    _sosPredicted = Math.Clamp(_sosPredicted + diff, -32768, 32767);
    _sosIndex = nextIndex;
    BinaryPrimitives.WriteInt16LittleEndian(dest.AsSpan(written), (short)_sosPredicted);
    return written + 2;
  }

  private static (int Diff, short NextIndex)[][] BuildDecodeTable()
  {
    var table = new (int, short)[89][];
    for (int index = 0; index < 89; index++)
    {
      short step = StepTab[index];
      table[index] = new (int, short)[16];
      for (int nibble = 0; nibble < 16; nibble++)
      {
        int diff = step >> 3;
        if ((nibble & 4) != 0)
        {
          diff += step;
        }

        if ((nibble & 2) != 0)
        {
          diff += step >> 1;
        }

        if ((nibble & 1) != 0)
        {
          diff += step >> 2;
        }

        if ((nibble & 8) != 0)
        {
          diff = -diff;
        }

        short nextIndex = (short)Math.Clamp(index + IndexTab[nibble & 0x07], 0, 88);
        table[index][nibble] = (diff, nextIndex);
      }
    }

    return table;
  }

  private static byte[] BuildWavHeader(int rate, int dataSize)
  {
    var header = new byte[44];
    WriteAscii(header, 0, "RIFF");
    BinaryPrimitives.WriteInt32LittleEndian(header.AsSpan(4), 36 + dataSize);
    WriteAscii(header, 8, "WAVE");
    WriteAscii(header, 12, "fmt ");
    BinaryPrimitives.WriteInt32LittleEndian(header.AsSpan(16), 16);
    BinaryPrimitives.WriteInt16LittleEndian(header.AsSpan(20), 1); // PCM
    BinaryPrimitives.WriteInt16LittleEndian(header.AsSpan(22), 1); // mono
    BinaryPrimitives.WriteInt32LittleEndian(header.AsSpan(24), rate);
    BinaryPrimitives.WriteInt32LittleEndian(header.AsSpan(28), rate * 2); // byte rate
    BinaryPrimitives.WriteInt16LittleEndian(header.AsSpan(32), 2); // block align
    BinaryPrimitives.WriteInt16LittleEndian(header.AsSpan(34), 16); // bits per sample
    WriteAscii(header, 36, "data");
    BinaryPrimitives.WriteInt32LittleEndian(header.AsSpan(40), dataSize);
    return header;
  }

  private static void WriteAscii(byte[] buffer, int offset, string text)
  {
    for (int i = 0; i < text.Length; i++)
    {
      buffer[offset + i] = (byte)text[i];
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
        throw new EndOfStreamException("Unexpected end of AUD entry");
      }

      offset += read;
    }
  }
}
