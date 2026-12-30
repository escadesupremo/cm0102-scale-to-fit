# CM 01/02 Scale To Fit

Championship Manager 01/02 in a window you can resize, with sharp text at any size, plus a fix for the long "Processing" freeze on the days a season's player stats are archived. One installer: both, or either one.

- **Drag to resize.** The game opens in an 800x600 window. Drag an edge or corner, or maximize it, and the whole game scales live, keeping its 4:3 shape. Alt+Enter switches to full screen and back.
- **Smaller too.** Down to 320x240, for a corner of a big screen.
- **Sharper picture.** Above 800x600 the picture is upscaled with AMD FSR 1.0. At 800x600 it is pixel for pixel.
- **Sharp text.** At any other size the game's text is drawn again at the window's own resolution, in the game's own fonts (Eras for the text, HandelGothic with its drop shadow for the title banners). It stays crisp instead of being stretched with the picture.
- **Freeze fix.** Around 20 June, 18 July and 27 August the game can sit on "Processing, Please Wait" for minutes. The fix makes those days take seconds (same save, 27 to 29 August: 237 s before, 15 s after). The game writes exactly the same data.
- **Nothing else to install.** No fonts. The scaling doesn't touch cm0102.exe; the freeze fix patches it, after keeping a copy. Your saves work with and without it.

## Screenshots

The same screen in a maximized window (1505x1129), at 1:1 pixels:

![Stock scaling stretches the game's 800x600 text; Scale To Fit draws it again at the window's resolution](docs/sharp-text.png)

Maximized:

![The squad screen in a maximized window](docs/maximized.png)

And smaller than the game's own 800x600 (here 400x300):

![The player screen in a 400x300 window](docs/small-window.png)

Screenshots are from the free 3.9.68 game with a data update. The background picture was swapped for a plain one.

## Download and install

1. Download `CM0102-Scale-To-Fit-1.2.0.zip` from [Releases](../../releases) and unpack it anywhere.
2. Exit the game.
3. Double-click `install.cmd` and say Yes to the admin prompt. It finds the game in the usual folders, or asks you to pick the folder with `cm0102.exe`.
4. Pick what to install: `1` both, `2` scaling only, `3` freeze fix only.
5. Start the game as usual.

To remove it, double-click `uninstall.cmd` and pick the same way. If another `ddraw.dll` was there before, it is put back. Removing the freeze fix puts `cm0102.exe` back byte for byte.

Command line: `scale.ps1 install|uninstall|status ["game folder"] [-Parts both|scaler|freezefix]`.

## Requirements

- Championship Manager 01/02 **3.9.68** (the free official release). On other versions the scaling works and the sharp text stays off.
- For the freeze fix: `cm0102.exe` **3.9.68**, as released or patched with the **CM0102 Patcher**, the community patcher most players use. The installer checks every place it changes before writing anything. On any other exe it says so and installs only the scaling.
- Windows 10 or 11 (tested on Windows 11).
- OpenGL 3.0 or newer. Without it the window still scales, without FSR or sharp text.
- Administrator rights for the game folder (the installer asks).

The window scales on both *Game Settings > Screen Mode* settings, Full and Windowed (on other versions than 3.9.68, only on Full). The installer sets Full and keeps a copy of your `game.cfg`; either way the game shows in a window.

## Settings

In `ddraw.ini` in the game folder, section `[cm0102]`:

| Setting | Default | |
|---|---|---|
| `min_window_scale` | `40` | Smallest window, in percent of 800x600 (100 = stock cnc-ddraw) |
| `sharp_text` | `true` | `false` = the game's own text, scaled with the picture |
| `sharp_text_titles` | `true` | `false` = title banners as the game draws them |
| `windowed_as_full` | `true` | `false` = Screen Mode Windowed doesn't scale, as in stock cnc-ddraw |
| `shader` | `Shaders\interpolation\fsr.glsl` | `Shaders\interpolation\catmull-rom-bilinear.glsl` is softer |

