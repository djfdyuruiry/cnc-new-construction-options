using System.Collections.Generic;

namespace CNC.NCO.Launcher.Model;

// User toggles for one game, keyed by the shipped catalog's Name
// values. Missing entries default to enabled: the structure of the
// user file never drives which items are available.
public class GameUserSettings
{
  public bool Enabled { get; set; } = true;
  public Dictionary<string, bool> DiscImages { get; set; } = new();
  public Dictionary<string, bool> ZipUrls { get; set; } = new();
  public Dictionary<string, bool> InnoSetupArchives { get; set; } = new();
}
