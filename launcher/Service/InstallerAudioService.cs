using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;

using SoundFlow.Backends.MiniAudio;
using SoundFlow.Components;
using SoundFlow.Enums;
using SoundFlow.Providers;
using SoundFlow.Structs;

using CNC.NCO.Launcher.Config;
using CNC.NCO.Launcher.Model;

namespace CNC.NCO.Launcher.Service;

// EXPERIMENTAL: plays DOS installer clips (from the MIX in
// InstallerAudioConfig) at points in the install journey. One-shot
// clips run sequentially through a queue; the background clip loops
// on its own task underneath them. Every failure is logged and
// swallowed - audio must never break the install flow. If the
// InstallerAudio config block is missing, all playback is a no-op.
public class InstallerAudioService(GameDataService gameDataService, LauncherConfigService configService)
{
  private readonly SemaphoreSlim _grabLock = new(1, 1);
  private readonly object _queueLock = new();
  private readonly Queue<(InstallerAudioClipKind Clip, TaskCompletionSource Completion)> _pending = new();
  private Task? _queueWorker;
  private CancellationTokenSource? _queueCts;
  private CancellationTokenSource? _loopCts;
  private bool _loopActive;

  // True from entering the install journey until it completes or
  // errors. The exit clip ("installation aborted") only plays while
  // a journey is in progress - not on a plain exit from the play
  // screen after a successful install.
  private bool _installJourneyActive;

  private readonly object _prewarmLock = new();
  private Task? _introPrewarmTask;
  private Task? _remainingPrewarmTask;

  private InstallerAudioConfig? _audioConfig;
  private bool _configLoaded;

  // Lazy: LauncherConfigService.Config must not be read in a
  // constructor. A missing block disables audio instead of crashing.
  private InstallerAudioConfig? AudioConfig
  {
    get
    {
      if (!_configLoaded)
      {
        _configLoaded = true;
        try
        {
          _audioConfig = configService.Config.InstallerAudio;

          // User configs saved before this block existed have it
          // as null; backfill from the shipped config instead of
          // disabling audio.
          if (_audioConfig is null)
          {
            _audioConfig = configService.LoadShippedConfig().InstallerAudio;
            Console.WriteLine("[experimental] InstallerAudio missing from user config, using shipped config");
          }
        }
        catch (Exception ex)
        {
          Console.Error.WriteLine($"[experimental] installer audio config unavailable: {ex.GetType().Name}: {ex.Message}");
        }
      }

      return _audioConfig;
    }
  }

  private string? ClipName(InstallerAudioClipKind kind) =>
    AudioConfig is not null && AudioConfig.Clips.TryGetValue(kind, out var name) ? name : null;

  // Every clip the journey can play; pre-warmed into the cache
  // before the first install-flow screen so playback only ever
  // reads local files.
  private string[] RequiredClips =>
    AudioConfig is null ? [] : AudioConfig.Clips.Keys.Select(k => ClipName(k)!).ToArray();

  private string[] IntroClips => new string?[] { ClipName(InstallerAudioClipKind.Intro), ClipName(InstallerAudioClipKind.Background) }.OfType<string>().ToArray();

  private string[] RemainingClips => RequiredClips.Except(IntroClips).ToArray();

  public Task PrewarmIntroCacheAsync()
  {
    lock (_prewarmLock)
    {
      if (_introPrewarmTask is { IsCompleted: false } || _introPrewarmTask is { IsCompletedSuccessfully: true })
      {
        return _introPrewarmTask;
      }

      _introPrewarmTask = RunPrewarmAsync(IntroClips);
      return _introPrewarmTask;
    }
  }

  // Caches the rest in the background; playback falls back to
  // on-demand grabs if it is ever needed before this finishes.
  public void StartRemainingPrewarm()
  {
    lock (_prewarmLock)
    {
      _remainingPrewarmTask ??= RunPrewarmAsync(RemainingClips);
    }
  }

  private Task RunPrewarmAsync(string[] clips)
  {
    Console.WriteLine($"[{DateTimeOffset.Now:HH:mm:ss.fff}] prewarm task queued: {string.Join(",", clips)}");
    return Task.Run(async () =>
    {
      if (AudioConfig is null || clips.Length == 0)
      {
        return;
      }

      await _grabLock.WaitAsync();
      Console.WriteLine($"[{DateTimeOffset.Now:HH:mm:ss.fff}] prewarm lock acquired: {clips[0]}...");
      try
      {
        await gameDataService.PrewarmDosInstallerWavCacheAsync(AudioConfig, clips);
      }
      catch (Exception ex)
      {
        // on-demand grabs will retry; audio must not break the flow
        Console.Error.WriteLine($"[experimental] installer WAV pre-warm failed: {ex.GetType().Name}: {ex.Message}");
      }
      finally
      {
        _grabLock.Release();
      }
    });
  }

