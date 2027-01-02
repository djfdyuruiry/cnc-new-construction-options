using System;
using System.IO;
using System.Linq;
using System.Threading.Tasks;

using DiscUtils.Iso9660;
using InstallShieldExtractor;

using CNC.NCO.Launcher.Model;
using CNC.NCO.Launcher.Model.Events.Download;

namespace CNC.NCO.Launcher.Util;

public static class GameDiscUtils
{
  private static async Task<Stream?> GetStreamForSetupPackageFile(
    CDReader iso,
    DiscImageSource source,
    string fileName
  )
  {
    if (!source.HasSetupPackageFile || !iso.FileExists(source.SetupPackageFile))
    {
      return null;
    }

    await using var setupStream = iso.OpenFile(source.SetupPackageFile, FileMode.Open);
    using var setupPackage = new InstallShieldPackage(setupStream, source.SetupPackageFile!.Split(@"\").Last());

    return setupPackage.Contents
      .Where(p => p.EndsWith(fileName))
      .Select(p => setupPackage.GetStream(p))
      .FirstOrDefault();
  }

  private static async Task<Stream?> GetStreamForRtpPatchFile(
    CDReader iso,
    DiscImageSource source,
    string fileName
  )
  {
    if (!source.HasRtpPatchFile || !iso.FileExists(source.RtpPatchFile))
    {
      return null;
    }

    await using var patchStream = iso.OpenFile(source.RtpPatchFile, FileMode.Open);
    using var patchPackage = new RtpPatchFileExtractor(patchStream, source.RtpPatchFile!.Split(@"\").Last());

    // GetStream returns null for names absent from the patch, and throws if
    // the name only appears as a DELETE/MODIFY entry.
    return patchPackage.GetStream(fileName);
  }

  public static async Task ExtractFile(
    CDReader iso,
    IDownloadEventVisitor downloadEventVisitor,
    DiscImageSource isoSource,
    string isoOrSetupPath,
    string outputPath,
    ProvidedFile? provided = null,
    string? cachePath = null
  )
  {
    try
    {
      Console.WriteLine($"Extracting {isoOrSetupPath} to {outputPath}");

      if (isoSource.HasSetupPackageFile && !iso.FileExists(isoSource.SetupPackageFile))
      {
        throw new Exception($"ISO image does not contain required setup package file: {isoSource.SetupPackageFile}");
      }

      if (isoSource.HasRtpPatchFile && !iso.FileExists(isoSource.RtpPatchFile))
      {
        throw new Exception($"ISO image does not contain required RTP patch file: {isoSource.RtpPatchFile}");
      }

      var isIsoFile = iso.FileExists(isoOrSetupPath);

      await using var sourceFileStream = isIsoFile
        ? iso.OpenFile(isoOrSetupPath, FileMode.Open)
        : await GetStreamForRtpPatchFile(iso, isoSource, isoOrSetupPath)
          ?? await GetStreamForSetupPackageFile(iso, isoSource, isoOrSetupPath);

      if (sourceFileStream is null)
      {
        throw new Exception(
          isIsoFile
            ? "File not found in ISO image"
            : $"File not found in ISO image, RTP patch file: {isoSource.RtpPatchFile} or setup package file: {isoSource.SetupPackageFile}"
        );
      }

      if (provided is not null && cachePath is not null)
      {
        // Single pass: write the destination and the compressed
        // cache entry, hashing as the data flows through.
        await ProvidedFileCache.CopyAndCacheAsync(sourceFileStream, outputPath, cachePath, provided);
      }
      else
      {
        await using var outputStream = File.Open(outputPath, FileMode.Create);
        await sourceFileStream.CopyToAsync(outputStream);
      }

      downloadEventVisitor.Visit(new WriteGameDataFileEvent(isoOrSetupPath, outputPath));
    }
    catch (Exception ex)
    {
      throw new Exception($"Error extracting {isoOrSetupPath} to {outputPath}", ex);
    }
  }
}
