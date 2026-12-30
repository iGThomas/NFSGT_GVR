# Multiplayer

Race other players on the same network or over the internet. The game uses its own linked-cabinet code. The arcade menus notice the other players, and the last screen before the race shows everyone who joined.

## Set it up

The first start asks once whether to play online. Yes turns on `online`, No keeps it `off`. Change it any time in the settings below.

Every player sets these under `[Multiplayer]` in `nfsgt_settings.ini`:

| Setting | Default | What it does |
|---|---|---|
| `Mode` | `off` | `lan` races PCs on your network. `online` races players over the internet. `off` means single races only. |
| `Asked` | empty | The first-start question was answered. Empty it to be asked again. |
| `PlayerName` | empty | Your name in the race, up to 20 letters. Empty shows Player1, Player2 and so on. |
| `Room` | empty | Online only. Empty is the public lobby. A name such as `fridaynight` makes a private lobby: give your friends the same name. |
| `Relay` | `arcade.furioussteel.net:22600` | Online only. The server that connects the players. You can run your own and put its address here. |
| `LanPort` | `8513` | LAN only. The lobby's network port. Every PC uses the same one. |

## Play

1. Every player starts the game.
2. Go through the menus as usual: track, car, gearbox.
3. The last screen shows the players who joined. Press Start there.
4. The race starts for everyone together.

The player whose install has the lowest number runs the race for the others. Up to 8 players fit in the menus.

## Windows Firewall

The first linked race can show a Windows Firewall question for the game. Click **Allow**. Without it, the other PCs cannot reach your race.

## Good to know

- Start the game on every PC before choosing a track.
- Online play goes through the relay server, so every player needs an internet connection. Nothing has to be opened on your router.
