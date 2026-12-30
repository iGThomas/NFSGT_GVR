# NFS GT controls

Everything works without setup: plug in a pad or a wheel before starting the game.
The keyboard always works alongside.

## Menus

The screens say "Turn wheel to choose" and "Press gas to select".

| On screen | Pad (PlayStation / Xbox) | Wheel | Keyboard |
|---|---|---|---|
| Turn wheel to choose | D-pad left / right (or the left stick) | Turn the wheel | Left / Right arrow |
| Press gas to select | Cross / A, Options / Start, or R2 / RT | Gas pedal, or the wheel's Cross / Start button | Enter or Space |
| Handling (VIEW icon) | R1 / RB | the wheel's R1 button | V |
| AI (horn icon) | Circle / B | the wheel's Circle button | H |
| Handicap (LOOK BACK icon) | L1 / LB | the wheel's L1 button | B |
| Feedback (music icon) | Triangle / Y | the wheel's Triangle button | M |

With the D-pad or the arrows, each press moves one item and the choice stays where it is. Hold to
scroll further (the car ring keeps turning while held).

With a wheel, the first start shows the arcade's calibration screen: turn the wheel fully both ways
and press both pedals fully once. It does not come back. A pad or the keyboard skips this screen.

## Operator menu

The arcade's settings menu, with free play and prices among others. Press O on the
keyboard in the menus. The screen shows which button does what. The horn, music, view and look
back buttons work there, on the pad too.

## Race

| Action | Pad | Wheel | Keyboard |
|---|---|---|---|
| Steer | Left stick | Wheel | Left / Right arrow (or numpad 4 / 6) |
| Gas / brake | R2 / L2 (RT / LT) | Pedals | Up / Down arrow (or numpad 8 / 2) |
| Shift up / down (manual) | Square / Triangle | Paddles, sequential shifter, or H-shifter | A / Z |
| Change view | R1 / RB | R1 button | C |
| Look back | L1 / LB | L1 button | B |
| Horn | Circle / B | Circle button | H |
| E-brake | Cross / A | Cross button | Space |
| Music | D-pad right | D-pad right | M |
| Car reset (back on the road after a crash) | Share / Back | a button set with `[Wheel] ButtonN = share` | R |
| Pause menu | Options / Start | Start button | Esc |

The keyboard works next to a pad or wheel.

Xbox and PS4 pads can vibrate in the race, on crashes and on rough ground. It is off by default. In `nfsgt_settings.ini`, section `[Controller]`, `Rumble = 100` turns it on (in percent, 200 = double). `RumbleCrash` and `RumbleRoad` set each kind in percent, and `RumbleFade` sets how long a crash shake lasts in milliseconds.

An H-shifter gives the gear held: moving from 2nd to 4th shifts up twice. Gears 5 and 6 count as 4th.

## Quitting the game

The arcade has no exit, so these end the whole game (race and menus) and return to Windows:

| Pad | Keyboard |
|---|---|
| Hold Share + Options (Xbox: Back + Start) for 2 seconds | Alt+F4, or hold Q for 1 second |

In the race, Esc (pad: Options / Start) opens the pause menu. D-pad up / down moves, Cross / A picks. "Back to Menu" ends the race and returns to the
menus. "Try Again" starts the same race again.

## Settings (nfsgt_settings.ini)

Only needed when a guess is wrong. Button names: `cross circle square triangle l1 r1 l2 r2
options share l3 r3 dup ddown dleft dright` (Xbox: `a b x y lb rb lt rt start back`).

| Section | Key | What |
|---|---|---|
| `[Frontend]` | `start music lookback horn view` | menu buttons, e.g. `start = options cross` |
| `[Controller]` | `start music lookback horn view ebrake shiftup shiftdown` | race buttons |
| `[Controller]` | `Pad = false` | no pad and no wheel |
| `[Wheel]` | `SwapPedals = true` | gas and brake swapped |
| `[Wheel]` | `Gas`, `Brake`, `Pedals` | pedal axes (`x y z rx ry rz slider0 slider1`), `combined` / `separate` |
| `[Wheel]` | `Device`, `PedalDevice`, `ShifterDevice` | part of the device name, when the wrong device is picked |
| `[Wheel]` | `ShifterMode` | `h` or `sequential` |
| `[Wheel]` | `ButtonN` | what wheel button N does, e.g. `Button4 = square` |
| `[Wheel]` | `ForceFeedback` | `arcade` (default: centring spring + damping) or `off` |
| `[Wheel]` | `ForceSpring`, `ForceDamper`, `ForceGain` | strength in % (40 / 40 / 100) |

The log (`[Debug] Log = true`) names every controller and what it became (`controls:` line).
