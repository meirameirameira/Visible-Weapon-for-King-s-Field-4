# Visible Weapon for King's Field IV

A mod for [Holyland](https://github.com/verdite-project/holyland), the unofficial native PC port of *King's Field: The Ancient City* (*King's Field IV*).

In the original game, your weapon only appears while you attack. This mod keeps the equipped weapon in your hand at all times, using the game's own models.

![Exploring with the weapon in hand](docs/images/banner.png)

## Features

- **Always visible:** the equipped weapon stays in view while you explore, for every weapon in the game.
- **Hands that match the weapon:** one-handed weapons show one arm at rest; two-handed weapons, bows and crossbows keep both.
- **Walking sway:** off, light or strong.
- **Adjusting mode:** move, turn and pose each weapon without leaving the game.

## Screenshots

| Original game | With the mod |
| :---: | :---: |
| ![Original game, no weapon in view](docs/images/before.png) | ![The same place with the weapon in hand](docs/images/after.png) |

| One-handed | Two-handed | Bow |
| :---: | :---: | :---: |
| ![A one-handed weapon](docs/images/one-handed.png) | ![A two-handed weapon](docs/images/two-handed.png) | ![A bow](docs/images/bow.png) |

## Requirements

- [Holyland](https://github.com/verdite-project/holyland/releases/latest) 0.4.0 or newer. The mod was tested on 0.4.7.
- What Holyland itself needs: a Vulkan GPU and your own dump of the North American PlayStation 2 release (`SLUS-20318`), in `.iso` or `.chd` format.

This repository does not include the game or any of its files.

## Installation

1. Download `kf4-visible-weapon-<version>.zip` from the [releases](https://github.com/meirameirameira/Visible-Weapon-for-King-s-Field-4/releases).
2. In Holyland, press **F1**, go to **Mods** and choose **Open the Mods Folder**. It is usually `%APPDATA%\holyland\mods`.
3. Extract the zip there. You should end up with `mods\kf4-visible-weapon\mod.json`.
4. Restart Holyland.

To update, replace the `kf4-visible-weapon` folder with the new one. Your adjusted positions are stored elsewhere and are kept.

## Settings

Press **F1**, go to **Mods** and select **Visible Weapon**.

| Setting | Options | Default |
| --- | --- | --- |
| Show the Weapon | On, Off (the weapon shows only while attacking) | On |
| Walking Sway | Off, Light, Strong | Light |
| Adjusting Mode Key | F7, F6, F9, F10, Insert | F7 |

## Adjusting mode

Press **F7** during play to place the weapon the way you like. Changes are saved when you close the panel.

![The adjusting mode panel](docs/images/adjusting-mode.png)

| Key | Action |
| --- | --- |
| W A S D | Move on the screen |
| Q / E | Nearer / farther |
| Arrows | Turn |
| Z / X | Roll |
| 1 / 2 | Change the arm's pose |
| Shift / Ctrl | Fast / fine |
| Mouse | Left button moves, right button turns |
| Mouse wheel | Distance |
| N / B | Next / previous weapon |
| C / V | Copy / paste the position |
| Backspace | Back to the default |
| H | Hide or show the help |
| Esc | Save and close |

Weapons that share a model also share a position. For example, adjusting the Bow also changes the Long Bow.

Your positions are saved in `%APPDATA%\holyland\mod-data\kf4-visible-weapon\poses.txt`. Delete that file while the game is closed to return every weapon to its default.

## Building from source

The compiled plugin is already in `kf4-visible-weapon/bin`. To build it again, use Git Bash and the toolchain that comes with Holyland:

```sh
cd kf4-visible-weapon
./build.sh "<Holyland's folder>" "<the built kf4.exe>" "<a folder for temporary files>"
```

Holyland builds `kf4.exe` in `%LOCALAPPDATA%\holyland\builds`. Write the paths as `D:/...`, not `/d/...`.

## Credits

- [Holyland](https://github.com/verdite-project/holyland) and its contributors, for the PC port and its mod support.
- FromSoftware, for *King's Field: The Ancient City*.

This is an unofficial fan project. It is not affiliated with or endorsed by FromSoftware or the Holyland project.
