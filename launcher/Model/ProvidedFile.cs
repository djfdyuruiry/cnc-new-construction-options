namespace CNC.NCO.Launcher.Model;

/// <summary>
/// A file a disc image provides to the install. File is the path
/// within the disc image, or within a setup package / RTP patch
/// on that disc.
///
/// Checksum is the Blake3 hash of the extracted file, used to
/// validate fresh extractions and per-file cache entries.
/// </summary>
#pragma warning disable CS8618 // YAML deserialization populates these members
public class ProvidedFile
{
  public string File { get; set; }
  public string Checksum { get; set; }
}
#pragma warning restore CS8618
