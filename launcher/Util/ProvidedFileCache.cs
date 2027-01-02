using System;
using System.IO;
using System.IO.Compression;
using System.Threading.Tasks;

using Blake3;

using CNC.NCO.Launcher.Model;

namespace CNC.NCO.Launcher.Util;

/// <summary>
/// Per-file compressed cache for disc image contents. Extracted
/// files are also stored gzip-compressed in a directory under
/// &lt;cacheRoot&gt; named after the source file, keyed by disc path.
///
/// Entries are validated against the configured Blake3 checksum, so
/// a hit restores a file without touching the disc image - for
/// .iso, .bin and nested setup-package / RTP files alike.
/// </summary>
public static class ProvidedFileCache
{
  public static string CachePath(string cacheRoot, string sourceFile, string providesFile)
  {
    // One directory per disc source, named after the source file
    // without its extension (a directory named e.g. "X.bin" would
    // collide with the cached .bin file itself).
    var sanitized = providesFile.Replace('\\', '_').Replace('/', '_');
    return Path.Join(cacheRoot, Path.GetFileNameWithoutExtension(sourceFile), sanitized + ".gz");
  }

  /// <summary>
  /// True when a cache entry exists and decompresses to content whose
  /// Blake3 hash matches the configured checksum. Does not write
  /// anything to the install directory.
  /// </summary>
  public static async Task<bool> IsValidAsync(string cachePath, string expectedChecksum)
  {
    if (!File.Exists(cachePath))
    {
      return false;
    }

    try
    {
      await using var fileStream = File.OpenRead(cachePath);
      await using var gzip = new GZipStream(fileStream, CompressionMode.Decompress);
      return string.Equals(
        (await HashStreamAsync(gzip)).ToString(),
        expectedChecksum,
        StringComparison.OrdinalIgnoreCase
      );
    }
    catch (Exception ex) when (ex is IOException or InvalidDataException)
    {
      return false;
    }
  }

  /// <summary>
  /// Decompresses a cache entry to destPath and verifies its checksum
  /// in the same pass over the data. Returns false (removing the bad
  /// cache entry and partial output) when the entry is missing,
  /// corrupt, or mismatched.
  /// </summary>
  public static async Task<bool> RestoreAsync(string cachePath, string destPath, string expectedChecksum)
  {
    if (!File.Exists(cachePath))
    {
      return false;
    }

    try
    {
      Directory.CreateDirectory(Path.GetDirectoryName(destPath)!);

      using var hasher = Hasher.New();
      var buffer = new byte[1024 * 128];
      int read;

      await using (var fileStream = File.OpenRead(cachePath))
      await using (var gzip = new GZipStream(fileStream, CompressionMode.Decompress))
      await using (var destStream = File.Open(destPath, FileMode.Create, FileAccess.Write))
      {
        while ((read = await gzip.ReadAsync(buffer)) != 0)
        {
          hasher.Update(buffer.AsSpan(0, read));
          await destStream.WriteAsync(buffer.AsMemory(0, read));
        }
      }

      if (!string.Equals(hasher.Finalize().ToString(), expectedChecksum, StringComparison.OrdinalIgnoreCase))
      {
        File.Delete(destPath);
        File.Delete(cachePath);
        return false;
      }

      return true;
    }
    catch (Exception ex) when (ex is IOException or InvalidDataException)
    {
      if (File.Exists(destPath))
      {
        File.Delete(destPath);
      }

      if (File.Exists(cachePath))
      {
        File.Delete(cachePath);
      }

      return false;
    }
  }

  /// <summary>
  /// Hashes and gzips a freshly extracted file into the cache in a
  /// single pass. Throws on checksum mismatch.
  /// </summary>
  public static async Task WriteAsync(string cachePath, string destPath, ProvidedFile provided)
  {
    Directory.CreateDirectory(Path.GetDirectoryName(cachePath)!);
    var tempPath = cachePath + ".tmp";
    try
    {
      using var hasher = Hasher.New();
      var buffer = new byte[1024 * 128];
      int read;

      await using (var sourceStream = File.OpenRead(destPath))
      await using (var tempStream = File.Open(tempPath, FileMode.Create, FileAccess.Write))
      await using (var gzip = new GZipStream(tempStream, CompressionMode.Compress))
      {
        while ((read = await sourceStream.ReadAsync(buffer)) != 0)
        {
          hasher.Update(buffer.AsSpan(0, read));
          await gzip.WriteAsync(buffer.AsMemory(0, read));
        }
      }

      if (!string.Equals(hasher.Finalize().ToString(), provided.Checksum, StringComparison.OrdinalIgnoreCase))
      {
        throw new InvalidDataException(
          $"Extracted file '{provided.File}' does not match its configured checksum"
        );
      }

      File.Move(tempPath, cachePath, overwrite: true);
    }
    catch
    {
      if (File.Exists(tempPath))
      {
        File.Delete(tempPath);
      }

      throw;
    }
  }

  private static async Task<Hash> HashStreamAsync(Stream stream)
  {
    using var hasher = Hasher.New();
    var buffer = new byte[1024 * 128];
    int read;

    while ((read = await stream.ReadAsync(buffer)) != 0)
    {
      hasher.Update(buffer.AsSpan(0, read));
    }

    return hasher.Finalize();
  }
}
