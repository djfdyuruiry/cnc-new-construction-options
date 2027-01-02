using System;
using System.Reactive;
using System.Threading.Tasks;

using Avalonia;
using Avalonia.Controls.ApplicationLifetimes;
using ReactiveUI;

using CNC.NCO.Launcher.Config;
using CNC.NCO.Launcher.Model;
using CNC.NCO.Launcher.Service;
using CNC.NCO.Launcher.ViewModel.Screens;
using CNC.NCO.Launcher.ViewModel.Screens.GameInstaller;

namespace CNC.NCO.Launcher.ViewModel;

public class MainViewModel : ReactiveObject, IScreen
{
  private readonly LauncherConfigService _configService;
  private readonly InstallerAudioService _installerAudio;
  private NewConstructionOptions? _nco;
  private bool _installerEnabled;

  public RoutingState Router { get; } = new();

  public NewConstructionOptions? Nco
  {
    get => _nco;
    private set => this.RaiseAndSetIfChanged(ref _nco, value);
  }

  public bool InstallerEnabled
  {
    get => _installerEnabled;
    private set => this.RaiseAndSetIfChanged(ref _installerEnabled, value);
  }

  public ReactiveCommand<Unit, IRoutableViewModel> Install { get; }

  public ReactiveCommand<Unit, Unit> Play { get; }

  public ReactiveCommand<Unit, Unit> Exit { get; }

  public MainViewModel(LauncherConfigService configService, InstallerAudioService installerAudio)
  {
    _configService = configService;
    _installerAudio = installerAudio;

    Install = ReactiveCommand.CreateFromObservable(() =>
    {
      // kick off the clip pre-warm before the first install-flow
      // screen renders, so its audio is cache-driven
      _ = installerAudio.PrewarmIntroCacheAsync();
      installerAudio.StartRemainingPrewarm();
      return Router.NavigateTo<StartViewModel>();
    });

    // EXPERIMENTAL: going to Play mid-journey plays the exit clip
    // first; a plain switch to the play screen does not.
    Play = ReactiveCommand.CreateFromTask(async () =>
    {
      await _installerAudio.PlayJourneyExitClipIfActiveAsync();
      Router.NavigateTo<LaunchGameViewModel>().Subscribe();
    });

    // EXPERIMENTAL: exit clip (only mid-journey), waited on before
    // shutdown so it actually plays (audio failures are swallowed
    // by the service).
    Exit = ReactiveCommand.CreateFromTask(async () =>
    {
      await _installerAudio.PlayJourneyExitClipIfActiveAsync();
      (Application.Current?.ApplicationLifetime as IClassicDesktopStyleApplicationLifetime)?.Shutdown();
    });
  }

  public IObservable<IRoutableViewModel> NavigateToFirstScreen()
  {
    try
    {
      Nco = _configService.Config.Nco;
      InstallerEnabled = true;

      return Nco.Installed
        ? Router.NavigateTo<LaunchGameViewModel>()
        : Router.NavigateTo<StartViewModel>();
    }
    catch (Exception ex)
    {
      return Router.NavigateTo<LauncherErrorViewModel>(vm => vm.Error = ex);
    }
  }
}
