using System.Reactive;

using ReactiveUI;

using CNC.NCO.Launcher.Config;
using CNC.NCO.Launcher.Model;
using CNC.NCO.Launcher.Service;

namespace CNC.NCO.Launcher.ViewModel.Screens.GameInstaller;

public class SelectGameDataViewModel : ScreenViewModelBase
{
  private LauncherConfig? _config;

  public LauncherConfig? Config
  {
    get => _config;
    set => this.RaiseAndSetIfChanged(ref _config, value);
  }

  public ReactiveCommand<Unit, IRoutableViewModel> Back { get; }

  public ReactiveCommand<Unit, IRoutableViewModel> Next { get; }

  public SelectGameDataViewModel(LauncherConfigService configService, IScreen hostScreen, InstallerAudioService installerAudio)
    : base("select-games", hostScreen)
  {
    Back = ReactiveCommand.CreateFromObservable(() =>
    {
      // stop any clips still playing from the previous screen
      installerAudio.StopOneShotClips();
      // persist toggles as the user navigates away
      configService.SaveUserConfig();
      return HostScreen.Router.NavigateTo<SelectInstallPathViewModel>();
    });
    Next = ReactiveCommand.CreateFromObservable(() =>
    {
      installerAudio.StopOneShotClips();
      configService.SaveUserConfig();
      return HostScreen.Router.NavigateTo<InstallGameViewModel>();
    });

    SafeWhenNavigatedTo(() =>
      Config = configService.Config
    );
  }
}