  public void Play(InstallerAudioClipKind clip) => PlaySequence(clip);

  public void PlaySequence(params InstallerAudioClipKind[] clips) => _ = PlaySequenceAsync(clips);

  // Enqueues clips and returns a task that completes once every one
  // of them has finished playing (or failed / was stopped).
  public async Task PlaySequenceAsync(params InstallerAudioClipKind[] clips)
  {
    var completions = new List<TaskCompletionSource>();
    lock (_queueLock)
    {
      foreach (var clip in clips)
      {
        var completion = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        _pending.Enqueue((clip, completion));
        completions.Add(completion);
      }

      StartQueueWorkerLocked();
    }

    await Task.WhenAll(completions.Select(c => c.Task));
  }

  // Drops queued one-shot clips and stops the one currently playing.
  // The background loop is not affected.
  public void StopOneShotClips()
  {
    lock (_queueLock)
    {
      while (_pending.Count > 0)
      {
        _pending.Dequeue().Completion.TrySetResult();
      }
    }

    try
    {
      _queueCts?.Cancel();
    }
    catch (ObjectDisposedException)
    {
      // already stopped
    }
  }

  // Grabs and plays a clip to completion, returning when done (or on
  // failure). For the Exit button, which must wait before shutdown.
  public async Task PlayAndWaitAsync(InstallerAudioClipKind clip)
  {
    try
    {
      var wavPath = await GrabCachedAsync(clip);
      if (wavPath is null)
      {
        return;
      }

      await PlayWavFileAsync(wavPath, CancellationToken.None);
    }
    catch (Exception ex)
    {
      Console.Error.WriteLine($"[experimental] installer audio '{clip}' failed: {ex.GetType().Name}: {ex.Message}");
    }
  }

  // Intro clip first, then the looping track. Callers should
  // BeginInstallJourney() synchronously first.
  public async Task PlayIntroThenStartLoopAsync()
  {
    try
    {
      await PlaySequenceAsync(InstallerAudioClipKind.Intro);
    }
    finally
    {
      // only start the loop if the user is still in the journey
      if (_installJourneyActive)
      {
        StartBackgroundLoop();
      }
    }
  }

  public void StartBackgroundLoop(InstallerAudioClipKind clip = InstallerAudioClipKind.Background)
  {
    if (_loopActive)
    {
      return;
    }

    _loopActive = true;
    _loopCts = new CancellationTokenSource();
    var token = _loopCts.Token;
    _ = Task.Run(async () =>
    {
      try
      {
        while (!token.IsCancellationRequested)
        {
          var wavPath = await GrabCachedAsync(clip);
          if (wavPath is null)
          {
            return;
          }

          await PlayWavFileAsync(wavPath, token);
        }
      }
      catch (OperationCanceledException)
      {
        // loop stopped as requested
      }
      catch (Exception ex)
      {
        Console.Error.WriteLine($"[experimental] background installer audio '{clip}' failed: {ex.GetType().Name}: {ex.Message}");
      }
      finally
      {
        _loopActive = false;
      }
    });
  }

  public void StopBackgroundLoop()
  {
    try
    {
      _loopCts?.Cancel();
    }
    catch (ObjectDisposedException)
    {
      // already stopped
    }
  }

  public void BeginInstallJourney() => _installJourneyActive = true;

  public void EndInstallJourney() => _installJourneyActive = false;

  // Stops loop and one-shots, then plays the exit clip only if an
  // install journey is in progress. Returns when the clip has
  // finished, so callers can shut down / navigate afterwards.
  public async Task PlayJourneyExitClipIfActiveAsync()
  {
    StopOneShotClips();
    StopBackgroundLoop();

    if (!_installJourneyActive)
    {
      return;
    }

    _installJourneyActive = false;
    await PlayAndWaitAsync(InstallerAudioClipKind.JourneyExit);
  }

  private void StartQueueWorkerLocked(bool forceNew = false)
  {
    if (!forceNew && _queueWorker is not null && !_queueWorker.IsCompleted)
    {
      return;
    }

    var cts = new CancellationTokenSource();
    _queueCts = cts;
    _queueWorker = Task.Run(() => ProcessQueueAsync(cts.Token));
  }

