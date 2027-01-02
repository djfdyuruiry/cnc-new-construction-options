using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Threading;

using YamlDotNet.Serialization;

using CNC.NCO.Launcher.Model;

namespace CNC.NCO.Launcher.Config;

public class LauncherConfigService
{
  private static readonly Mutex SetConfigMutex = new();

  private readonly PathsConfig _paths;
  private LauncherConfig? _config;

  /// <summary>
  /// <para>
  /// - The shipped config (beside the exe) with user settings
  ///   merged in. Lazy loaded thread-safe shared instance intended
  ///   to be used throughout the lifetime of a service instance
  /// </para>
  /// - Ensures any issues with YAML deserialization only bubble up
  ///   when properties in LauncherConfig are required
  /// <para>
  /// - Do not access this directly in a constructor, reference in methods
  ///   or callbacks instead
  /// </para>
  /// </summary>
  public LauncherConfig Config
  {
    get
    {
      if (_config is not null)
      {
        return _config;
      }

      try
      {
        SetConfigMutex.WaitOne();

        return _config ??= LoadMergedConfig();
      }
      finally
      {
        SetConfigMutex.ReleaseMutex();
      }
    }
  }

  public LauncherConfigService(PathsConfig paths)
  {
    _paths = paths;
  }

  private T LoadFromFile<T>(string filePath, bool ignoreUnmatchedProperties = false)
  {
    try
    {
      var yaml = File.ReadAllText(filePath);

      var builder = new DeserializerBuilder();
      if (ignoreUnmatchedProperties)
      {
        builder.IgnoreUnmatchedProperties();
      }

      return builder
        .Build()
        .Deserialize<T>(yaml);
    }
    catch (Exception ex)
    {
      throw new Exception(
        $"Failed to load configuration from file: {filePath}",
        ex
      );
    }
  }

  private LauncherConfig LoadMergedConfig()
  {
    var shipped = LoadFromFile<LauncherConfig>(_paths.ConfigYamlPath);
    var user = LoadUserConfig(shipped);
    ApplyUserConfig(shipped, user);
    return shipped;
  }

  private UserConfig LoadUserConfig(LauncherConfig shipped)
  {
    if (File.Exists(_paths.UserConfigYamlPath))
    {
      try
      {
        return LoadFromFile<UserConfig>(_paths.UserConfigYamlPath);
      }
      catch (Exception ex)
      {
        Console.Error.WriteLine(
          $"WARN: failed to load user config '{_paths.UserConfigYamlPath}' ({ex.Message}); using defaults"
        );
        return new UserConfig();
      }
    }

    // One-time import from the pre-refactor location, where a full
    // copy of the shipped config used to be saved. Only the
    // user-toggleable values are carried over, read through a
    // lenient model so old field formats cannot break the import.
    if (File.Exists(_paths.LegacyUserConfigYamlPath))
    {
      try
      {
        var imported = ProjectLegacyUserConfig(
          LoadFromFile<LegacyLauncherConfig>(_paths.LegacyUserConfigYamlPath, ignoreUnmatchedProperties: true),
          shipped
        );
        SaveUserConfigToDisk(imported);
        Console.WriteLine($"Imported user settings from legacy config '{_paths.LegacyUserConfigYamlPath}'");
        return imported;
      }
      catch (Exception ex)
      {
        Console.Error.WriteLine(
          $"WARN: failed to import legacy user config '{_paths.LegacyUserConfigYamlPath}' ({ex}); using defaults"
        );
      }
    }

    return new UserConfig();
  }

  private static UserConfig ProjectLegacyUserConfig(LegacyLauncherConfig legacy, LauncherConfig shipped)
  {
    var user = new UserConfig
    {
      InstallPath = string.IsNullOrWhiteSpace(legacy.Nco.InstallPath) ? null : legacy.Nco.InstallPath,
      Installed = legacy.Nco.Installed
    };

    ProjectLegacyGameSettings(user, legacy.TiberianDawn, shipped.TiberianDawn);
    ProjectLegacyGameSettings(user, legacy.RedAlert, shipped.RedAlert);

    return user;
  }

  private static void ProjectLegacyGameSettings(UserConfig user, LegacyGame legacyGame, GameDataConfig shippedGame)
  {
    user.Games[shippedGame.Name] = new GameUserSettings
    {
      Enabled = legacyGame.Enabled,
      DiscImages = legacyGame.DiscImages?.ToDictionary(d => d.Name, d => d.Enabled) ?? new Dictionary<string, bool>(),
      ZipUrls = legacyGame.ZipUrls?.ToDictionary(z => z.Name, z => z.Enabled) ?? new Dictionary<string, bool>(),
      InnoSetupArchives = legacyGame.InnoSetupArchives?.ToDictionary(a => a.Name, a => a.Enabled) ?? new Dictionary<string, bool>()
    };
  }

