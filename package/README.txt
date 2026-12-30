CM 01/02 Scale To Fit 1.2.0
===========================

Championship Manager 01/02 in a window you can resize, with sharp text at
any size. Plus a fix for the long freeze on the days a season's player
stats are archived. Install both, or either one.

What it does
  The game opens in an 800x600 window that you can resize: drag an edge or
  corner, or click Maximize. The whole game scales with the window and keeps
  its 4:3 shape. The picture follows the window live while you drag.
  - Bigger: up to your whole screen. Alt+Enter switches to full screen and back.
  - Smaller: down to 320x240 (40% of 800x600).
  - Sharper picture: when the window is bigger than 800x600 the picture is
    scaled with AMD FSR. At exactly 800x600 it is shown pixel for pixel.
  - Sharp text: at any other size the game's text is drawn again at the
    window's own resolution, in the game's own fonts (Eras, and HandelGothic
    for the title banners), so it stays crisp instead of being stretched
    with the picture.

The freeze fix
  On the days a season's player stats are archived (around 20 June,
  18 July and 27 August, depending on the leagues you run) the game sits on
  "Processing, Please Wait" for minutes, and can look crashed. It reopens
  its "player stats history.tmp" file once for every record, and Windows
  Defender holds up each reopen. The fix keeps the file open while that
  archive runs. The game writes exactly the same data; it just stops
  reopening the file thousands of times.
  Measured on the same save (27 to 29 August): 237 s before, 15 s after.

What you need
  - Championship Manager 01/02 patched to 3.9.68 (the free official release
    is 3.9.68). Other versions: the scaling works, the sharp text stays off.
  - For the freeze fix: cm0102.exe 3.9.68, as released or patched with the
    CM0102 Patcher (the community patcher most players use). The installer
    checks every byte it changes first. If the fix doesn't fit your exe, it
    says so and installs only the scaling.
  - Windows 10 or 11 (tested on Windows 11).
  - A graphics card with OpenGL 3.0 or newer (any PC from the last ten years
    or so). Without it the window still scales, without FSR or sharp text.
  - Administrator rights, because the game folder is usually in
    Program Files. The installer asks for them.
  Nothing else: no fonts to install. The scaling doesn't change cm0102.exe;
  the freeze fix does (a copy of the exe is kept first).

Install
  1. Exit the game.
  2. Double-click install.cmd and say Yes to the admin prompt.
     It finds the game in the usual folders, or in the folder you unpacked
     this into. If it can't, it asks you to pick the folder with cm0102.exe.
  3. Pick what to install: 1 = both, 2 = scaling only, 3 = freeze fix only.
  4. Start the game as usual.

Remove
  Double-click uninstall.cmd and pick what to remove, the same way. If
  another ddraw.dll was there before, it is put back. Removing the freeze
  fix puts cm0102.exe back exactly as it was.

Good to know
  - The window scales on both Game Settings > Screen Mode settings, Full
    and Windowed, and the game shows in a window either way. (On other
    versions than 3.9.68, only on Full.) The installer sets Full, and
    uninstall sets it back to Windowed.
  - The installer keeps a copy of your game settings as game.cfg.before-scale,
    and of cm0102.exe (before the freeze fix) as cm0102.exe.histfix-backup.
  - Your saves work with and without the freeze fix.
  - Maximize and Alt+Enter restart the renderer, so they take about 0.3 s.
    Dragging is live.
  - Text the scaler can't match exactly keeps the game's own pixels, so text
    is never lost or doubled. If you pick the Traditional fonts in Game
    Settings, all text is left as the game draws it.
  - Updating from an earlier build: run install.cmd again.
  - Running the CM0102 Patcher after installing the freeze fix: remove the
    freeze fix first, then install it again after patching.

Settings (ddraw.ini in the game folder, section [cm0102])
  min_window_scale=40      smallest window, percent of 800x600 (100 = stock)
  sharp_text=true          false = the game's own text, scaled with the picture
  sharp_text_titles=true   false = leave the title banners as the game draws them
  windowed_as_full=true    false = Screen Mode Windowed doesn't scale, as in
                           stock cnc-ddraw
  shader=Shaders\interpolation\fsr.glsl
                           the scaling filter. Shaders\interpolation\
                           catmull-rom-bilinear.glsl is softer.
  The rest of ddraw.ini are cnc-ddraw's own settings.

How it works
  It puts cnc-ddraw, an open-source DirectDraw replacement
  (github.com/FunkyFr3sh/cnc-ddraw, MIT licence), into the game folder:
  ddraw.dll, ddraw.ini and a Shaders folder. This ddraw.dll is cnc-ddraw
  7.1.0.0 built with these changes:
  - min_window_scale: the window can go smaller than the game's 800x600.
  - Live resize: stock cnc-ddraw stops drawing while you drag the window and
    restarts its renderer when you let go. This build keeps drawing during
    the drag. It draws into a borderless surface as big as your screen
    inside the game window, so fast drags show no black edges.
  - Sharp text: the game still draws every string itself. The scaler notes
    where each one went and what was under it. While that text is on screen
    exactly as the game drew it, it shows what was under it and draws the
    string again with TrueType at the window's size, after the FSR pass.
  - Screen Mode Windowed: the scaler makes the game set its display up the
    Full way on both settings, so the window scales either way.
  - The game's own fonts: the game keeps its fonts in a compressed format
    Windows can't read (Data\small.t2k = Eras, Data\large.t2k =
    HandelGothic). At start, the scaler reads every letter's outline through
    the game's own font engine and makes TrueType fonts from them in memory,
    used only inside the game. No font file is written or installed.
  The freeze fix changes 16 places in cm0102.exe: the call to the archive
  loop and the file opens and closes it uses go through a small piece of
  code that keeps "player stats history.tmp" open while the loop runs.
  On the exe as released, two section sizes in the exe's header grow as
  well, so Windows loads that code. freeze-fix.json lists every place, for
  each kind of exe, with the bytes it must have before and the bytes it gets.

Source, issues and release notes
  https://github.com/escadesupremo/cm0102-scale-to-fit

Credits
  - cnc-ddraw by FunkyFr3sh and contributors (MIT licence).
  - AMD FSR 1.0 (EASU) upscaling shader, ported from
    shadertoy.com/view/stXSWB (MIT licence), and the Catmull-Rom shader by
    TheRealMJP (MIT licence), both as shipped with cnc-ddraw.
  - CM0102 Display Fix by wraith-wall (github.com/wraith-wall/CM0102-Display-Fix,
    MIT licence) showed that the game's text can be redrawn at screen
    resolution from its draw_string function; this is a separate
    implementation of that idea.
  Not affiliated with Sports Interactive, Eidos or Square Enix.
