using System.Collections.Generic;

namespace CNC.NCO.Launcher.Model;

// EXPERIMENTAL: source for the DOS installer audio clips played
// during the install journey. Url is a zip containing File (an
// ISO image); clips are MIX entries inside MixFile on that ISO,
// addressed by MIX entry name or, for unnamed entries, by index
// (AUDMIX-NN).
#pragma warning disable CS8618 // YAML deserialization populates these members
public class InstallerAudioConfig
{
  public string Url { get; set; }
  public string File { get; set; }
  public string MixFile { get; set; }
  public Dictionary<InstallerAudioClipKind, string> Clips { get; set; }
}