Everything else in `ddraw.ini` is [cnc-ddraw's own settings](https://github.com/FunkyFr3sh/cnc-ddraw).

## How it works

It is [cnc-ddraw](https://github.com/FunkyFr3sh/cnc-ddraw) 7.1.0.0, an open-source DirectDraw replacement, with these changes (see the second commit for the full diff):

- **`min_window_scale`.** Lets the window go below the game's 800x600.
- **Live resize.** Stock cnc-ddraw stops drawing while the window is dragged and restarts its renderer when you let go. This build keeps drawing during the drag. It draws into a borderless child surface as big as the screen, so fast drags show no black edges.
- **Sharp text** ([`cm_text.c`](cnc-ddraw/src/cm_text.c)).
  - The game still draws every string itself, into its 800x600 16-bit back buffer.
  - A detour on its `draw_string` (0x5E5160 in 3.9.68, checked byte for byte before it is touched) records each string's box, with the pixels before and after.
  - When a frame is uploaded, every string still on screen exactly as drawn gets its text-free background back.
  - After the FSR pass, the string is drawn again with TrueType at window resolution. Size and baseline are fitted from the game's own glyph boxes.
  - Text it can't match exactly keeps the game's pixels, so text is never lost or doubled.
  - Typing boxes keep their cursor, and title banners get the game's soft drop shadow, remade at the new size.
- **Screen Mode Windowed scales too** ([`cm_mode.c`](cnc-ddraw/src/cm_mode.c)).
  - On Windowed, the game sets its window up itself and asks for a desktop-sized display mode, so cnc-ddraw shows the picture unscaled in a corner.
  - A 5-byte detour on the game's display setup (0x5E2620 in 3.9.68, checked byte for byte first) passes it "fullscreen" every time. The game then runs its Full path, and cnc-ddraw turns that into the scaling window as usual.
  - The setting in `game.cfg` is left alone.
- **The game's own fonts** ([`cm_fonts.c`](cnc-ddraw/src/cm_fonts.c)).
  - The game keeps its Bitstream fonts in T2K-compressed sfnt files (`Data\small.t2k`, `Data\large.t2k`) that Windows can't read.
  - At the first string, the scaler reads every glyph's outline through the T2K engine inside `cm0102.exe`, on the game's thread. It writes them into a TrueType font in memory, with the file's own cmap, metrics and kerning.
  - The font is registered for the game process only (`AddFontMemResourceEx`). No font file is written, shipped or installed.
  - A `CM0102Text.ttf` / `CM0102Titles.ttf` next to the game, if present, is used instead.
- **The freeze fix** ([`freeze-fix/histfix.py`](freeze-fix/histfix.py)).
  - At a season's end the game archives every player's season stats into `player stats history.tmp` (the loop at 0x7C1350, called from 0x5D5E74).
  - Its file list class reopens and closes that file for every record. Windows Defender makes each reopen of a just-written file wait about 13 ms, so thousands of records add up to minutes.
  - The fix sends the loop's call and the 14 `fopen`/`fclose` calls in that class (0x58E2A0-0x58F460) through 352 bytes of code.
  - Where that code goes depends on the exe. With the CM0102 Patcher it goes into the `.nick` section that patcher adds (0xFE0000). On the exe as released it goes into the free end of `.text` (0x966680, a gap no Patcher option writes to), and its variables into the unused end of `.data` (0xDE4800). There, the PE header's sizes of `.text` and `.data` grow to the page end (the values the Patcher also sets), so Windows loads the code.
  - While the loop runs, opening the same file returns the already open handle, positioned as a fresh open would be, and closing it only flushes. Afterwards the file is closed once.
  - Outside the loop both hooks go straight to the game's own functions.
  - `histfix.py` holds the code as assembly and writes [`package/freeze-fix.json`](package/freeze-fix.json): one table per kind of exe, listing every place with the bytes it must have before and the bytes it gets. The installer applies the table that fits.

## Building

```
python -m pip install ziglang
powershell -ExecutionPolicy Bypass -File build.ps1
```

This builds `ddraw.dll` with zig (i686 mingw target) and puts the release in `dist\`. The cnc-ddraw `Makefile` with `i686-w64-mingw32-gcc` compiles the same sources.

The freeze fix's table is committed. To make it again from the assembly: `python -m pip install keystone-engine`, then `python freeze-fix/histfix.py json package/freeze-fix.json`.

## Credits

- [cnc-ddraw](https://github.com/FunkyFr3sh/cnc-ddraw) by FunkyFr3sh and contributors, MIT licence.
- AMD FSR 1.0 (EASU) shader, ported from [shadertoy.com/view/stXSWB](https://www.shadertoy.com/view/stXSWB), and the Catmull-Rom shader by TheRealMJP, both MIT licence, as shipped with cnc-ddraw.
- [CM0102 Display Fix](https://github.com/wraith-wall/CM0102-Display-Fix) by wraith-wall (MIT) showed that the game's text can be redrawn at screen resolution from its `draw_string`. This is a separate implementation of that idea.

MIT licence, see [LICENSE](LICENSE). Not affiliated with Sports Interactive, Eidos or Square Enix.
