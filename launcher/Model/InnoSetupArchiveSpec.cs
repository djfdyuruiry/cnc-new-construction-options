using System;
using System.ComponentModel;
using System.Linq;
using System.Runtime.CompilerServices;

using YamlDotNet.Serialization;

namespace CNC.NCO.Launcher.Model;

#pragma warning disable CS8618 // YAML deserialization populates these members
public class InnoSetupArchiveSpec : INotifyPropertyChanged
{
  private bool _enabled;

  public int SortOrder { get; set; }
  public string Name { get; set; }
  public string? DisplayName { get; set; }
  public bool Enabled
  {
    get => _enabled;
    set
    {
      _enabled = value;
      OnPropertyChanged();
    }
  }
  public InnoSetupArchiveSource[] Sources { get; set; }
  public ProvidedFile[] Provides { get; set; }
  public string? InfoUrl { get; set; }

  // virtual properties for processing and view models
  [YamlIgnore]
  public string DisplayNameOrName => DisplayName ?? Name;
  [YamlIgnore]
  public bool HasInfoUrl => InfoUrl is not null;
  [YamlIgnore]
  public GameDataConfig Game { get; set; }
  [YamlIgnore]
  public InnoSetupArchiveSource[] OrderedSources => Sources.OrderBy(s => s.SortOrder).ToArray();
  [YamlIgnore]
  public InnoSetupArchiveSource PrimarySource => OrderedSources.First();

  public event PropertyChangedEventHandler? PropertyChanged;

  public InnoSetupArchiveSpec()
  {
    Enabled = true;
  }

  public override bool Equals(object? obj) =>
    DisplayNameOrName.Equals((obj as InnoSetupArchiveSpec)?.DisplayNameOrName, StringComparison.Ordinal);

  public override int GetHashCode() => HashCode.Combine(DisplayNameOrName);

  protected virtual void OnPropertyChanged([CallerMemberName] string? propertyName = null) =>
    PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(propertyName));

}
