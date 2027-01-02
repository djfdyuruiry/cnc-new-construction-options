using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reactive.Disposables;
using System.Reactive.Linq;
using System.Threading.Tasks;

using Avalonia.Media.Imaging;
using DynamicData.Binding;
using ReactiveUI;

using CNC.NCO.Launcher.Config;
using CNC.NCO.Launcher.Model;
using CNC.NCO.Launcher.Model.Events.Download;
using CNC.NCO.Launcher.Model.ViewModel;
using CNC.NCO.Launcher.Service;
using Splat;

namespace CNC.NCO.Launcher.ViewModel.Screens.GameInstaller;

public class InstallGameViewModel : ScreenViewModelBase
{
  private readonly LauncherConfigService _configService;
  private readonly GameDataService _gameDataService;
  private readonly NcoReleaseService _releaseService;
  private readonly InstallerAudioService _installerAudio;
  private readonly PathsConfig _paths;

  private bool _isInstalling;
  private string _installLog;
  private Bitmap? _currentSplashScreen;
  private bool _hasErrored;
  private bool _installFinished;
  private IList<ItemToBeInstalled<DiscImageSource>>? _discImages;
  private IList<ModOrAddonItem>? _modsAndAddons;
  private bool _hasModsOrArchives;
  private ItemToBeInstalled<NewConstructionOptions>? _nco;
  private ItemToBeInstalled<NewConstructionOptions>? _ncoLauncher;

  public bool IsInstalling
  {
    get => _isInstalling;
    set => this.RaiseAndSetIfChanged(ref _isInstalling, value);
  }

  public string InstallLog
  {
    get => _installLog;
    set => this.RaiseAndSetIfChanged(ref _installLog, value);
  }

  public Bitmap? CurrentSplashScreen
  {
    get => _currentSplashScreen;
    set => this.RaiseAndSetIfChanged(ref _currentSplashScreen, value);
  }

  public bool HasErrored
  {
    get => _hasErrored;
    set => this.RaiseAndSetIfChanged(ref _hasErrored, value);
  }

  public bool InstallFinished
  {
    get => _installFinished;
    set => this.RaiseAndSetIfChanged(ref _installFinished, value);
  }

  public IList<ItemToBeInstalled<DiscImageSource>>? DiscImages
  {
    get => _discImages;
    set => this.RaiseAndSetIfChanged(ref _discImages, value);
  }

  // mods/addons grouped by game, in game display order (Tiberian Dawn before Red Alert)
  public IList<ModOrAddonItem>? ModsAndAddons
  {
    get => _modsAndAddons;
    set => this.RaiseAndSetIfChanged(ref _modsAndAddons, value);
  }

  public bool HasModsOrArchives
  {
    get => _hasModsOrArchives;
    set => this.RaiseAndSetIfChanged(ref _hasModsOrArchives, value);
  }

  public ItemToBeInstalled<NewConstructionOptions>? Nco
  {
    get => _nco;
    set => this.RaiseAndSetIfChanged(ref _nco, value);
  }

  public ItemToBeInstalled<NewConstructionOptions>? NcoLauncher
  {
    get => _ncoLauncher;
    set => this.RaiseAndSetIfChanged(ref _ncoLauncher, value);
  }

  public InstallGameViewModel(
    IScreen hostScreen,
    LauncherConfigService configService,
    GameDataService gameDataService,
    NcoReleaseService releaseService,
    InstallerAudioService installerAudio,
    PathsConfig paths
  ) : base("install-games", hostScreen)
  {
    _configService = configService;
    _gameDataService = gameDataService;
    _releaseService = releaseService;
    _installerAudio = installerAudio;
    _paths = paths;

    _installLog = string.Empty;

    IsInstalling = false;
    InstallFinished = false;
    HasErrored = false;

    SafeWhenNavigatedTo(() =>
    {
      Initialise();

      return new CompositeDisposable(
        this.WhenValueChanged(x => x.InstallFinished)
          .Where(x => x)
          .ObserveOn(RxApp.MainThreadScheduler)
          .InvokeCommand(ReactiveCommand.Create<bool>(GoToLaunchGameScreen)),
        ReactiveCommand.CreateFromTask(Install)
          .Execute()
          .ObserveOn(RxApp.TaskpoolScheduler)
          .Subscribe()
      );
    });
  }

