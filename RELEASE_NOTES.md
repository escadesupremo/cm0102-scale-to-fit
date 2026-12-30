# CM 01/02 Scale To Fit 1.2.0

## New

- **The window scales on Screen Mode Windowed too.** Before, picking Windowed in Game Settings left the picture unscaled in the top-left corner of a desktop-sized window. Now the window scales the same on Full and Windowed, and switching between them in-game keeps it scaled (3.9.68; on other versions Windowed works as before). `windowed_as_full=false` in `ddraw.ini` turns this off.
- **The freeze fix also works on `cm0102.exe` 3.9.68 as released**, not only on exes patched with the CM0102 Patcher. The installer picks the right version of the fix for your exe.
- On the exe as released, the fix's code goes into free space at the end of the exe's code, in a gap none of the CM0102 Patcher's options use. Running the Patcher later doesn't overwrite it. Still, the safe order is to remove the fix, patch, then install the fix again.
- Removing the fix still puts `cm0102.exe` back byte for byte. One exception: if other code has been put into that free space since (for example by the Patcher), two section sizes in the exe's header stay enlarged, because that code needs them.
- Exes that already have the 1.1.0 fix are recognised as installed; nothing changes for them.

The sharp text is the same as in 1.0.1.

# CM 01/02 Scale To Fit 1.1.0

## New

- **The freeze fix is included.** On the days a season's player stats are archived (around 20 June, 18 July and 27 August) the game could sit on "Processing, Please Wait" for minutes. Those days now take seconds (same save, 27 to 29 August: 237 s before, 15 s after). The game writes exactly the same data; it just stops reopening its stats file once per record.
- **One installer for both.** `install.cmd` asks: both, scaling only, or freeze fix only. `uninstall.cmd` asks the same way.
- The freeze fix needs a `cm0102.exe` patched with the CM0102 Patcher, which most players use. The installer checks all 16 places it changes first. On any other exe it says so and installs only the scaling.
- Removing the freeze fix puts `cm0102.exe` back byte for byte. A copy of the exe is also kept as `cm0102.exe.histfix-backup`.
- The installer now tells that the game is running by whether its files are in use, so another copy of the game running elsewhere no longer blocks it.

The scaling and sharp text are the same as in 1.0.1.

# CM 01/02 Scale To Fit 1.0.1

## Fixed

- **Accented letters in sharp text.** Names such as Magalhães or Hincapié lost their accented letter (é, ã, ñ, ü, Ø and the rest of Latin 1). The game's fonts build these letters from two parts, a base letter and an accent, and 1.0.0 left them out. They are now drawn like every other letter.

Everything else is as in 1.0.0 below.

# CM 01/02 Scale To Fit 1.0.0

The first public release.

## What's in it

- **Resizable window.** The game opens in an 800x600 window. Drag an edge or corner, or click Maximize, and the whole game scales with it, keeping its 4:3 shape. Alt+Enter switches to full screen and back.
- **Live resize.** The picture follows the window while you drag. Stock cnc-ddraw freezes the picture during a drag and catches up when you let go. Fast drags show no black edges.
- **Smaller than 800x600.** The window goes down to 320x240 (40%). Set `min_window_scale` in ddraw.ini to change it.
- **Sharper picture.** Above 800x600 the picture is scaled with AMD FSR 1.0. At exactly 800x600 it is shown pixel for pixel.
- **Sharp text.** At any size other than 800x600, the game's text is drawn again at the window's own resolution:
  - body text in the game's own Eras;
  - title banners in the game's own HandelGothic, with the game's soft drop shadow;
  - arrow icons in the game's own symbol font;
  - boxes you type in, cursor included.
- **The game's own fonts, nothing to install.** At start, the scaler reads every letter's outline from Data\small.t2k and Data\large.t2k through the game's own font engine. It makes TrueType fonts from them in memory, used only inside the game.
- **Safe fallbacks.**
  - Text it can't match exactly keeps the game's own pixels, so text is never lost or doubled.
  - On a game version other than 3.9.68, the scaling still works and sharp text stays off.
  - Without OpenGL 3, the window still scales, without FSR or sharp text.
- **Installer.**
  - Finds the game, or asks for the folder.
  - Sets Screen Mode to Full and keeps a copy of game.cfg.
  - Keeps and restores any ddraw.dll that was there before.
  - Uninstall puts everything back.

## Requirements

- Championship Manager 01/02 3.9.68
- Windows 10 or 11 (tested on Windows 11)
- OpenGL 3.0 or newer
- Administrator rights (the installer asks)

## Not changed

cm0102.exe and your saved games are not touched. The scaler is ddraw.dll, ddraw.ini and a Shaders folder in the game folder.

## Known limits

- The in-game Screen Mode must stay on Full for the window to scale.
- Maximize and Alt+Enter restart the renderer, which takes about 0.3 s. Dragging is live.
- With Traditional fonts picked in Game Settings, text is left as the game draws it.
- Tested with the standard 800x600 game. Executables patched to a higher resolution have not been tested with sharp text.

## Based on

cnc-ddraw 7.1.0.0 (commit 541b5de) by FunkyFr3sh, MIT licence.
