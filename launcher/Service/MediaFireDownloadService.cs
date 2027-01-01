using System;
using System.IO;
using System.Linq;
using System.Net.Http;
using System.Threading;
using System.Threading.Tasks;

namespace CNC.NCO.Launcher.Service;

public class MediaFireDownloadService
{
  public bool IsMediaFireUrl(string? url) => !string.IsNullOrWhiteSpace(url) && url.StartsWith("https://www.mediafire.com");

  public async Task WithFileStream(string url, Action<Stream> onDownloadStart)
  {
    Console.WriteLine($"Parsing MediaFire file URL from webpage: {url}");

    // generate valid download link by requesting webpage html
    using var client = new HttpClient();
    client.Timeout = Timeout.InfiniteTimeSpan;

    using var htmlResponse = await client.GetAsync(url);
    htmlResponse.EnsureSuccessStatusCode();

    var output = await htmlResponse.Content.ReadAsStringAsync();

    // The download link is the value of the href attribute whose URL starts
    // with https://download; other quoted attributes (e.g. class) precede it.
    const string hrefMarker = "href=\"https://download";
    int urlStart = output.IndexOf(hrefMarker, StringComparison.Ordinal);
    int urlEnd = urlStart >= 0 ? output.IndexOf('"', urlStart + hrefMarker.Length) : -1;
    if (urlStart < 0 || urlEnd <= urlStart)
    {
      throw new Exception("Unable to parse download URL from MediaFire response");
    }

    var resolvedDownloadUrl = output[(urlStart + "href=\"".Length)..urlEnd];

    Console.WriteLine($"Downloading MediaFire file URL: {resolvedDownloadUrl}");

    // download file using link
    using var response = await client.GetAsync(
      resolvedDownloadUrl,
      HttpCompletionOption.ResponseHeadersRead
    );

    response.EnsureSuccessStatusCode();
    await using var responseStream = await response.Content.ReadAsStreamAsync();

    onDownloadStart(responseStream);
  }
}
