using System.IO;
using System.Linq;
using System.Reactive;
using System.Threading.Tasks;

using Avalonia.Platform.Storage;
using ReactiveUI;

using CNC.NCO.Launcher.Config;
using CNC.NCO.Launcher.Model;
using CNC.NCO.Launcher.Service;

namespace CNC.NCO.Launcher.ViewModel.Screens.GameInstaller;

public class SelectInstallPathViewModel : ScreenViewModelBase
{
  private readonly IStorageProvider _storageProvider;
  private readonly InstallerAudioService _installerAudio;
  private bool _directoryClipsPlayed;
  private NewConstructionOptions? _nco;

  public NewConstructionOptions? Nco
  {
    get => _nco;
    set => this.RaiseAndSetIfChanged(ref _nco, value);
  }

  public ReactiveCommand<Unit, Unit> Browse { get; }
  public ReactiveCommand<Unit, IRoutableViewModel> Next { get; }

  public SelectInstallPathViewModel(
    IScreen hostScreen,
    LauncherConfigService configService,
    PathsConfig paths,
    MainWindow hostWindow,
    InstallerAudioService installerAudio
  ) : base("select-install-path", hostScreen)
  {
    _storageProvider = hostWindow.StorageProvider;
    _installerAudio = installerAudio;

    Browse = ReactiveCommand.CreateFromTask(BrowseForInstallPath);
    Next = ReactiveCommand.CreateFromObservable(() =>
    {
      // stop this screen's clips if they are still playing
      _installerAudio.StopOneShotClips();
      _installerAudio.Play(InstallerAudioClipKind.DirSelectNext);
      return HostScreen.Router.NavigateTo<SelectGameDataViewModel>();
    });

    SafeWhenNavigatedTo(() =>
    {
      Nco = configService.Config.Nco;
      // default or existing path
      Nco.PendingInstallPath = string.IsNullOrWhiteSpace(Nco.InstallPath) ? paths.NcoAppDataPath : Nco.InstallPath;

      // EXPERIMENTAL: directory picker clips, played in the background
      // while the user picks a directory. After EVA2, branch on
      // whether the pending directory already exists on disk: EVA8
      // (exists) or EVA4 (change). The background loop is started
      // by StartViewModel, after the intro.
      if (!_directoryClipsPlayed)
      {
        _directoryClipsPlayed = true;
        var directoryExists = !string.IsNullOrWhiteSpace(Nco.PendingInstallPath)
          && Directory.Exists(Nco.PendingInstallPath);
        _installerAudio.PlaySequence(
          InstallerAudioClipKind.DirectoryPicker,
          directoryExists
            ? InstallerAudioClipKind.DirectoryExists
            : InstallerAudioClipKind.DirectoryPickerChange
        );
      }
    });
  }

  private async Task BrowseForInstallPath()
  {
    var installFolders = await _storageProvider.OpenFolderPickerAsync(new FolderPickerOpenOptions
    {
      AllowMultiple = false,
      Title = "Select Install Path",
      SuggestedStartLocation = await _storageProvider.TryGetFolderFromPathAsync(Nco!.InstallPath)
    });

    if (installFolders.Any())
    {
      Nco.PendingInstallPath = installFolders[0].Path.AbsolutePath;
    }
  }
}
