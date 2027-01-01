using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Linq;
using System.Runtime.CompilerServices;

using YamlDotNet.Serialization;

namespace CNC.NCO.Launcher.Model;

#pragma warning disable CS8618 // YAML deserialization populates these members
public class GameDataConfig : INotifyPropertyChanged
{
  private bool _enabled;
  private ZipUrlSpec[]? _zipUrls;
  private InnoSetupArchiveSpec[]? _innoSetupArchives;

  public int SortOrder { get; set; }
  public string Name { get; set; }
  public string DisplayName { get; set; }
  public string NcoZipPath { get; set; }
  public string InstallPostfix { get; set; }
  public string Binary { get; set; }
  public DiscImage[] DiscImages { get; set; }

  // link to the C&C Unofficial Patch download page (Tiberian Dawn only)
  public string? TdUnofficalPatchLink { get; set; }

  public ZipUrlSpec[]? ZipUrls
  {
    get => _zipUrls;
    set
    {
      _zipUrls = value?.Select(z =>
      {
        z.Game = this;
        return z;
      }).ToArray();
    }
  }

  public InnoSetupArchiveSpec[]? InnoSetupArchives
  {
    get => _innoSetupArchives;
    set
    {
      _innoSetupArchives = value?.Select(a =>
      {
        a.Game = this;
        return a;
      }).ToArray();
    }
  }

  public bool Enabled
  {
    get => _enabled;
    set
    {
      _enabled = value;
      OnPropertyChanged();
    }
  }

  // virtual properties for processing and view models
  [YamlIgnore]
  public IList<DiscImage> OrderedDiscImages => DiscImages.OrderBy(d => d.SortOrder).ToList();

  [YamlIgnore]
  public IList<DiscImage> EnabledDiscImages => OrderedDiscImages.Where(d => d.Enabled).ToList();

  [YamlIgnore]
  public IList<DiscImageSource> PrimaryDiscImages => DiscImages
    .Select(d =>
      new DiscImageSource(d)
      {
        Config = d.Sources.OrderBy(s => s.SortOrder).First()
      }
    )
    .ToList();


  [YamlIgnore]
  public IList<DiscImageSource> EnabledPrimaryDiscImages => PrimaryDiscImages
    .Where(d => d.Enabled)
    .ToList();

  [YamlIgnore]
  public IDictionary<string, List<DiscImageSource>> EnabledFallbackDiscImages => EnabledDiscImages
    .ToDictionary(
      d => d.Name,
      d => 
        d.Sources
          .OrderBy(s => s.SortOrder)
          .Skip(1)
          .Select(s =>
            new DiscImageSource(d)
            {
              Config = s
            }
          )
          .ToList()
    );

  [YamlIgnore]
  public IList<ZipUrlSpec> ZipUrlSpecs => (ZipUrls ?? []).OrderBy(z => z.SortOrder).ToList();

  [YamlIgnore]
  public IList<ZipUrlSpec> EnabledZipUrlSpecs => ZipUrlSpecs.Where(z => z.Enabled).ToList();

  [YamlIgnore]
  public IList<InnoSetupArchiveSpec> InnoSetupArchiveSpecs => (InnoSetupArchives ?? []).OrderBy(a => a.SortOrder).ToList();

  [YamlIgnore]
  public IList<InnoSetupArchiveSpec> EnabledInnoSetupArchiveSpecs => InnoSetupArchiveSpecs.Where(a => a.Enabled).ToList();

  [YamlIgnore]
  public bool HasModsOrArchives => ZipUrlSpecs.Count > 0 || InnoSetupArchiveSpecs.Count > 0;

  [YamlIgnore]
  public string PlatformBinary => OperatingSystem.IsWindows() ? $"{Binary}.exe" : Binary;

  public event PropertyChangedEventHandler? PropertyChanged;

  public GameDataConfig()
  {
    Enabled = true;
  }

  protected virtual void OnPropertyChanged([CallerMemberName] string? propertyName = null) =>
    PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(propertyName));
}
