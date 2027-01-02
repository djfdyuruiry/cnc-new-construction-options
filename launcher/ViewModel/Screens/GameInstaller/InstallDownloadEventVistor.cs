using System;
using System.Linq;
using System.Runtime.Versioning;

using Avalonia.Threading;

using CNC.NCO.Launcher.Model;
using CNC.NCO.Launcher.Model.Events.Download;
using CNC.NCO.Launcher.Model.ViewModel;
using CNC.NCO.Launcher.Service;

namespace CNC.NCO.Launcher.ViewModel.Screens.GameInstaller;

internal sealed class InstallDownloadEventVisitor(InstallGameViewModel host, InstallerAudioService installerAudio) : IDownloadEventVisitor
{
  private Action<string>? _installLogCallback;
  private ItemToBeInstalled<DiscImageSource>? _currentDiscImage;
  private ModOrAddonItem? _currentModOrAddon;

  public void SetInstallLogCallback(Action<string> callback)
  {
    _installLogCallback = callback;
  }

  private void AppendToInstallLog(string line) => _installLogCallback?.Invoke(line + Environment.NewLine);

  // Events arrive on the install Task.Run thread; UI-bound
  // properties must only be raised on the UI thread, otherwise
  // bindings never refresh (spinning / ticks never appeared).
  private static void OnUiThread(Action action) => Dispatcher.UIThread.Post(action);

  // game data install
  public void Visit(ConvertDiscImageEvent e) =>
    AppendToInstallLog($"Converting disc image to ISO format: {e.Image.Config.File}");

  public void Visit(StartDiscImageDownloadEvent e)
  {
    AppendToInstallLog($"Downloading disc image {e.Image.Config.File} from source: {e.Image.Config.DisplayName}");

    _currentDiscImage = host.DiscImages!.FirstOrDefault(d => Equals(d.Item, e.Image));

    if (_currentDiscImage is null)
    {
      Console.Error.WriteLine(
        $"WARN: {nameof(StartDiscImageFileScanEvent)} received with disc image {e.Image.Config.File} " +
        $"that was not found in view model property '{nameof(host.DiscImages)}'"
      );
      return;
    }

    var current = _currentDiscImage;
    OnUiThread(() => current.Installing = true);
  }

  public void Visit(WriteGameDataFileEvent e) =>
    AppendToInstallLog($"Writing game data file: {e.File} to {e.DestPath}");

  public void Visit(StartDownloadGameDataEvent e) =>
    AppendToInstallLog($"Starting data download(s) for game: {e.GameData.DisplayName}");

  public void Visit(StartDiscImageFileScanEvent e)
  {
    AppendToInstallLog($"Scanning files in disc image source: {e.Source.Config.File}");

    _currentDiscImage = host.DiscImages!.FirstOrDefault(d => Equals(d.Item, e.Source));

    if (_currentDiscImage is null)
    {
      Console.Error.WriteLine(
        $"WARN: {nameof(StartDiscImageFileScanEvent)} received with disc image {e.Source.Config.File} " +
        $"that was not found in view model property '{nameof(host.DiscImages)}'"
      );
      return;
    }

    var current = _currentDiscImage;
    OnUiThread(() => current.Installing = true);
  }

  public void Visit(FinishDiscImageDownloadEvent e) =>
    AppendToInstallLog($"Game disc downloaded: {e.Image.DisplayNameOrName}");

  public void Visit(FinishDiscImageFileScanEvent e)
  {
    AppendToInstallLog($"Disc image file scan complete: {e.Source.Config.File}");

    if (_currentDiscImage is null)
    {
      Console.Error.WriteLine(
        $"WARN: {nameof(FinishDiscImageFileScanEvent)} received but {nameof(_currentDiscImage)} is null"
      );
      return;
    }

    var current = _currentDiscImage;
    OnUiThread(() =>
    {
      current.Installing = false;
      current.Installed = true;
      current.Errored = false;
    });
    // EXPERIMENTAL: item-installed clip
    installerAudio.Play(InstallerAudioClipKind.ItemInstalled);
  }

  public void Visit(FinishDownloadGameDataEvent e) =>
    AppendToInstallLog($"Game data install complete: {e.GameData.DisplayName}");

  // mods/addons install
  public void Visit(StartZipUrlDownloadEvent e)
  {
    AppendToInstallLog($"Starting zip url download: {e.Spec.Url}");

    _currentModOrAddon = host.ModsAndAddons!.FirstOrDefault(m => Equals(m.Spec, e.Spec));

    if (_currentModOrAddon is null)
    {
      Console.Error.WriteLine(
        $"WARN: {nameof(StartZipUrlDownloadEvent)} received with zip spec {e.Spec.DisplayNameOrName} " +
        $"that was not found in view model property '{nameof(host.ModsAndAddons)}'"
      );
      return;
    }

    var current = _currentModOrAddon;
    OnUiThread(() => current.Installing = true);
  }

  public void Visit(FinishZipUrlDownloadEvent e)
  {
    AppendToInstallLog($"Zip url download complete: {e.Spec.Url}");

    if (_currentModOrAddon is null)
    {
      Console.Error.WriteLine(
        $"WARN: {nameof(FinishZipUrlDownloadEvent)} received but {nameof(_currentModOrAddon)} is null"
      );
      return;
    }

    var current = _currentModOrAddon;
    OnUiThread(() =>
    {
      current.Installing = false;
      current.Installed = true;
      current.Errored = false;
    });
    // EXPERIMENTAL: item-installed clip
    installerAudio.Play(InstallerAudioClipKind.ItemInstalled);
  }

