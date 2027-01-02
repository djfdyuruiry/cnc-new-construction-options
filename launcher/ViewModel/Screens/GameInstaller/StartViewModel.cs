using System;
using System.Reactive;
using System.Threading.Tasks;

using ReactiveUI;

using CNC.NCO.Launcher.Service;

namespace CNC.NCO.Launcher.ViewModel.Screens.GameInstaller;

public class StartViewModel : ScreenViewModelBase
{
  public ReactiveCommand<Unit, IRoutableViewModel> Next { get; }

  public StartViewModel(IScreen hostScreen, InstallerAudioService installerAudio)
    : base("start-installer", hostScreen)
  {
    Next = ReactiveCommand.CreateFromObservable(() =>
    {
      // custom install path not supported on macOS
      return OperatingSystem.IsMacOS()
        ? HostScreen.Router.NavigateTo<SelectGameDataViewModel>()
        : HostScreen.Router.NavigateTo<SelectInstallPathViewModel>();
    });

    // EXPERIMENTAL: intro clips, then the looping track.
    SafeWhenNavigatedTo(() =>
    {
      installerAudio.BeginInstallJourney();
      _ = Task.Run(async () =>
      {
        try
        {
          // drive off the pre-warmed cache from here on; the
          // remaining clips pre-warm in the background
          await installerAudio.PrewarmIntroCacheAsync();
          installerAudio.StartRemainingPrewarm();
          await installerAudio.PlayIntroThenStartLoopAsync();
        }
        catch (Exception ex)
        {
          Console.Error.WriteLine($"[experimental] intro installer audio failed: {ex.GetType().Name}: {ex.Message}");
        }
      });
    });
  }
}
