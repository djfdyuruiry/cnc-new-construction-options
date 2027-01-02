using System.Collections.Generic;

namespace CNC.NCO.Launcher.Model;

// The user-owned config file (platform config path, nco/launcher).
// Only user-toggleable settings live here: install path, installed
// flag, and per-game/per-item enabled overrides. Everything else
// comes from the shipped config.yml beside the launcher exe.
public class UserConfig
{
  public string? InstallPath { get; set; }
  public bool Installed { get; set; }
  public Dictionary<string, GameUserSettings> Games { get; set; } = new();
}
