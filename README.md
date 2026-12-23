# Knockouts Don't Count

In GTA VI, knocking someone unconscious lowers Jason's or Lucia's Criminal Profile, even when the person wakes up again. This mod blocks that penalty, as long as the person you knocked out is still alive. Hitting someone without knocking them out, wounding, killing and car hits still count as normal.

A VISE plugin (`.asi`) for GTA VI build 1.0.2.1. Version 1.0.0, by 81hp_.

## Features

- Blocks the profile penalty for knocking someone unconscious: store clerks during a robbery and people in the street.
- Tested in game with weapon knockouts. Fist and stealth knockouts are not confirmed yet.
- Only when the target is still alive. If the person is dead or dying by the next game tick, or the plugin can't tell, the knockout goes to the game as normal.
- Hitting or assaulting someone without knocking them out, wounding, killing and car hits still count as normal (the game sends other events for those). The plugin never writes the Criminal Profile score itself; it only holds back the game's own knockout event.
- Jason and Lucia only.
- Switches itself off on any other game build: VISE checks the first 30 bytes of the hooked function and refuses the hook when they differ. Then nothing is changed.
- One game function hook only (`PLAYER::_ADD_STORY_CHARACTER_TEMPERAMENT_EVENT`). Other events pass straight through.
- Small log: start-up status, each blocked knockout, errors.

## Requirements

- Windows 10 or 11, 64-bit.
- GTA VI, game build **1.0.2.1**. On any other build the plugin stays off (see above).
- [VISE](https://github.com/letilav0/VISE) installed. Built against VISE 0.8.0 (plugin ABI 1.8). By VISE's ABI rules it loads on VISE 0.7.0 up to the current 0.9.x (ABI 1.10, append-only). In game it was only tested on VISE 0.8.0 (a build with two small local fixes; one of them retries a failed thread pause). VISE 0.9.5's own plugin loader (built from source, offline) accepts it; hooks were not tried on 0.9.x.

## Installation

1. Install VISE first.
2. Open the ZIP. It has the same layout as the game folder:
   ```
   bin\plugins\knockouts-dont-count.asi
   bin\plugins\knockouts-dont-count.ini
   ```
3. Copy the `bin` folder into the folder that holds your game's `bin` folder (the `bin` folder where VISE's `vise_core.dll` and `plugins` folder are). If your VISE install has its `plugins` folder right next to the game .exe instead, copy the two files from `bin\plugins` into that `plugins` folder.
4. Start the game. `vise.log` and `knockouts-dont-count.log` (next to the .asi) should say `ON: knockouts do not lower the Criminal Profile`.

## Updating or removing

- **Update:** replace `knockouts-dont-count.asi` with the new one. Keep your `knockouts-dont-count.ini` if you changed it.
- **Turn off:** set `enabled = false` in `knockouts-dont-count.ini` and restart the game.
- **Remove:** delete `knockouts-dont-count.asi`, `.ini` and `.log` from the plugins folder. The mod doesn't change your save or any game file. Points you didn't lose while it was on stay as they are.

## How to use / settings

Nothing to do in game. Knock people out as usual; your Criminal Profile only drops for the things that still count.

`knockouts-dont-count.ini` (next to the .asi, read when the game starts):

| Setting | Default | Meaning |
|---|---|---|
| `enabled` | `true` | `false` = the plugin does nothing (no hook, no log). A missing file or key means `true`. |

Each blocked knockout writes a line like `BLOCKED a knockout for Jason (target alive); Criminal Profile stays at 6.25` to `knockouts-dont-count.log` (next to the .asi) and to `vise.log`. The log starts over at 1 MB (the old one is kept as `.log.old`).

## Known limits

- Build 1.0.2.1 only.
- The decision is made on the next game tick after the knockout. If the target has died by then, the knockout counts as normal.
- If more than 32 knockouts happen in a single game tick, the extra ones count as normal.
- What was tested: the blocking was confirmed in game on build 1.0.2.1 with the development build of this mod (weapon knockouts of a store clerk and of a person in the street), on VISE 0.8.0 (a build with two small local fixes; one of them retries a failed thread pause). The plugin also retries a busy hook itself (for up to 3 minutes), but it was not run on a stock VISE build. This public build uses the same blocking code with the logging-only hooks removed, and was tested offline (a test host loads the real `.asi`; see `tests/`). Other VISE versions were not tested.
- The plugin contains one short byte pattern from the game's code (30 bytes) that VISE compares with the running game to recognise build 1.0.2.1. It contains no game files.

## Building from source

Needs Visual Studio 2022 or 2026 (C++ desktop workload), CMake 3.24+ and the VISE SDK headers.

```
git clone https://github.com/letilav0/VISE.git
git -C VISE checkout v0.8.0
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DVISE_SDK_INCLUDE_DIR=VISE/sdk/include
cmake --build build --config Release
build\Release\kdc_rules_tests.exe
build\Release\kdc_harness.exe build\Release\knockouts-dont-count.asi %TEMP%\kdc-test
python tools\package.py
```

Use `-G "Visual Studio 18 2026"` for VS 2026. Warnings are errors. The harness also takes a mode as a third argument: `off`, `busy`, `busyforever`, `refused`. Build against the 0.8.0 headers: a plugin built against newer headers needs a newer VISE.

## Source and license

Source: https://github.com/81hp/knockouts-dont-count

MIT license, see `LICENSE`. Built with the VISE SDK headers (MIT), see `THIRD-PARTY-NOTICES.txt`.

## Disclaimer

Not affiliated with or endorsed by Rockstar Games, Take-Two Interactive or VISE. For single player only. Use at your own risk and keep a backup of your saves.