  public void Visit(StartInnoSetupArchiveDownloadEvent e)
  {
    AppendToInstallLog($"Starting Inno Setup archive download: {e.Archive.DisplayNameOrName}");

    _currentModOrAddon = host.ModsAndAddons!.FirstOrDefault(m => Equals(m.Spec, e.Archive));

    if (_currentModOrAddon is null)
    {
      Console.Error.WriteLine(
        $"WARN: {nameof(StartInnoSetupArchiveDownloadEvent)} received with archive {e.Archive.DisplayNameOrName} " +
        $"that was not found in view model property '{nameof(host.ModsAndAddons)}'"
      );
      return;
    }

    var current = _currentModOrAddon;
    OnUiThread(() => current.Installing = true);
  }

  public void Visit(FinishInnoSetupArchiveDownloadEvent e)
  {
    AppendToInstallLog($"Inno Setup archive download complete: {e.Archive.DisplayNameOrName}");

    if (_currentModOrAddon is null)
    {
      Console.Error.WriteLine(
        $"WARN: {nameof(FinishInnoSetupArchiveDownloadEvent)} received but {nameof(_currentModOrAddon)} is null"
      );
      return;
    }

    var current = _currentModOrAddon;
    OnUiThread(() =>
    {
      current.Installing = false;
      current.Installed = true;
      current.Errored = false;
    });
    // EXPERIMENTAL: item-installed clip
    installerAudio.Play(InstallerAudioClipKind.ItemInstalled);
  }

  // error handling
  public void Visit(DownloadFallbackEvent e)
  {
    AppendToInstallLog($"Primary game data source '{e.FailedSource.DisplayName}' failed, falling back to " +
                       $"secondary source '{e.FallbackSource.DisplayName}': {e.Error}");
  }

  public void Visit(DownloadGameDataErrorEvent e)
  {
    var gamePlaceholder = e.GameData is not null ? $" '{e.GameData!.DisplayName}'" : string.Empty;
    AppendToInstallLog($"Error installing{gamePlaceholder} game data: {e.Error}");

    // read synchronously by InstallWith; not bound in XAML
    host.HasErrored = true;

    if (_currentModOrAddon is not null)
    {
      var current = _currentModOrAddon;
      OnUiThread(() =>
      {
        current.Installing = false;
        current.Installed = false;
        current.Errored = true;
      });
      return;
    }

    if (_currentDiscImage is null)
    {
      Console.Error.WriteLine(
        $"WARN: {nameof(DownloadGameDataErrorEvent)} received but {nameof(_currentDiscImage)} is null"
      );
      return;
    }

    var disc = _currentDiscImage;
    OnUiThread(() =>
    {
      disc.Installing = false;
      disc.Installed = false;
      disc.Errored = true;
    });
  }

  // nco github release lookup
  public void Visit(FetchNcoReleaseEvent e) =>
    AppendToInstallLog($"Fetching info on the latest version of NCO game engine");

  // game engine install
  public void Visit(StartNcoReleaseDownloadEvent e)
  {
    AppendToInstallLog($"Downloading NCO game engine");

    OnUiThread(() =>
    {
      host.Nco!.Installed = false;
      host.Nco.Installing = true;
      host.Nco.Errored = false;
    });
  }

  [SupportedOSPlatform("windows")]
  public void Visit(FetchMsvcRuntimeEvent e) =>
    AppendToInstallLog("Ensuring MSVC runtime is installed - please accept any UAC prompts");

  public void Visit(ShortcutCreatedEvent e) =>
    AppendToInstallLog($"Created desktop shortcut for '{e.Name}'");

  public void Visit(FinishNcoReleaseDownloadEvent e)
  {
    AppendToInstallLog($"NCO game engine installed");

    OnUiThread(() =>
    {
      host.Nco!.Installed = true;
      host.Nco.Installing = false;
      host.Nco.Errored = false;
    });
    // EXPERIMENTAL: item-installed clip
    installerAudio.Play(InstallerAudioClipKind.ItemInstalled);
  }

  public void Visit(DownloadNcoReleaseErrorEvent e)
  {
    AppendToInstallLog($"Error installing NCO game engine: {e.Error}");

    // read synchronously by InstallWith; not bound in XAML
    host.HasErrored = true;
    OnUiThread(() =>
    {
      host.Nco!.Errored = true;
      host.Nco.Installing = false;
      host.Nco.Installed = false;
    });
  }

  // launcher install
  public void Visit(StartNcoLauncherDownloadEvent e)
  {
    AppendToInstallLog($"Downloading NCO Launcher");

    OnUiThread(() =>
    {
      host.NcoLauncher!.Installing = true;
      host.NcoLauncher.Installed = false;
      host.NcoLauncher.Errored = false;
    });
  }

  public void Visit(FinishNcoLauncherDownloadEvent e)
  {
    AppendToInstallLog($"NCO Launcher installed");

    OnUiThread(() =>
    {
      host.NcoLauncher!.Installed = true;
      host.NcoLauncher.Installing = false;
      host.NcoLauncher.Errored = false;
    });
    // EXPERIMENTAL: item-installed clip
    installerAudio.Play(InstallerAudioClipKind.ItemInstalled);
  }

  public void Visit(DownloadNcoLauncherErrorEvent e)
  {
    AppendToInstallLog($"Error installing NCO Launcher: {e.Error}");

    // read synchronously by InstallWith; not bound in XAML
    host.HasErrored = true;
    OnUiThread(() =>
    {
      host.NcoLauncher!.Errored = true;
      host.NcoLauncher.Installing = false;
      host.NcoLauncher.Installed = false;
    });
  }
}
