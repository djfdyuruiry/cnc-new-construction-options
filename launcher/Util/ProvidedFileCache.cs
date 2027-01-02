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
  /// <summary>
  /// Tees an extraction to destPath and a gzip cache entry in one
  /// pass over the source, hashing as it goes. Throws on checksum
  /// mismatch (no cache entry is published in that case).
  /// </summary>
  public static async Task CopyAndCacheAsync(
    Stream source,
    string destPath,
    string cachePath,
    ProvidedFile provided
  )
  {
    Directory.CreateDirectory(Path.GetDirectoryName(cachePath)!);
    var tempPath = cachePath + ".tmp";
    try
    {
      using var hasher = Hasher.New();
      var buffer = new byte[1024 * 128];
      int read;

      await using (var destStream = File.Open(destPath, FileMode.Create, FileAccess.Write))
      await using (var tempStream = File.Open(tempPath, FileMode.Create, FileAccess.Write))
      await using (var gzip = new GZipStream(tempStream, CompressionLevel.Fastest))
      {
        while ((read = await source.ReadAsync(buffer)) != 0)
        {
          hasher.Update(buffer.AsSpan(0, read));
          await destStream.WriteAsync(buffer.AsMemory(0, read));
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
}
