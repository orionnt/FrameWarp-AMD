# Frame Warp for AMD

Frame Warp makes looking around in Cyberpunk 2077 feel faster when you use frame generation on an AMD card.

Frame generation makes the game look smoother, but it also adds delay. The picture you see was drawn with an older mouse position. Frame Warp fixes that for the camera. Just before each picture is shown, it reads your mouse again and turns the picture to where you are looking now. It does this for the frames the game draws and for the frames that FSR generates.

This is an AMD version of [reflex2-framewarp-reshade](https://github.com/chasmlol/reflex2-framewarp-reshade) by chasmlol. The original uses NVIDIA's own Frame Warp file and needs a GeForce RTX card. This version does the warp with its own code, so it needs no NVIDIA file. If you have a GeForce RTX card, use the original.

> **Only use this in single player.** It hooks into the game while it runs. Never use it in an online game or in any game with anti-cheat. Use it at your own risk.

## What it does

- It turns every shown picture to your newest mouse position.
- It keeps the HUD still while the world turns.
- It keeps your weapon and your car in place while the world turns around them.
- It fills the edges of the screen with parts of earlier frames when you turn quickly.
- It works in first person, in third person and while driving.
- It also follows the right stick of a controller.

With frame generation turned off it leaves the game's picture alone.

It only makes looking around faster. Shooting, walking and steering still take as long as they did before.

## What you need

- Windows 11 and an AMD card that can run FSR 4 frame generation.
- Cyberpunk 2077 version 2.51.
- [ReShade](https://reshade.me) 6.8.0 with full add-on support.
- [OptiScaler](https://github.com/optiscaler/OptiScaler), which turns the game's DLSS Frame Generation into FSR Frame Generation.
- Two files from Microsoft's shader compiler, which help the add-on find the HUD.

It was made and tested on one PC with an RX 9070 XT and a Ryzen 7 7700 at 4K. That PC used OptiScaler 0.9.5 with fakenvapi 1.4.1 and FSR Frame Generation 4.0.2. Other cards and other versions may work but are untested.

## Install

You have to install OptiScaler yourself. It is a separate project with its own guide. The setup program does the rest.

1. Close the game and install [OptiScaler](https://github.com/optiscaler/OptiScaler) into the game's `bin\x64` folder by following its guide. On an AMD card this includes fakenvapi. That folder is the one that holds `Cyberpunk2077.exe`.
2. Download `FrameWarp-AMD-Setup.exe` from the [latest release](../../releases/latest) and run it.
3. Click Install.

It finds the game, downloads ReShade and Microsoft's shader compiler from their own pages, installs Frame Warp and sets the values it needs in `OptiScaler.ini`. It checks every download and does not replace files it does not know. Windows may warn you because the program is not signed. In that case click More info and then Run anyway.

Run it again to repair or uninstall. Uninstalling puts the values in `OptiScaler.ini` back. If OptiScaler was updated and Frame Warp stopped working, run it once more, because an update can reset those values.

### Install by hand

Every file below goes into the same `bin\x64` folder.

1. Install OptiScaler as `dxgi.dll` by following its own guide. On an AMD card this includes fakenvapi. Make sure DLSS and DLSS Frame Generation can be turned on in the game.
2. Put the ReShade file in the folder and name it `ReShade64.dll`. You need the version with full add-on support.
3. Open `OptiScaler.ini` and set the values shown below.
4. Download this project with the green Code button and unpack it. Run `scripts\get-shader-compiler.cmd`. Copy `dxcompiler.dll` and `dxil.dll` from the new `dxc` folder into the game folder.
5. Download `FrameWarp.addon64` from the [latest release](../../releases/latest) and copy it into the game folder. You can also [build it yourself](#build-it-yourself).

These are the values to set in `OptiScaler.ini`.

```ini
[Plugins]
LoadReshade=true

[FrameGen]
Enabled=true
FGInput=dlssg
FGOutput=fsrfg
DisableHudless=true
```

## Use it

Start the game and open the graphics settings. Turn on DLSS. Then turn on DLSS Frame Generation and set it to 2x. The names say DLSS, but OptiScaler runs FSR instead.

Load a save and look around. Frame Warp starts by itself after a few seconds.

| Key | What it does |
|---|---|
| F10 | Turns Frame Warp on or off. A high beep means on and a low beep means off. |
| Page Up | Raises Draw ahead by 0.10. |
| Page Down | Lowers Draw ahead by 0.10. |

You can find the same settings in ReShade. Press Home, open the Add-ons tab and look for Frame Warp.

**Draw ahead** lets the game draw a little ahead of your mouse. A higher value leaves less to fill in at the edges of the screen. A lower value overshoots less when you stop. The default is 1.10 and that is the value it was tuned with.

**Show the counter** shows the frame rate and the mouse delay in the corner of the screen. The delay is an estimate for the picture on the screen and it does not include your monitor.

## Known limits

- The edges of the screen can look smeared when you turn very fast. The game never drew that part, so the add-on has to fill it in.
- Driving with the camera outside the car is the weakest part. The picture around the car can break up during quick turns.
- Turning can look a little uneven at times, even when you turn at a steady speed.
- It costs frame rate, and how much depends on your settings. On the test PC the game's own benchmark went from 113 to 105.
- It uses about 1.4 GB of graphics memory at 4K.
- HDR has not been tested.
- Only 2x frame generation is supported.
- A game update can stop it from working until the add-on is updated too.

## If something is wrong

- **The counter says waiting.** Check that DLSS Frame Generation is turned on in the game.
- **The add-on is missing in ReShade.** Make sure you have the ReShade version with full add-on support and that `LoadReshade` is set to `true`.
- **The HUD looks bad while you turn.** Check that `dxcompiler.dll` and `dxil.dll` are in the game folder.
- **Anything else.** Look in `ReShade.log` in the game folder. Lines from this add-on start with Frame Warp. You can add `Log=1` under `[FrameWarp]` in `ReShade.ini` to get more detail.

If you used the setup program, run it again and click Uninstall. If you installed by hand, delete `FrameWarp.addon64` and `framewarp-ahead.txt` from the game folder.

## Build it yourself

You need Git and Visual Studio 2022 or newer with the C++ desktop tools. Then run this in the project folder.

```bat
.\build.bat
```

The first run downloads the headers it needs. The finished file is `build\FrameWarp.addon64`.

To build the setup program too, install the .NET 10 SDK and run `.\build-setup.bat` after that.

You can run the tests with `.\tests\run.bat`. They do not need the game.

## How it works

The add-on reads the camera, the depth and the motion of each frame as the game hands them to frame generation. It also reads the mouse at the same moment the game does. When a picture is ready to be shown, a compute shader moves every part of it to match the newest camera direction. The HUD is taken off before this step and put back after it.

The main parts are in `src`.

| File | What it holds |
|---|---|
| `framewarp.cpp` | The add-on itself, with the hooks, the mouse, the HUD and the menu. |
| `late_scene.h` | The warp for both the generated frames and the game's own frames. |
| `realwarp.cpp` | The part that finds your weapon and car and keeps earlier frames. |
| `openwarp.cpp` | The camera math that the other parts share, and an older warp that only the tests use. |

## Credits and license

The original project is by [chasmlol](https://github.com/chasmlol). The game hooks, the camera work and the mouse handling started there. This version split off before the original's spaced timing, base fps cap and HDR fixes, so it does not have them.


This project uses the [MIT license](LICENSE). The headers that the build downloads keep their own licenses.

This project is not affiliated with AMD, NVIDIA, CD PROJEKT RED, OptiScaler or ReShade.
