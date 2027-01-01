namespace CNC.NCO.Launcher.Model.Events.Download;

public record StartInnoSetupArchiveDownloadEvent(InnoSetupArchiveSpec Archive) : IEvent<IDownloadEventVisitor>
{
  public void Accept(IDownloadEventVisitor visitor) => visitor.Visit(this);
}
