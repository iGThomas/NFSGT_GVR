# Changes from the arcade machine

The game, its menus and its races are the original arcade code from your discs. These changes make it fit a normal PC. Each has a setting in `nfsgt_settings.ini`, so the arcade behaviour is one change away.

## Picture

| Change | Setting | Arcade value |
|---|---|---|
| Plays borderless, in a window or full screen, on the screen you choose | `[Display] Mode`, `Screen` | full screen |
| Any resolution, picked for your screen | `[Display] Resolution` | `800x600` |
| The race fills a wide screen: the speedometer keeps its shape, the results and the place sign stay centred. The menus stay 4:3. | `[Display] Widescreen` | `off` |
| Fog looks right on current graphics cards | `[Display] Fog` | `arcade` |
| The 3D cars in the menus no longer turn white | `[Display] MenuHighlights` | `arcade` |
| Smooth edges and a sharp road into the distance | `[Graphics] Antialias`, `TextureFilter` | `off`, `arcade` |
| A sharp picture with Windows display scaling above 100 % | `[Display] DpiAware` | |
| A clear rear-view mirror | `[Graphics] Mirror` | `arcade` |
| The mouse pointer hides over the game after 3 seconds without moving | `[Display] HidePointer` | |
| Borderless: the screen stays black while the race hands back to the menus | | |

## Sound

| Change | Setting | Arcade value |
|---|---|---|
| Sound keeps playing when another window is in front | `[Sound] Background` | `off` |

## Controls

| Change | Setting |
|---|---|
| Xbox, PlayStation and Switch pads, with progressive steering, gas and brake | `[Controller]`, `[Frontend]` |
| PC wheels, pedals, H and sequential shifters, with force feedback | `[Wheel]` |
| The keyboard works in the menus and the race | |
| A pad or the keyboard skips the wheel calibration screen | |
| Car reset from the pad (Share / Back) or the R key | `[Controller] start` |
| Xbox and PS4 pads can vibrate on crashes and rough ground (off by default) | `[Controller] Rumble`, `RumbleCrash`, `RumbleRoad`, `RumbleFade` |
| The line-up before a linked race shows each player's name | `[Multiplayer] LineupNames` |
| No black screen in front of a paused race after alt-tab | |
| Each D-pad or arrow press moves one car or colour, also past the edge of the ring | `[Frontend] MenuScroll` |
| The pause menu and quitting the game work from a pad | |

## Multiplayer

The arcade linked its cabinets over IPX, which current Windows no longer has. The menus now find other players on your network or over the internet. See [MULTIPLAYER.md](MULTIPLAYER.md).

## Your PC

- Nothing of the arcade cabinet setup runs: no shell replacement, no autostart, no forced display or network settings, no reboot.
- The game can live in any folder, and a moved or copied install keeps working.
- `[General] Mode = cabinet` keeps the cabinet's own behaviour for a real GlobalVR cabinet.
