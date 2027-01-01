# NCO Launcher

Cross-platform UI for installing the New Construction Options game engine and required game data; also provides a game launcher.

This launcher provides an intuitive interface for installing and launching Command & Conquer games including Tiberian Dawn and Red Alert. It handles downloading game data, managing installation paths, and launching the games with appropriate configurations.

## Features

- Cross-platform support (Windows, macOS, Linux)
- Installation of Command & Conquer: Tiberian Dawn
- Installation of Command & Conquer: Red Alert
- Game launcher functionality
- Automatic download of required game assets
- Support for game expansions and patches
- Light/Dark UI mode (based on your OS setting)

## Download

This project bundles all required dependencies into one standalone app, so no additional programs are required.

You can download the launcher for your OS of choice from the release page here: https://github.com/djfdyuruiry/cnc-new-construction-options/releases/tag/latest

## Configuration

The launcher uses `config.yml` to configure game installations:

- Game data sources
- Disc image specifications
- Installation paths
- Binary configurations

A copy is saved to the user app data directory to preserve their settings.

> This file can be used to add new disc images and addons for Tiberian Dawn/Red Alert without editing the launcher source code

## Building

You will need the .NET 11.0 SDK, download it for your OS from here: https://dotnet.microsoft.com/en-us/download/dotnet/11.0
Alternatively, install it with [dotnetup](https://learn.microsoft.com/en-us/dotnet/core/tools/dotnetup/) (`dotnetup install 11`), which also honours this directory's `global.json` pin. Build from this directory so `global.json` is picked up.

1. Build and run the launcher:
   ```bash
   dotnet build
   dotnet run
   ```
1. The launcher will automatically load configuration from `config.yml`

## Supported Platforms

This project uses the self contained .NET deployment model, which bundles all system dependencies, .NET and the launcher app into a single binary.

- Windows (x64)
- macOS (x64, arm64)
- Linux (x64)

## .NET Dependencies

- Avalonia UI Framework
  - ReactiveUI
  - AnimatedImage.Avalonia
- Autofac
- YamlDotNet
- SharpCompress
- DiscUtils
- GitHub Octokit SDK

## Project Structure

The app uses the MVVM pattern using Avalonia + ReactiveUI, with Autofac for IOC and YamlDotNet for config loading.

### UI Flow

```mermaid
graph TD
    MainWindow--> AppFlow

    subgraph AppFlow
        Install --> InstallFlow
        Play --> PlayFlow
        OnException --> ErrorFlow
    end

    subgraph InstallFlow
        StartView --> SelectInstallPathView
        SelectInstallPathView --> SelectGameDataView
        SelectGameDataView --> InstallGameView
        InstallGameView --> PlayFlow
    end

    subgraph PlayFlow
        LaunchGameView
    end

    subgraph ErrorFlow
        LauncherErrorView
    end

```
### File Structure

- `MainWindow.axaml` - Main application window
- `App.axaml` - Avalonia App
- `Model/` - Config and UI data
- `ViewModel/` - View models for UI binding
- `View/` - UI components
- `Service/` - Services for downloading and processing game data
- `tools` - Binaries, scripts and templates specific to each supported OS

## Tools

- [`bin2iso`](https://gitlab.com/bunnylin/bin2iso) is used to convert any `.bin` disc images into `iso` format
  - Required due to the `DiscUtils` library only supporting ISO format
  - Binaries for all supported OSs are distributed with the launcher
- [`tools/runtimes/win-x64/native/create-or-update-shortcut.ps1`](`tools/runtimes/win-x64/native/create-or-update-shortcut.ps1`) is a powershell script to create Windows shortcuts
- [`tools/runtimes/linux-x64/native/nco.desktop`](tools/runtimes/linux-x64/native/nco.desktop) template for game shortcuts under Linux (GNOME/KDE etc.) - [freedesktop spec](https://specifications.freedesktop.org/desktop-entry-spec/latest/index.html#introduction) compliant

## InstallShield Archives

C&C Gold ships some mix files inside an archive file, created for the InstallShield installer the CD-ROM uses to install the game. There is a `InstallShieldExtractor` class that streams entries from the ISO disc image. It is a heavily modified version of the OpenRA source file (InstallShieldPackage)[https://github.com/OpenRA/OpenRA/blob/bleed/OpenRA.Mods.Common/FileSystem/InstallShieldPackage.cs]

## RTP Patch Files

Red Alert: Counterstrike & Red Alert: Aftermath CD-ROMs shipped game data only inside a Pocket Soft RTPatch Professional 3.00 `.rtp` patch file.

The launcher streams the raw (ADD) entries out of the `.rtp` file opened directly from the ISO disc image (no intermediate file), via `RtpPatchFileExtractor`. A disc image opts in with `RtpPatchFile` (the path of the `.rtp` inside the image), and `Provides` entries that are not files on the disc itself are looked up inside the patch.

The `.rtp` format was reverse-engineered from the patcher binary shipped on the expansion pack CD-ROMs; the format is documented in [`docs/rtp/README.md`](../docs/rtp/README.md) (undiscovered parts, such as the `MODIFY` delta encoding, are marked unknown). Extracted files were verified against the Red Alert 3.03 patch data: the mixes extracted from the `.rtp` files are byte-identical to the ones shipped in that release.

## InnoSetup Extractor

The Launcher supports installing elements of the Command & Conquer Unofficial Patch 1.06 by Nyerguds, which is packaged as a windows installer using InnoSetup. An extractor class based on existing open source projects can be found in `InnoSetupExtractor`. This can find files by name inside the archive and write them to disk.

`innoextract` source: https://github.com/dscharrer/innoextract