  private async Task ProcessQueueAsync(CancellationToken cancellationToken)
  {
    try
    {
      while (true)
      {
        (InstallerAudioClipKind Clip, TaskCompletionSource Completion) item;
        lock (_queueLock)
        {
          if (_pending.Count == 0)
          {
            return;
          }

          item = _pending.Dequeue();
          Console.WriteLine($"[{DateTimeOffset.Now:HH:mm:ss.fff}] queue worker dequeued: {item.Clip}");
        }

        if (cancellationToken.IsCancellationRequested)
        {
          item.Completion.TrySetResult();
          return;
        }

        try
        {
          var wavPath = await GrabCachedAsync(item.Clip);
          if (wavPath is not null)
          {
            await PlayWavFileAsync(wavPath, cancellationToken);
          }
        }
        catch (OperationCanceledException)
        {
          item.Completion.TrySetResult();
          return;
        }
        catch (Exception ex)
        {
          Console.Error.WriteLine($"[experimental] installer audio '{item.Clip}' failed: {ex.GetType().Name}: {ex.Message}");
        }
        finally
        {
          item.Completion.TrySetResult();
        }
      }
    }
    finally
    {
      // Clips enqueued while this worker was shutting down (e.g.
      // immediately after a stop) need a fresh worker.
      lock (_queueLock)
      {
        if (_pending.Count > 0)
        {
          // this worker is about to complete, so force a replacement
          StartQueueWorkerLocked(forceNew: true);
        }
      }
    }
  }

  // Serialise grabs: each one opens its own HTTP zip stream, and the
  // queue/loop may ask for clips at the same time. After a pre-warm
  // these are all cache hits. Returns null when the clip is not
  // configured (no audio config block, or role not in Clips).
  private async Task<string?> GrabCachedAsync(InstallerAudioClipKind clip)
  {
    var name = ClipName(clip);
    if (name is null || AudioConfig is null)
    {
      Console.Error.WriteLine($"[experimental] installer audio clip '{clip}' not configured, skipping");
      return null;
    }

    Console.WriteLine($"[{DateTimeOffset.Now:HH:mm:ss.fff}] grab requested: {name}");
    await _grabLock.WaitAsync();
    Console.WriteLine($"[{DateTimeOffset.Now:HH:mm:ss.fff}] grab lock acquired: {name}");
    try
    {
      return await gameDataService.GrabDosInstallerWavAsync(AudioConfig, name);
    }
    finally
    {
      _grabLock.Release();
    }
  }

  private static async Task PlayWavFileAsync(string wavPath, CancellationToken cancellationToken)
  {
    Console.WriteLine($"[{DateTimeOffset.Now:HH:mm:ss.fff}] playing {wavPath} via SoundFlow");
    var format = new AudioFormat { Format = SampleFormat.S16, Channels = 1, SampleRate = 22050 };
    await using var fileStream = File.OpenRead(wavPath);
    using var engine = new MiniAudioEngine();
    using var device = engine.InitializePlaybackDevice(null, format);
    using var provider = new StreamDataProvider(engine, format, fileStream);
    using var player = new SoundPlayer(engine, format, provider);
    device.MasterMixer.AddComponent(player);
    device.Start();
    player.Play();

    double clipSeconds = Math.Max(0, fileStream.Length - 44) / (double)(22050 * 2);

    // Wait for the state to actually become Playing first: checking
    // only "is Playing" immediately after Play() exits at once for
    // short clips (AUDMIX-16 is 0.08 s) and device.Stop() cuts them
    // off before they sound.
    var startedBy = DateTimeOffset.UtcNow.AddSeconds(2);
    while (player.State != PlaybackState.Playing && !cancellationToken.IsCancellationRequested && DateTimeOffset.UtcNow < startedBy)
    {
      await Task.Delay(5, cancellationToken).ConfigureAwait(false);
    }

    var endedBy = DateTimeOffset.UtcNow.AddSeconds(clipSeconds + 2);
    while (player.State == PlaybackState.Playing && !cancellationToken.IsCancellationRequested && DateTimeOffset.UtcNow < endedBy)
    {
      await Task.Delay(5, cancellationToken).ConfigureAwait(false);
    }

    if (cancellationToken.IsCancellationRequested)
    {
      player.Stop();
    }

    device.Stop();
    Console.WriteLine($"[experimental] playback of {wavPath} ended (state={player.State})");
  }
}
