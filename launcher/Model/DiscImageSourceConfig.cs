using System;

using YamlDotNet.Serialization;

namespace CNC.NCO.Launcher.Model;

#pragma warning disable CS8618 // YAML deserialization populates these members
public class DiscImageSourceConfig
{
  public int SortOrder { get; set; }
  public string Name { get; set; }
  public string DisplayName { get; set; }
  public string Url { get; set; }
  public string File { get; set; }
  public string Checksum { get; set; }

  // virtual properties for processing and view models
  [YamlIgnore]
  public bool IsZipSource => Url.EndsWith(".zip");

  /// <summary>True for zip sources whose inner file is an .iso, which can be installed by streaming.</summary>
  [YamlIgnore]
  public bool IsZipIsoSource => IsZipSource && File.EndsWith(".iso", StringComparison.OrdinalIgnoreCase);

  /// <summary>True when the source file is a raw .bin dump, streamed through the MODE1/2352 bridge.</summary>
  [YamlIgnore]
  public bool IsBinSource => File.EndsWith(".bin", StringComparison.OrdinalIgnoreCase);
}