  // Minimal shape of a pre-refactor user config, ignoring the
  // catalog fields whose formats have since changed.
  private sealed class LegacyLauncherConfig
  {
    [YamlMember(Alias = "NCO")]
    public LegacyNco Nco { get; set; } = new();
    public LegacyGame TiberianDawn { get; set; } = new();
    public LegacyGame RedAlert { get; set; } = new();
  }

  private sealed class LegacyNco
  {
    public string? InstallPath { get; set; }
    public bool Installed { get; set; }
  }

  private sealed class LegacyGame
  {
    public bool Enabled { get; set; } = true;
    public LegacyNamedEnabled[]? DiscImages { get; set; }
    public LegacyNamedEnabled[]? ZipUrls { get; set; }
    public LegacyNamedEnabled[]? InnoSetupArchives { get; set; }
  }

  private sealed class LegacyNamedEnabled
  {
    public string Name { get; set; } = string.Empty;
    public bool Enabled { get; set; } = true;
  }

  // User settings only drive toggles: anything missing defaults
  // to enabled, so the user file's structure never determines
  // which items are available.
  private static void ApplyUserConfig(LauncherConfig shipped, UserConfig user)
  {
    shipped.Nco.Installed = user.Installed;
    if (!string.IsNullOrWhiteSpace(user.InstallPath))
    {
      shipped.Nco.InstallPath = user.InstallPath;
    }

    foreach (var game in shipped.Games)
    {
      if (!TryGetUserSettings(user, game.Name, out var settings))
      {
        continue;
      }

      game.Enabled = settings.Enabled;

      foreach (var disc in game.DiscImages)
      {
        if (settings.DiscImages.TryGetValue(disc.Name, out var enabled))
        {
          disc.Enabled = enabled;
        }
      }

      foreach (var zip in game.ZipUrlSpecs)
      {
        if (settings.ZipUrls.TryGetValue(zip.Name, out var enabled))
        {
          zip.Enabled = enabled;
        }
      }

      foreach (var archive in game.InnoSetupArchiveSpecs)
      {
        if (settings.InnoSetupArchives.TryGetValue(archive.Name, out var enabled))
        {
          archive.Enabled = enabled;
        }
      }
    }
  }

  private static bool TryGetUserSettings(UserConfig user, string gameName, out GameUserSettings settings)
  {
    foreach (var (name, candidate) in user.Games)
    {
      if (string.Equals(name, gameName, StringComparison.OrdinalIgnoreCase))
      {
        settings = candidate;
        return true;
      }
    }

    settings = null!;
    return false;
  }

  private static UserConfig ProjectUserConfig(LauncherConfig config)
  {
    var user = new UserConfig
    {
      InstallPath = string.IsNullOrWhiteSpace(config.Nco.InstallPath) ? null : config.Nco.InstallPath,
      Installed = config.Nco.Installed
    };

    foreach (var game in config.Games)
    {
      user.Games[game.Name] = new GameUserSettings
      {
        Enabled = game.Enabled,
        DiscImages = game.DiscImages.ToDictionary(d => d.Name, d => d.Enabled),
        ZipUrls = game.ZipUrlSpecs.ToDictionary(z => z.Name, z => z.Enabled),
        InnoSetupArchives = game.InnoSetupArchiveSpecs.ToDictionary(a => a.Name, a => a.Enabled)
      };
    }

    return user;
  }

  public void SaveUserConfig()
  {
    if (_config is null)
    {
      throw new InvalidOperationException("Attempted to save user config, but it has not been loaded yet");
    }

    SaveUserConfigToDisk(ProjectUserConfig(_config));
  }

  private void SaveUserConfigToDisk(UserConfig user)
  {
    try
    {
      Directory.CreateDirectory(_paths.UserConfigDirectoryPath);

      var yaml = new SerializerBuilder()
        .Build()
        .Serialize(user);

      File.WriteAllText(_paths.UserConfigYamlPath, yaml);
    }
    catch (Exception ex)
    {
      throw new Exception(
        $"Failed to save configuration to file: {_paths.UserConfigYamlPath}",
        ex
      );
    }
  }
}
