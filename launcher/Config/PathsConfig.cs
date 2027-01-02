using System;
using System.IO;

namespace CNC.NCO.Launcher.Config;

public class PathsConfig(
  string launcherDirectoryPath,
  string localApplicationDataPath,
  string applicationDataPath,
  string userHomePath,
  string userDesktopPath
)
{
  // launcher app paths
  public string LauncherDirectoryPath => launcherDirectoryPath;
  public string ConfigYamlPath { get; } = Path.Join(launcherDirectoryPath, "config.yml");

#if DEBUG
  // ensure native tools can be resolved in a debug build (no runtime identifier present)
  public string ToolsPath { get; } = Path.Join(
    launcherDirectoryPath,
    "tools",
    "runtimes",
    OperatingSystem.IsWindows()
      ? "win-x64"
      : OperatingSystem.IsMacOS() ? "osx" : "linux-x64",
    "native"
  );
#else
  public string ToolsPath { get; } = Path.Join(launcherDirectoryPath, "tools");
#endif

  // user paths: data (cache, logs) vs config (user settings), as
  // td/ra split them - XDG data vs XDG config on Linux.
  public string UserHomePath => userHomePath;
  public string UserDesktopPath => userDesktopPath;
  public string LocalApplicationDataPath => localApplicationDataPath;
  public string ApplicationDataPath => applicationDataPath;

  public string NcoAppDataPath =>
    OperatingSystem.IsMacOS()
    ? Path.Join(UserHomePath, "Library", "Application Support", "nco")
    : Path.Join(localApplicationDataPath, "nco");

  public string NcoCachePath => Path.Join(NcoAppDataPath, ".cache");

  // User settings only, beside the games' own config files:
  // ~/.config/nco/launcher on Linux, ~/Library/Application
  // Support/nco/launcher on macOS, %APPDATA%\nco\launcher on Windows.
  public string UserConfigDirectoryPath => Path.Join(applicationDataPath, "nco", "launcher");
  public string UserConfigYamlPath => Path.Join(UserConfigDirectoryPath, "config.yml");

  // Pre-refactor location, read once to migrate settings.
  public string LegacyUserConfigYamlPath => Path.Join(NcoAppDataPath, "config.yml");
}
