using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Net.Http;
using System.Threading;
using System.Threading.Tasks;

using Avalonia.Media.Imaging;
using DiscUtils.Iso9660;
using Splat;
using SharpCompress.Common;
using SharpCompress.Readers;

using CNC.NCO.Launcher.Config;
using CNC.NCO.Launcher.Model;
using CNC.NCO.Launcher.Model.Events.Download;
using CNC.NCO.Launcher.Util;
using InnoSetupExtractor;

namespace CNC.NCO.Launcher.Service;

public class GameDataService(
  LauncherConfigService configService,
  MediaFireDownloadService mediaFireDownloadService,
  PathsConfig paths
)
{
  private void ZipUrlStreamHandler(ZipUrlSpec spec,
    IDownloadEventVisitor downloadEventVisitor,
    string downloadPath,
    Stream downloadStream)
  {
    using var zipReader = ReaderFactory.OpenReader(downloadStream);

    while (zipReader.MoveToNextEntry())
    {
      var entryKey = zipReader.Entry.Key;

      if (
        entryKey is null
        || !entryKey.EndsWith(spec.ProvidesFilesEndingWith, StringComparison.OrdinalIgnoreCase)
      )
      {
        continue;
      }

      var destPath = Path.Join(downloadPath, entryKey.ToLower());

      Console.WriteLine($"Extracting {entryKey} to {destPath}");

      zipReader.WriteEntryToFile(destPath, new ExtractionOptions() { Overwrite = true });

      downloadEventVisitor.Visit(new WriteGameDataFileEvent(entryKey, destPath));
    }
  }

  private async Task DownloadGameZipUrlFiles(ZipUrlSpec zip, string downloadPath, IDownloadEventVisitor downloadEventVisitor)
  {
    Console.WriteLine($"Downloading files from ZIP Url: {zip.Url}");

    if (mediaFireDownloadService.IsMediaFireUrl(zip.Url))
    {
      await mediaFireDownloadService.WithFileStream(
        zip.Url,
        s => ZipUrlStreamHandler(zip, downloadEventVisitor, downloadPath, s)
      );

      return;
    }

    using var client = new HttpClient();
    client.Timeout = Timeout.InfiniteTimeSpan;
    using var response = await client.GetAsync(
      zip.Url,
      HttpCompletionOption.ResponseHeadersRead
    );

    response.EnsureSuccessStatusCode();
    await using var responseStream = await response.Content.ReadAsStreamAsync();

    ZipUrlStreamHandler(zip, downloadEventVisitor, downloadPath, responseStream);
  }

  private async Task ExtractGameZipUrlFiles(
    ZipUrlSpec zip,
    IDownloadEventVisitor downloadEventVisitor,
    string installPath
  )
  {
    Console.WriteLine($"Copying files from ZIP: {zip.Name}");

    downloadEventVisitor.Visit(new StartZipUrlDownloadEvent(zip));

    var downloadPath = Path.Join(paths.NcoCachePath, zip.Name);

    if (
      ! await HashingUtils.DirectoryChecksumIsValid(
        downloadPath,
        $"*{zip.ProvidesFilesEndingWith}",
        zip.Checksum,
        deleteInvalidFiles: true
      )
    )
    {
      Directory.CreateDirectory(downloadPath);

      // fetch zip files, they are missing from cache or corrupt
      await DownloadGameZipUrlFiles(zip, downloadPath, downloadEventVisitor);
    }

    foreach (var zipFile in Directory.GetFiles(downloadPath))
    {
      var destPath = Path.Join(installPath, Path.GetFileName(zipFile));

      File.Copy(zipFile, destPath, true);

      downloadEventVisitor.Visit(new WriteGameDataFileEvent(Path.GetFileName(zipFile), destPath));
    }

    downloadEventVisitor.Visit(new FinishZipUrlDownloadEvent(zip));
  }

  private async Task FetchInnoSetupArchiveIfMissing(
    InnoSetupArchiveSpec archive,
    string archivePath,
    IDownloadEventVisitor downloadEventVisitor
  )
  {
    if (
      await HashingUtils.FileChecksumIsValid(
        archivePath,
        archive.PrimarySource.Checksum,
        deleteInvalidFiles: true
      )
    )
    {
      return;
    }

    // try each source in turn until one downloads and validates
    Exception? lastException = null;
    foreach (var source in archive.OrderedSources)
    {
      try
      {
        using var client = new HttpClient();
        client.Timeout = Timeout.InfiniteTimeSpan;
        // some servers reject requests without a User-Agent
        client.DefaultRequestHeaders.UserAgent.ParseAdd("NCO-Launcher");
        using var response = await client.GetAsync(source.Url, HttpCompletionOption.ResponseHeadersRead);

        response.EnsureSuccessStatusCode();

        // close the write stream before validating the checksum
        {
          await using var responseStream = await response.Content.ReadAsStreamAsync();
          await using var archiveFile = File.Open(archivePath, FileMode.Create, FileAccess.Write);
          await responseStream.CopyToAsync(archiveFile);
        }

        if (
          await HashingUtils.FileChecksumIsValid(
            archivePath,
            source.Checksum,
            deleteInvalidFiles: true
          )
        )
        {
          return;
        }

        throw new InvalidDataException(
          "Downloaded archive file was corrupt. Check source website is working and internet connection is OK, then try again"
        );
      }
      catch (Exception ex)
      {
        lastException = ex;
        Console.Error.WriteLine($"WARN: Failed to fetch Inno Setup archive '{archive.Name}' from {source.Url}: {ex.Message}");
      }
    }

    throw new GameDataDownloadException(
      $"Failed to fetch Inno Setup archive '{archive.Name}' from any source",
      lastException
    );
  }

  private async Task ExtractGameInnoSetupArchiveFiles(
    InnoSetupArchiveSpec archive,
    IDownloadEventVisitor downloadEventVisitor,
    string installPath
  )
  {
    Console.WriteLine($"Extracting files from Inno Setup archive: {archive.Name}");

    downloadEventVisitor.Visit(new StartInnoSetupArchiveDownloadEvent(archive));

    var downloadPath = Path.Join(paths.NcoCachePath, archive.Name);
    Directory.CreateDirectory(downloadPath);

    var archivePath = Path.Join(downloadPath, archive.PrimarySource.File);

    // Restore from the per-file gzip cache when a valid entry exists,
    // otherwise extract from the installer and tee into the cache in
    // the same pass - as for disc image / RTP / setup-package files.
    // The installer itself is only fetched when a file misses.
    var filesToExtract = new List<ProvidedFile>();
    foreach (var provided in archive.Provides)
    {
      var destPath = Path.Join(installPath, provided.File.ToLowerInvariant());
      var cachePath = ProvidedFileCache.CachePath(paths.NcoCachePath, archive.PrimarySource.File, provided.File);

      if (await ProvidedFileCache.RestoreAsync(cachePath, destPath, provided.Checksum))
      {
        downloadEventVisitor.Visit(new WriteGameDataFileEvent(provided.File, destPath));
        continue;
      }

      filesToExtract.Add(provided);
    }

    if (filesToExtract.Count > 0)
    {
      try
      {
        await FetchInnoSetupArchiveIfMissing(archive, archivePath, downloadEventVisitor);
      }
      catch (Exception ex)
      {
        throw new GameDataDownloadException(
          $"Failed to fetch Inno Setup archive '{archive.Name}' from: {archive.PrimarySource.Url}",
          ex
        );
      }

      try
      {
        await using var archiveStream = File.OpenRead(archivePath);
        using var package = new InnoSetupPackage(archiveStream, archive.PrimarySource.File);

        foreach (var provided in filesToExtract)
        {
          using var extracted = package.GetStream(provided.File)
            ?? throw new InvalidDataException($"File '{provided.File}' not found in Inno Setup archive '{archive.Name}'");

          var destPath = Path.Join(installPath, provided.File.ToLowerInvariant());
          var cachePath = ProvidedFileCache.CachePath(paths.NcoCachePath, archive.PrimarySource.File, provided.File);

          await ProvidedFileCache.CopyAndCacheAsync(extracted, destPath, cachePath, provided);

          downloadEventVisitor.Visit(new WriteGameDataFileEvent(provided.File, destPath));
        }
      }
      catch (Exception ex)
      {
        throw new GameDataDownloadException(
          $"Failed to extract files from Inno Setup archive '{archive.Name}'",
          ex
        );
      }
    }

    downloadEventVisitor.Visit(new FinishInnoSetupArchiveDownloadEvent(archive));
  }

  private async Task ScanDiscImageFiles(
    CDReader iso,
    DiscImageSource source,
    IDownloadEventVisitor downloadEventVisitor,
    string installPath
  )
  {
    Console.WriteLine("Extracting files from image");

    foreach (var fileList in source.Provides)
    {
      var outDir = DiscImage.ProvidesKeyIsRoot(fileList.Key)
        ? installPath
        : Path.Join(installPath, fileList.Key.ToLower());

      Directory.CreateDirectory(outDir);

      foreach (var provided in fileList.Value)
      {
        var destPath = Path.Join(outDir, provided.File.Split(@"\").Last().ToLower());
        var cachePath = ProvidedFileCache.CachePath(paths.NcoCachePath, source.Config.File, provided.File);

        // Restore from the per-file cache when a valid compressed
        // entry exists, otherwise extract from the disc image,
        // teeing the data into the cache in the same pass.
        if (await ProvidedFileCache.RestoreAsync(cachePath, destPath, provided.Checksum))
        {
          downloadEventVisitor.Visit(new WriteGameDataFileEvent(provided.File, destPath));
          continue;
        }

        await GameDiscUtils.ExtractFile(
          iso, downloadEventVisitor, source, provided.File, destPath, provided, cachePath
        );
      }
    }
  }

  private static string DestinationPathFor(
    DiscImageSource source,
    string installPath,
    string providesKey,
    string providesFile
  )
  {
    var outDir = DiscImage.ProvidesKeyIsRoot(providesKey)
      ? installPath
      : Path.Join(installPath, providesKey.ToLower());

    return Path.Join(outDir, providesFile.Split(@"\").Last().ToLower());
  }

  /// <summary>
  /// When every provided file has a valid per-file cache entry,
  /// restores all of them without opening the disc image at all.
  /// Returns true when the disc was not needed.
  /// </summary>
  private async Task<bool> RestoreAllFromCache(
    DiscImageSource source,
    IDownloadEventVisitor downloadEventVisitor,
    string installPath
  )
  {
    // Bracket the restore with scan events, as the disc-image path
    // does, so the install view shows installing then installed.
    // Without this, a fully cached disc never ticked.
    downloadEventVisitor.Visit(new StartDiscImageFileScanEvent(source));

    foreach (var fileList in source.Provides)
    {
      foreach (var provided in fileList.Value)
      {
        var destPath = DestinationPathFor(source, installPath, fileList.Key, provided.File);
        if (
          !await ProvidedFileCache.RestoreAsync(
            ProvidedFileCache.CachePath(paths.NcoCachePath, source.Config.File, provided.File),
            destPath,
            provided.Checksum
          )
        )
        {
          // A valid entry went bad between the check and the restore;
          // fall back to the disc image rather than trust the cache.
          return false;
        }

        downloadEventVisitor.Visit(new WriteGameDataFileEvent(provided.File, destPath));
      }
    }

    downloadEventVisitor.Visit(new FinishDiscImageFileScanEvent(source));
    return true;
  }

  private async Task<bool> FetchCncIsoIfMissing(
    DiscImageSource source,
    string destinationPath,
    IDownloadEventVisitor downloadEventVisitor
  )
  {
    if (
      await HashingUtils.FileChecksumIsValid(
        destinationPath,
        source.Config.Checksum,
        deleteInvalidFiles: true
      )
    )
    {
      return false;
    }

    downloadEventVisitor.Visit(new StartDiscImageDownloadEvent(source));

    using var client = new HttpClient();
    client.Timeout = Timeout.InfiniteTimeSpan;
    using var response = await client.GetAsync(source.Config.Url, HttpCompletionOption.ResponseHeadersRead);

    response.EnsureSuccessStatusCode();
    await using var responseStream = await response.Content.ReadAsStreamAsync();

    if (!source.Config.IsZipSource)
    {
      await using var isoFile = File.Open(destinationPath, FileMode.OpenOrCreate, FileAccess.Write);
      await responseStream.CopyToAsync(isoFile);

      return true;
    }

    using var zipReader = ReaderFactory.OpenReader(responseStream);

    while (zipReader.MoveToNextEntry())
    {
      if (zipReader.Entry.Key == source.Config.File)
      {
        zipReader.WriteEntryToFile(destinationPath, new ExtractionOptions() { Overwrite = true });
      }
    }

    if(!File.Exists(destinationPath))
    {
      throw new FileNotFoundException("Could not locate image file inside ZIP archive", source.Config.File);
    }

    if (
      await HashingUtils.FileChecksumIsValid(
        destinationPath,
        source.Config.Checksum,
        deleteInvalidFiles: true
      )
    )
    {
      return true;
    }

    throw new InvalidDataException(
      "Downloaded image file was corrupt. Check source website is working and internet connection is OK, then try again"
    );
  }

  private async Task ExtractGameDataFromDiscImage(
    DiscImageSource source,
    IDownloadEventVisitor downloadEventVisitor,
    Bin2IsoService bin2IsoService,
    string installPath,
    Func<CDReader, Task> onIsoOpen
  )
  {
    if (await RestoreAllFromCache(source, downloadEventVisitor, installPath))
    {
      return;
    }

    if (source.Config.IsZipIsoSource)
    {
      try
      {
        await ExtractFromZipIsoSource(source, downloadEventVisitor, installPath, onIsoOpen);
      }
      catch (GameDataDownloadException)
      {
        throw;
      }
      catch (Exception ex)
      {
        throw new GameDataDownloadException(
          $"Failed to install disc image '{source.Config.File}' from {source.Config.Url}",
          ex
        );
      }

      return;
    }

    if (source.Config.IsBinSource)
    {
      try
      {
        await ExtractFromBinStreamSource(source, downloadEventVisitor, bin2IsoService, installPath, onIsoOpen);
      }
      catch (GameDataDownloadException)
      {
        throw;
      }
      catch (Exception ex)
      {
        throw new GameDataDownloadException(
          $"Failed to install disc image '{source.Config.File}' from {source.Config.Url}",
          ex
        );
      }

      return;
    }

    await ExtractFromDownloadedImage(source, downloadEventVisitor, bin2IsoService, installPath, onIsoOpen);
  }

  /// <summary>
  /// Installs a disc whose source is a raw .bin dump, streamed from
  /// HTTP through the MODE1/2352 bridge into a temp-file buffer.
  ///
  /// Retried once on failure (already-extracted files restore from
  /// the per-file cache), then falls back to download + bin2iso.
  /// </summary>
  private async Task ExtractFromBinStreamSource(
    DiscImageSource source,
    IDownloadEventVisitor downloadEventVisitor,
    Bin2IsoService bin2IsoService,
    string installPath,
    Func<CDReader, Task> onIsoOpen
  )
  {
    Exception? lastException = null;
    for (int attempt = 0; attempt < 2; attempt++)
    {
      try
      {
        await InstallFromBinHttpStream(source, downloadEventVisitor, installPath, onIsoOpen);
        return;
      }
      catch (Exception ex)
      {
        lastException = ex;
      }
    }

    await Console.Error.WriteLineAsync(
      $"WARN: streaming .bin install failed for '{source.Config.File}' ({lastException?.Message}); falling back to download and conversion"
    );
    await ExtractFromDownloadedImage(source, downloadEventVisitor, bin2IsoService, installPath, onIsoOpen);
  }

  private async Task InstallFromBinHttpStream(
    DiscImageSource source,
    IDownloadEventVisitor downloadEventVisitor,
    string installPath,
    Func<CDReader, Task> onIsoOpen
  )
  {
    downloadEventVisitor.Visit(new StartDiscImageDownloadEvent(source));

    using var client = new HttpClient();
    client.Timeout = Timeout.InfiniteTimeSpan;
    client.DefaultRequestHeaders.UserAgent.ParseAdd("NCO-Launcher");
    using var response = await client.GetAsync(source.Config.Url, HttpCompletionOption.ResponseHeadersRead);
    response.EnsureSuccessStatusCode();
    await using var httpStream = await response.Content.ReadAsStreamAsync();

    using var handle = source.Config.IsZipSource
      ? OpenBinFromZipStream(httpStream, source.Config.File)
      : OpenBinFromDirectStream(httpStream, response.Content.Headers.ContentLength);
    await InstallFromIsoStream(handle.Stream, source, downloadEventVisitor, installPath, onIsoOpen);
    downloadEventVisitor.Visit(new FinishDiscImageDownloadEvent(source));
  }

  /// <summary>
  /// Finds the expected .bin entry in a zip stream and bridges its
  /// decompressed stream through the MODE1/2352 demuxer into a
  /// temp-file-backed growing buffer.
  /// </summary>
  private static BinStreamHandle OpenBinFromZipStream(Stream zipStream, string expectedFile)
  {
    var zipReader = ReaderFactory.OpenReader(zipStream);

    while (zipReader.MoveToNextEntry())
    {
      if (string.Equals(zipReader.Entry.Key, expectedFile, StringComparison.OrdinalIgnoreCase))
      {
        var entryStream = zipReader.OpenEntryStream();
        var logicalLength = (zipReader.Entry.Size / 2352L) * 2048L;
        var demuxed = new Mode1RawSectorStream(entryStream, logicalLength);
        return new BinStreamHandle(zipReader, zipStream, new TempFileBufferedStream(demuxed, logicalLength));
      }
    }

    zipReader.Dispose();
    zipStream.Dispose();
    throw new FileNotFoundException($"Could not locate image file inside ZIP archive", expectedFile);
  }

  private static BinStreamHandle OpenBinFromDirectStream(Stream httpStream, long? contentLength)
  {
    if (contentLength is null)
    {
      throw new InvalidDataException("HTTP response has no Content-Length, cannot demux .bin stream");
    }

    var logicalLength = (contentLength.Value / 2352L) * 2048L;
    var demuxed = new Mode1RawSectorStream(httpStream, logicalLength);
    return new BinStreamHandle(null, httpStream, new TempFileBufferedStream(demuxed, logicalLength));
  }

  private sealed class BinStreamHandle : IDisposable
  {
    private readonly IReader? _zipReader;

    public BinStreamHandle(IReader? zipReader, Stream sourceStream, TempFileBufferedStream stream)
    {
      _zipReader = zipReader;
      SourceStream = sourceStream;
      Stream = stream;
    }

    public Stream SourceStream { get; }
    public TempFileBufferedStream Stream { get; }

    public void Dispose()
    {
      // Demuxed spool first, then the zip reader, then the source.
      Stream.Dispose();
      _zipReader?.Dispose();
      SourceStream.Dispose();
    }
  }

  /// <summary>
  /// Installs a zip containing a single .iso, streamed from HTTP
  /// through a temp-file buffer, so only the ISO prefix actually
  /// needed is decompressed.
  ///
  /// Retried once on failure; files extracted before the failure
  /// restore from the per-file cache on the second pass.
  /// </summary>
  private async Task ExtractFromZipIsoSource(
    DiscImageSource source,
    IDownloadEventVisitor downloadEventVisitor,
    string installPath,
    Func<CDReader, Task> onIsoOpen
  )
  {
    Exception? lastException = null;
    for (int attempt = 0; attempt < 2; attempt++)
    {
      try
      {
        await InstallFromHttpZip(source, downloadEventVisitor, installPath, onIsoOpen);
        return;
      }
      catch (Exception ex)
      {
        lastException = ex;
      }
    }

    throw new GameDataDownloadException(
      $"Failed to install disc image '{source.Config.File}' from {source.Config.Url}",
      lastException
    );
  }

  private async Task InstallFromHttpZip(
    DiscImageSource source,
    IDownloadEventVisitor downloadEventVisitor,
    string installPath,
    Func<CDReader, Task> onIsoOpen
  )
  {
    downloadEventVisitor.Visit(new StartDiscImageDownloadEvent(source));

    using var client = new HttpClient();
    client.Timeout = Timeout.InfiniteTimeSpan;
    client.DefaultRequestHeaders.UserAgent.ParseAdd("NCO-Launcher");
    using var response = await client.GetAsync(source.Config.Url, HttpCompletionOption.ResponseHeadersRead);
    response.EnsureSuccessStatusCode();
    await using var httpStream = await response.Content.ReadAsStreamAsync();

    using var iso = OpenIsoFromZipStream(httpStream, source.Config.File);
    await InstallFromIsoStream(iso.Stream, source, downloadEventVisitor, installPath, onIsoOpen);
    downloadEventVisitor.Visit(new FinishDiscImageDownloadEvent(source));
  }

  /// <summary>
  /// Finds the expected entry in a zip stream and wraps its decompressed
  /// stream in a temp-file-backed growing buffer. The returned handle
  /// owns the zip reader and source stream; disposing it releases all.
  /// </summary>
  private static ZipIsoHandle OpenIsoFromZipStream(Stream zipStream, string expectedFile)
  {
    var zipReader = ReaderFactory.OpenReader(zipStream);

    while (zipReader.MoveToNextEntry())
    {
      if (string.Equals(zipReader.Entry.Key, expectedFile, StringComparison.OrdinalIgnoreCase))
      {
        var entryStream = zipReader.OpenEntryStream();
        return new ZipIsoHandle(zipReader, zipStream, new TempFileBufferedStream(entryStream, zipReader.Entry.Size));
      }
    }

    zipReader.Dispose();
    zipStream.Dispose();
    throw new FileNotFoundException($"Could not locate image file inside ZIP archive", expectedFile);
  }

  // EXPERIMENTAL: installer audio clips, fetched from the zip in
  // InstallerAudioConfig. Every clip lives in the MIX file at the
  // start of the ISO, so the zip entry streams through
  // TempFileBufferedStream and only the ISO prefix up to the clip is
  // decompressed. Decoded WAVs are cached under streaming-probe/.
  public Task<string> GrabDosInstallerWavAsync(InstallerAudioConfig config, string clip) =>
    GrabSingleAsync(config, clip);

  // By MIX index, for entries whose filename cannot be recovered
  // from their CRC (cached as AUDMIX-NN.wav).
  public Task<string> GrabDosInstallerWavByIndexAsync(InstallerAudioConfig config, int index) =>
    GrabSingleAsync(config, $"AUDMIX-{index:D2}");

  // Decodes every requested clip that is not already cached, in a
  // single HTTP pass over the zip: one ISO spool, one AUD.MIX open.
  // A clip that fails is logged and skipped, the rest still cache.
  public async Task PrewarmDosInstallerWavCacheAsync(InstallerAudioConfig config, IEnumerable<string> clips)
  {
    var missing = clips
      .Select(ResolveClip)
      .Where(c => !IsCached(Path.Join(paths.NcoCachePath, "streaming-probe", c.CacheFileName)))
      .ToList();

    if (missing.Count == 0)
    {
      Console.WriteLine($"[experimental] installer WAV cache already warm ({clips.Count()} clips)");
      return;
    }

    var stopwatch = Stopwatch.StartNew();
    Console.WriteLine($"[experimental] pre-warming installer WAV cache: {missing.Count} of {clips.Count()} clips");

    using var client = new HttpClient();
    client.Timeout = Timeout.InfiniteTimeSpan;
    client.DefaultRequestHeaders.UserAgent.ParseAdd("NCO-Launcher");
    var response = await client.GetAsync(config.Url, HttpCompletionOption.ResponseHeadersRead);
    response.EnsureSuccessStatusCode();
    var httpStream = await response.Content.ReadAsStreamAsync();

    var isoHandle = OpenIsoFromZipStream(httpStream, config.File);
    var iso = new CDReader(isoHandle.Stream, true);

    if (!iso.FileExists(config.MixFile))
    {
      DisposeInBackground(response, httpStream, isoHandle);
      throw new FileNotFoundException($"'{config.MixFile}' not found in ISO image");
    }

    var mixStream = iso.OpenFile(config.MixFile, FileMode.Open);
    var mix = new MixFileReader(mixStream);

    foreach (var clip in missing)
    {
      try
      {
        await WriteClipWavAsync(mix, clip, isoHandle.Stream);
      }
      catch (Exception ex)
      {
        Console.Error.WriteLine($"[experimental] pre-warm failed for {clip.Description}: {ex.GetType().Name}: {ex.Message}");
      }
    }

    iso.Dispose();
    mix.Dispose();
    mixStream.Dispose();
    Console.WriteLine(
      $"[experimental] pre-warm done in {stopwatch.ElapsedMilliseconds} ms, spooled {isoHandle.Stream.BufferedLength} of {isoHandle.Stream.Length} ISO bytes " +
      $"({100.0 * isoHandle.Stream.BufferedLength / isoHandle.Stream.Length:F2}%)"
    );

    DisposeInBackground(response, httpStream, isoHandle);
  }

  private async Task<string> GrabSingleAsync(InstallerAudioConfig config, string clip)
  {
    var resolved = ResolveClip(clip);
    var destPath = Path.Join(paths.NcoCachePath, "streaming-probe", resolved.CacheFileName);
    if (IsCached(destPath))
    {
      Console.WriteLine($"[experimental] using cached {destPath}");
      return destPath;
    }

    Console.WriteLine($"[experimental] grabbing {resolved.Description} from {config.MixFile} in {config.File}");

    using var client = new HttpClient();
    client.Timeout = Timeout.InfiniteTimeSpan;
    client.DefaultRequestHeaders.UserAgent.ParseAdd("NCO-Launcher");
    var response = await client.GetAsync(config.Url, HttpCompletionOption.ResponseHeadersRead);
    response.EnsureSuccessStatusCode();
    var httpStream = await response.Content.ReadAsStreamAsync();

    var isoHandle = OpenIsoFromZipStream(httpStream, config.File);
    var iso = new CDReader(isoHandle.Stream, true);

    if (!iso.FileExists(config.MixFile))
    {
      DisposeInBackground(response, httpStream, isoHandle);
      throw new FileNotFoundException($"'{config.MixFile}' not found in ISO image");
    }

    var mixStream = iso.OpenFile(config.MixFile, FileMode.Open);
    var mix = new MixFileReader(mixStream);
    await WriteClipWavAsync(mix, resolved, isoHandle.Stream);
    iso.Dispose();
    mix.Dispose();
    mixStream.Dispose();
    DisposeInBackground(response, httpStream, isoHandle);
    return destPath;
  }

  // Disposing a zip entry stream drains the rest of the DEFLATE
  // stream (the remaining ~350 MB of the zip), which blocked the
  // caller for ~10 s. Dispose on a background thread instead, in
  // reverse order (iso handle, then HTTP stream, then response).
  private static void DisposeInBackground(params IDisposable[] disposables)
  {
    _ = Task.Run(() =>
    {
      for (int i = disposables.Length - 1; i >= 0; i--)
      {
        try
        {
          disposables[i].Dispose();
        }
        catch (Exception ex)
        {
          Console.Error.WriteLine($"[experimental] background disposal failed: {ex.GetType().Name}: {ex.Message}");
        }
      }
    });
  }

  private static bool IsCached(string destPath) =>
    File.Exists(destPath) && new FileInfo(destPath).Length > 44;

  private static (string CacheFileName, string Description, Func<MixFileReader, Stream> OpenClip) ResolveClip(string clip)
  {
    if (clip.StartsWith("AUDMIX-", StringComparison.Ordinal) && int.TryParse(clip.AsSpan(7), out var index))
    {
      return ($"AUDMIX-{index:D2}.wav", $"AUDMIX-{index:D2} (MIX entry #{index})", mix => mix.OpenEntryByIndex(index));
    }

    return ($"{clip}.wav", clip, mix => mix.OpenEntry(clip));
  }

  private async Task WriteClipWavAsync(
    MixFileReader mix,
    (string CacheFileName, string Description, Func<MixFileReader, Stream> OpenClip) clip,
    TempFileBufferedStream isoStream
  )
  {
    var destPath = Path.Join(paths.NcoCachePath, "streaming-probe", clip.CacheFileName);
    using var clipStream = clip.OpenClip(mix);
    using var wavStream = new SosAudWavStream(clipStream);

    Console.WriteLine(
      $"[experimental] {clip.Description}: AUD header read: {wavStream.Rate} Hz, {wavStream.UncompSize} PCM bytes, " +
      $"spooled {isoStream.BufferedLength} of {isoStream.Length} ISO bytes " +
      $"({100.0 * isoStream.BufferedLength / isoStream.Length:F2}%)"
    );

    Directory.CreateDirectory(Path.GetDirectoryName(destPath)!);
    var tempPath = destPath + ".tmp";
    await using (var destStream = File.Open(tempPath, FileMode.Create, FileAccess.Write))
    {
      await wavStream.CopyToAsync(destStream);
    }

    File.Move(tempPath, destPath, overwrite: true);
    Console.WriteLine($"[experimental] wrote {destPath} ({wavStream.Length} bytes)");
  }

  private async Task InstallFromIsoStream(
    Stream isoStream,
    DiscImageSource source,
    IDownloadEventVisitor downloadEventVisitor,
    string installPath,
    Func<CDReader, Task> onIsoOpen
  )
  {
    using var iso = new CDReader(isoStream, true);

    downloadEventVisitor.Visit(new StartDiscImageFileScanEvent(source));

    await onIsoOpen(iso);

    await ScanDiscImageFiles(iso, source, downloadEventVisitor, installPath);

    downloadEventVisitor.Visit(new FinishDiscImageFileScanEvent(source));
  }

  private sealed class ZipIsoHandle : IDisposable
  {
    private readonly IReader _zipReader;

    public ZipIsoHandle(IReader zipReader, Stream zipStream, TempFileBufferedStream stream)
    {
      _zipReader = zipReader;
      ZipStream = zipStream;
      Stream = stream;
    }

    public Stream ZipStream { get; }
    public TempFileBufferedStream Stream { get; }

    public void Dispose()
    {
      // Entry stream (owned by Stream) first, then the reader, then
      // the zip source itself.
      Stream.Dispose();
      _zipReader.Dispose();
      ZipStream.Dispose();
    }
  }

  private async Task ExtractFromDownloadedImage(
    DiscImageSource source,
    IDownloadEventVisitor downloadEventVisitor,
    Bin2IsoService bin2IsoService,
    string installPath,
    Func<CDReader, Task> onIsoOpen
  )
  {
    var imagePath = Path.Join(paths.NcoCachePath, source.Config.File);

    // fetch ISO image (if required)
    try
    {
      if (await FetchCncIsoIfMissing(source, imagePath, downloadEventVisitor))
      {
        downloadEventVisitor.Visit(new FinishDiscImageDownloadEvent(source));
      }
    }
    catch (Exception ex)
    {
      throw new GameDataDownloadException(
        $"Failed to fetch CNC ISO '{source.Config.File}' from: {source.Config.Url}",
        ex
      );
    }

    if (Path.GetExtension(imagePath).Equals(".bin", StringComparison.OrdinalIgnoreCase))
    {
      // Fast path: bridge the MODE1/2352 raw dump to a 2048-byte
      // logical stream DiscUtils can parse, skipping conversion.
      try
      {
        await using var binStream = File.Open(imagePath, FileMode.Open, FileAccess.Read);
        using var logicalStream = new Mode1RawSectorStream(binStream);
        await InstallFromIsoStream(logicalStream, source, downloadEventVisitor, installPath, onIsoOpen);
        return;
      }
      catch (Exception ex)
      {
        // Not a plain MODE1/2352 dump, or the bridge failed part-way.
        // Files extracted before the failure restore from the
        // per-file cache on the converted path below.
        await Console.Error.WriteLineAsync(
          $"WARN: MODE1 raw stream bridge failed for '{source.Config.File}' ({ex.GetType().Name}: {ex.Message}); converting with bin2iso instead"
        );
      }

      try
      {
        downloadEventVisitor.Visit(new ConvertDiscImageEvent(source, "bin", "iso"));
        imagePath = await bin2IsoService.ConvertBinToIso(imagePath);
      }
      catch (Exception ex)
      {
        throw new GameDataDownloadException($"Failed to convert bin image to ISO: {source.Config.File}", ex);
      }
    }

    // open ISO image and extract files
    try
    {
      await using var isoStream = File.Open(imagePath, FileMode.Open, FileAccess.Read);
      using var iso = new CDReader(isoStream, true);

      downloadEventVisitor.Visit(new StartDiscImageFileScanEvent(source));

      await onIsoOpen(iso);

      await ScanDiscImageFiles(iso, source, downloadEventVisitor, installPath);

      downloadEventVisitor.Visit(new FinishDiscImageFileScanEvent(source));
    }
    catch (Exception ex)
    {
      throw new GameDataDownloadException($"Failed to open ISO disc image: {source.DisplayNameOrName}", ex);
    }
  }

  private async Task DownloadGameDiscImageFiles(
    GameDataConfig dataConfig,
    IDownloadEventVisitor downloadEventVisitor,
    Bin2IsoService bin2IsoService,
    Action<Bitmap>? onSplashScreenLoaded,
    string installPath
  )
  {
    // TODO: Allow user to select source and pass into this method to filter (instead of first)
    var primarySources = dataConfig.EnabledPrimaryDiscImages;
    var fallbackSourcesByDiscName = dataConfig.EnabledFallbackDiscImages;

    // validate we have a primary source for all enabled images
    var discImagesMissingSources = dataConfig.EnabledDiscImages
      .Where(e => primarySources.All(s => s.Name != e.Name))
      .Select(e => e.Name)
      .ToList();

    if (discImagesMissingSources.Count > 0)
    {
      throw new GameDataDownloadException(
        $"Launcher config is invalid, the following disc image(s) have no source defined: " +
        $"{string.Join(",", discImagesMissingSources)}"
      );
    }

    for (var discImageIdx = 0; discImageIdx < dataConfig.EnabledDiscImages.Count; discImageIdx++)
    {
      var primarySource = primarySources[discImageIdx];

      try
      {
        // attempt to source game data from primary source first
        await ExtractGameDataFromDiscImage(
          primarySource,
          downloadEventVisitor,
          bin2IsoService,
          installPath,
          i => OnIsoOpen(primarySource, i)
        );
      }
      catch (GameDataDownloadException primaryException)
      {
        if (!fallbackSourcesByDiscName.TryGetValue(primarySource.Name, out var fallbackSources)
            || fallbackSources.Count < 1)
        {
          // no fallback source available
          throw;
        }

        // there is at least one fallback source, let the installer know we are attempting it
        downloadEventVisitor.Visit(
          new DownloadFallbackEvent(
            dataConfig,
            primarySource.Config,
            fallbackSources.First().Config,
            primaryException)
        );

        // try all fallback sources
        for (var fallbackIdx = 0; fallbackIdx < fallbackSources.Count; fallbackIdx++)
        {
          var fallbackSource = fallbackSources[fallbackIdx];
          var nextFallbackSource = fallbackSources.ElementAtOrDefault(fallbackIdx + 1);

          try
          {
            await ExtractGameDataFromDiscImage(
              fallbackSource,
              downloadEventVisitor,
              bin2IsoService,
              installPath,
              i => OnIsoOpen(fallbackSource, i)
            );

            break;
          }
          catch (GameDataDownloadException fallbackException)
          {
            if (nextFallbackSource is null)
            {
              // no more fallbacks, so just throw error
              throw;
            }

            downloadEventVisitor.Visit(
              new DownloadFallbackEvent(
                dataConfig,
                fallbackSource.Config,
                nextFallbackSource.Config,
                fallbackException)
            );
          }
        }
      }
    }

    return;

    async Task OnIsoOpen(DiscImageSource imageSource, CDReader iso)
    {
      if (onSplashScreenLoaded is not null && imageSource.HasSplashScreenFile && iso.FileExists(imageSource.SplashScreenFile))
      {
        await using var fileStream = iso.OpenFile(imageSource.SplashScreenFile, FileMode.Open);
        onSplashScreenLoaded(Bitmap.DecodeToHeight(fileStream, 480));
      }
    }
  }

  public async Task Download(
    IDownloadEventVisitor downloadEventVisitor,
    Bin2IsoService bin2IsoService,
    Action<Bitmap>? onSplashScreenLoaded
  )
  {
    GameDataConfig? currentGame = null;

    try
    {
      var installRoot = OperatingSystem.IsMacOS()
        ? paths.LocalApplicationDataPath
        : configService.Config.Nco.PendingInstallPath;

      Directory.CreateDirectory(paths.NcoCachePath);

      foreach (var game in configService.Config.EnabledGames)
      {
        currentGame = game;
        var installPath = Path.Join(installRoot, game.InstallPostfix);

        Directory.CreateDirectory(installPath);
        downloadEventVisitor.Visit(new StartDownloadGameDataEvent(game));

        await DownloadGameDiscImageFiles(game, downloadEventVisitor, bin2IsoService, onSplashScreenLoaded, installPath);

        foreach (var zipUrl in game.EnabledZipUrlSpecs)
        {
          await ExtractGameZipUrlFiles(zipUrl, downloadEventVisitor, installPath);
        }

        foreach (var innoSetupArchive in game.EnabledInnoSetupArchiveSpecs)
        {
          await ExtractGameInnoSetupArchiveFiles(innoSetupArchive, downloadEventVisitor, installPath);
        }

        downloadEventVisitor.Visit(new FinishDownloadGameDataEvent(game));
      }
    }
    catch (Exception ex)
    {
      downloadEventVisitor.Visit(new DownloadGameDataErrorEvent(currentGame, ex));
    }
  }
}

