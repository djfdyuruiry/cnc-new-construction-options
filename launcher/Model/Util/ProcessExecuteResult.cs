using System;
using System.Diagnostics;
using System.Linq;

namespace CNC.NCO.Launcher.Model.Util;

public class ProcessExecuteResult(Process? process)
{
  public ProcessExecuteResult() : this(null) {}

  public int ExitCode { get; } = process?.ExitCode ?? -1;
  // Streams are only readable when redirection was enabled (not for UseShellExecute launches).
  public string? StdOut { get; } = process is not null && process.StartInfo.RedirectStandardOutput
    ? process.StandardOutput.ReadToEnd()
    : null;
  public string? StdErr { get; } = process is not null && process.StartInfo.RedirectStandardError
    ? process.StandardError.ReadToEnd()
    : null;
  public bool CreateProcessFailed { get; } = process is null;

  public void AssertExitCode(string message, params int[] expectedExitCodes)
  {
    if (expectedExitCodes.Length == 0)
    {
      expectedExitCodes = [0];
    }

    if (!expectedExitCodes.Contains(ExitCode))
    {
      throw new Exception($"{message}\n{ToString()}");
    }
  }

  public override string ToString()
  {
    return string.Join(
      "\n",
      GetType().GetProperties().Select(p => $"{p.Name}: {p.GetValue(this)}")
    );
  }
}
