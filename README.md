# NFS GT GVR

Play the 2004 GlobalVR arcade game NFS GT on a normal Windows PC.

You get the real arcade menus, from the attract screen to the race and back. Xbox, PlayStation and Switch pads work, and so do most PC wheels. Your PC stays a normal PC: no shell replacement, no autostart, no reboot.

<p align="center">
  <img src="docs/images/race.jpg" alt="A race at 1920x1080 on a wide screen" width="56%">
  <img src="docs/images/menu.jpg" alt="The car colour menu" width="42%">
</p>

<p align="center">
  <a href="https://discord.gg/h7tBkSMbeB"><img src="https://img.shields.io/badge/Discord-join%20the%20community-5865F2?style=for-the-badge&logo=discord&logoColor=white" alt="Join the Discord community"></a>
</p>

## What you need

- Windows 10 or 11
- About 2 GB of free space
- Both NFS GT game discs, version 1.1.0 REV C: as discs, ISO files or copied folders. ISO files with 2448-byte sectors work too.

The two disc images are on the Internet Archive: [Game Install Disks, Need for Speed GT](https://archive.org/details/nfsgt-game-disks) (part number 050-0031-00 REV C).

Other disc versions are not supported. The installer checks the discs before it installs anything.

## Install

1. Download `NFSGT_GVR-<version>-Setup.exe` from [Releases](../../releases/latest).
2. Put the two ISO files next to the Setup file, or insert disc 1.
3. Double-click the Setup file. No administrator rights are needed.
4. If Windows says "Windows protected your PC", click **More info**, then **Run anyway**.
5. Choose a folder, for example `C:\Games`. The setup asks for a disc it cannot find.
6. Start the game from its desktop shortcut.

If your antivirus blocks Setup, download the `.zip` from the same release. Unzip it and double-click `Install.bat`.

## Update

Download the newest Setup and run it. It finds your install and offers to update it. No disc is needed, and your high scores and settings are kept.

## Remove

Open Windows Settings > Apps, choose **NFS GT (GlobalVR arcade)**, then **Uninstall**. Your scores and settings are copied to Documents first.

## Controls

| | Keyboard | Pad (PlayStation / Xbox) |
|---|---|---|
| Steer | Left / Right arrow | left stick |
| Gas / brake | Up / Down arrow | R2 / L2 (RT / LT) |
| Menus: choose | Left / Right arrow | D-pad or left stick |
| Menus: select | Enter or Space | Cross / A |
| Pause menu | Esc | Options / Start |
| Quit the game | Alt+F4, or hold Q | hold Share + Options (Back + Start) |

Every control, the wheel buttons and the button settings: [docs/CONTROLS.md](docs/CONTROLS.md).

## Settings

All settings are in `nfsgt_settings.ini` in the install folder. Each one has a short comment there.

| Section | What you can change |
|---|---|
| `[Display]` | borderless, window or fullscreen, the screen, resolution, widescreen |
| `[Graphics]` | smooth edges and sharp textures |
| `[Sound]` | sound when another window is in front |
| `[Controller]`, `[Frontend]`, `[Wheel]` | buttons, pedals, shifter, force feedback |
| `[Multiplayer]` | linked races on your network or online |

What is different from the arcade machine: [docs/CHANGES.md](docs/CHANGES.md).

## Multiplayer

Race other players on your network or over the internet. The arcade menus find the other players, as on linked cabinets. Set `Mode = lan` or `Mode = online` under `[Multiplayer]`. Details: [docs/MULTIPLAYER.md](docs/MULTIPLAYER.md).

## Problems

Set `Log = true` under `[Debug]` and start the game once. The `LOG` folder in the install folder then holds the logs. Attach them to an issue.

## Building from source

`src\build.cmd` builds the launcher and the input layer with Microsoft Visual C++ (x86). `Installer\Make-Release.ps1 -Version x.y.z` makes the release folder, zip and Setup file.
