using System.ComponentModel;
using System.Runtime.CompilerServices;

namespace CNC.NCO.Launcher.Model.ViewModel;

// display item for a zip url or Inno Setup archive, grouped by target game
public class ModOrAddonItem(object spec, string displayName) : INotifyPropertyChanged
{
  private bool _errored;
  private bool _installing;
  private bool _installed;

  public object Spec { get; } = spec;

  public string DisplayName { get; } = displayName;

  public bool Installing
  {
    get => _installing;
    set
    {
      _installing = value;
      OnPropertyChanged();
    }
  }

  public bool Installed
  {
    get => _installed;
    set
    {
      _installed = value;
      OnPropertyChanged();
    }
  }

  public bool Errored
  {
    get => _errored;
    set
    {
      _errored = value;
      OnPropertyChanged();
    }
  }

  public static ModOrAddonItem Build(ZipUrlSpec spec) =>
    new(spec, spec.DisplayNameOrName);

  public static ModOrAddonItem Build(InnoSetupArchiveSpec archive) =>
    new(archive, archive.DisplayNameOrName);

  public event PropertyChangedEventHandler? PropertyChanged;

  private void OnPropertyChanged([CallerMemberName] string? propertyName = null) =>
    PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(propertyName));
}