  public void Initialise()
  {
    DiscImages = _configService.Config
      .EnabledDiscImages
      .Select(ItemToBeInstalled<DiscImageSource>.Build)
      .ToList();

    ModsAndAddons = _configService.Config
      .EnabledGames
      .SelectMany(game =>
        game.EnabledZipUrlSpecs.Select(ModOrAddonItem.Build)
          .Concat(game.EnabledInnoSetupArchiveSpecs.Select(ModOrAddonItem.Build))
      )
      .ToList();

    HasModsOrArchives = (ModsAndAddons?.Count ?? 0) > 0;

    Nco = ItemToBeInstalled<NewConstructionOptions>.Build(_configService.Config.Nco);
    NcoLauncher = ItemToBeInstalled<NewConstructionOptions>.Build(new NewConstructionOptions());

    // don't attempt to install launcher if previously installed
    // (we might be running that previously installed launcher now)
    NcoLauncher.Installed = _configService.Config.Nco.Installed;
  }

  public Task Install()
  {
    // EXPERIMENTAL: install-start clip (GUI journey only).
    _installerAudio.Play(InstallerAudioClipKind.InstallStart);

    var downloadVisitor = new InstallDownloadEventVisitor(this, _installerAudio);

    downloadVisitor.SetInstallLogCallback(s => InstallLog += s);

    return InstallWith(
      downloadVisitor,
      () => Locator.Current.GetService<Bin2IsoService>()!,
      b => CurrentSplashScreen = b,
      playJourneyClips: true
    );
  }

  public Task InstallWith(
    IDownloadEventVisitor downloadEventVisitor,
    Func<Bin2IsoService> bin2IsoServiceBuilder,
    Action<Bitmap>? onSplashScreenLoadedHandler = null,
    bool playJourneyClips = false
  )
  {
    return Task.Run(async () =>
    {
      var logFilePath = Path.Join(_paths.NcoAppDataPath, "install.log");

      if (Path.Exists(logFilePath))
      {
        File.Delete(logFilePath);
      }

      using var bin2IsoService = bin2IsoServiceBuilder();

      await _gameDataService.Download(
        downloadEventVisitor,
        bin2IsoService,
        onSplashScreenLoadedHandler
      );

      if (!HasErrored)
      {
        await _releaseService.Download(downloadEventVisitor);
      }

      InstallLog += HasErrored ? "Install failed to complete due to errors" : "Install complete";

      // EXPERIMENTAL: end the background music and play the
      // complete/error clips (GUI journey only). Complete clips are
      // awaited so InstallFinished - and the move to the play
      // screen - only happens once they have finished.
      if (playJourneyClips)
      {
        _installerAudio.StopBackgroundLoop();
        if (HasErrored)
        {
          _installerAudio.Play(InstallerAudioClipKind.InstallError);
        }
        else
        {
          // sound effect first, then the complete lines
          await _installerAudio.PlaySequenceAsync(
            InstallerAudioClipKind.InstallCompleteSoundEffect,
            InstallerAudioClipKind.InstallComplete,
            InstallerAudioClipKind.InstallCompleteSecondary
          );
        }

        _installerAudio.EndInstallJourney();
      }

      IsInstalling = false;
      InstallFinished = !HasErrored;

      await File.WriteAllTextAsync(logFilePath, InstallLog);
    });
  }

  private void GoToLaunchGameScreen(bool isInstalled)
  {
    if (!isInstalled)
    {
      return;
    }

    Nco!.Item.InstallPath = Nco.Item.PendingInstallPath;
    Nco.Item.Installed = isInstalled;

    if (OperatingSystem.IsMacOS())
    {
      // show user some guidance for using the app bundles
      HostScreen.Router.NavigateTo<MacOsGuideViewModel>();
      return;
    }
    
    HostScreen.Router.NavigateTo<LaunchGameViewModel>();
  }
}
