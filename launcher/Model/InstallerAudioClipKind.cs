namespace CNC.NCO.Launcher.Model;

// Roles for clips in the installer audio MIX (see
// InstallerAudioConfig.Clips). Each role maps to one MIX entry
// name in the YAML config.
public enum InstallerAudioClipKind
{
  Background,
  Intro,
  DirectoryPicker,
  DirectoryPickerChange,
  DirectoryExists,
  DirSelectNext,
  InstallStart,
  InstallCompleteSoundEffect,
  InstallComplete,
  InstallCompleteSecondary,
  JourneyExit,
  InstallError,
  ItemInstalled
}
