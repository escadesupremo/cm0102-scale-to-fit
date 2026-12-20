# CM 01/02 Scale To Fit

Championship Manager 01/02 in a window you can resize, with sharp text at any size.

- **Drag to resize.** The game opens in an 800x600 window. Drag an edge or corner, or maximize it, and the whole game scales live, keeping its 4:3 shape. Alt+Enter switches to full screen and back.
- **Smaller too.** Down to 320x240, for a corner of a big screen.
- **Sharper picture.** Above 800x600 the picture is upscaled with AMD FSR 1.0. At 800x600 it is pixel for pixel.
- **Sharp text.** At any other size the game's text is drawn again at the window's own resolution, in the game's own fonts (Eras for the text, HandelGothic with its drop shadow for the title banners). It stays crisp instead of being stretched with the picture.
- **Nothing else to install.** No fonts, no exe patch. cm0102.exe and your saves are not touched.

## Screenshots

The same screen in a maximized window (1505x1129), at 1:1 pixels:

![Stock scaling stretches the game's 800x600 text; Scale To Fit draws it again at the window's resolution](docs/sharp-text.png)

Maximized:

![The squad screen in a maximized window](docs/maximized.png)

And smaller than the game's own 800x600 (here 400x300):

![The player screen in a 400x300 window](docs/small-window.png)

Screenshots are from the free 3.9.68 game with a data update. The background picture was swapped for a plain one.

## Download and install

1. Download `CM0102-Scale-To-Fit-1.0.1.zip` from [Releases](../../releases) and unpack it anywhere.
2. Exit the game.
3. Double-click `install.cmd` and say Yes to the admin prompt. It finds the game in the usual folders, or asks you to pick the folder with `cm0102.exe`.
4. Start the game as usual.

To remove it, double-click `uninstall.cmd`. If another `ddraw.dll` was there before, it is put back.

## Requirements

- Championship Manager 01/02 **3.9.68** (the free official release). On other versions the scaling works and the sharp text stays off.
- Windows 10 or 11 (tested on Windows 11).
- OpenGL 3.0 or newer. Without it the window still scales, without FSR or sharp text.
- Administrator rights for the game folder (the installer asks).

The game must be on *Game Settings > Screen Mode > Full* for the window to scale. The installer sets that and keeps a copy of your `game.cfg`; the game still shows in a window.

## Settings

In `ddraw.ini` in the game folder, section `[cm0102]`:

| Setting | Default | |
|---|---|---|
| `min_window_scale` | `40` | Smallest window, in percent of 800x600 (100 = stock cnc-ddraw) |
| `sharp_text` | `true` | `false` = the game's own text, scaled with the picture |
| `sharp_text_titles` | `true` | `false` = title banners as the game draws them |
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
- **The game's own fonts** ([`cm_fonts.c`](cnc-ddraw/src/cm_fonts.c)).
  - The game keeps its Bitstream fonts in T2K-compressed sfnt files (`Data\small.t2k`, `Data\large.t2k`) that Windows can't read.
  - At the first string, the scaler reads every glyph's outline through the T2K engine inside `cm0102.exe`, on the game's thread. It writes them into a TrueType font in memory, with the file's own cmap, metrics and kerning.
  - The font is registered for the game process only (`AddFontMemResourceEx`). No font file is written, shipped or installed.
  - A `CM0102Text.ttf` / `CM0102Titles.ttf` next to the game, if present, is used instead.

## Building

```
python -m pip install ziglang
powershell -ExecutionPolicy Bypass -File build.ps1
```

This builds `ddraw.dll` with zig (i686 mingw target) and puts the release in `dist\`. The cnc-ddraw `Makefile` with `i686-w64-mingw32-gcc` compiles the same sources.

## Credits

- [cnc-ddraw](https://github.com/FunkyFr3sh/cnc-ddraw) by FunkyFr3sh and contributors, MIT licence.
- AMD FSR 1.0 (EASU) shader, ported from [shadertoy.com/view/stXSWB](https://www.shadertoy.com/view/stXSWB), and the Catmull-Rom shader by TheRealMJP, both MIT licence, as shipped with cnc-ddraw.
- [CM0102 Display Fix](https://github.com/wraith-wall/CM0102-Display-Fix) by wraith-wall (MIT) showed that the game's text can be redrawn at screen resolution from its `draw_string`. This is a separate implementation of that idea.

MIT licence, see [LICENSE](LICENSE). Not affiliated with Sports Interactive, Eidos or Square Enix.
