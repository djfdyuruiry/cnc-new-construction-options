using System;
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

    // extract the provided files from the installer into the cache
    try
    {
      await using var archiveStream = File.OpenRead(archivePath);
      using var package = new InnoSetupPackage(archiveStream, archive.PrimarySource.File);

      foreach (var file in archive.Provides)
      {
        using var extracted = package.GetStream(file)
          ?? throw new InvalidDataException($"File '{file}' not found in Inno Setup archive '{archive.Name}'");

        var destPath = Path.Join(downloadPath, file.ToLowerInvariant());

        await using var destFile = File.Open(destPath, FileMode.OpenOrCreate, FileAccess.Write);
        await extracted.CopyToAsync(destFile);

        downloadEventVisitor.Visit(new WriteGameDataFileEvent(file, destPath));
      }
    }
    catch (Exception ex)
    {
      throw new GameDataDownloadException(
        $"Failed to extract files from Inno Setup archive '{archive.Name}'",
        ex
      );
    }

    foreach (var file in archive.Provides)
    {
      var cachedPath = Path.Join(downloadPath, file.ToLowerInvariant());
      var destPath = Path.Join(installPath, file.ToLowerInvariant());

      File.Copy(cachedPath, destPath, true);

      downloadEventVisitor.Visit(new WriteGameDataFileEvent(file, destPath));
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

      foreach (var file in fileList.Value)
      {
        var fileName = file.Split(@"\").Last().ToLower();
        var destPath = Path.Join(outDir, fileName);

        await GameDiscUtils.ExtractFile(
          iso, downloadEventVisitor, source, file, destPath
        );
      }
    }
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

    // covert .bin to .iso (if required)
    if (Path.GetExtension(imagePath).Equals(".bin", StringComparison.OrdinalIgnoreCase))
    {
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
        ? paths.AppDataDirectoryPath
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

