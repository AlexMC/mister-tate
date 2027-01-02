# mister-tate

Vertical (TATE) arcade games, upright, on a horizontal 15 kHz CRT over MiSTer's direct video, with **unmodified cores**.
Status: about 400 games work on the one cabinet it was made on (MiSTercade V2 over direct video, composite sync, a Nanao
MS9 monitor). 81 were looked at on the tube, the others judged from captured frames and timing. Nothing else was tried: not
other monitors, not other ways to connect one. It does nothing without `direct_video=1`.

A fork of MiSTer's `Main` (pinned in `MAIN_COMMIT`) that runs only for the games listed in `MiSTer.ini`:

1. The scaler stores every frame the core draws in DDR3, even when direct video shows the core itself.
2. A thread copies the finished frame, turns it and draws it in the Linux framebuffer (about 2 ms of work per frame).
3. The scaler shows the framebuffer at 15 kHz, the way MiSTer's own menu works over direct video.
4. The pixel clock is set to fit the game's own speed, once, before the picture appears. The speed is learned and
   kept in `tate/<game>.rate`. The small drift left is taken out of the blank between frames, a line at a time.

Added delay: one frame plus 4 ms (`behind`) in theory; not measured.

## Use

Candy Cab installs and switches it: SETTINGS, VERTICAL GAMES. By hand:

1. Unpack `mister-tate.tar.gz` from the latest release on the SD card, so that `/media/fat/tate/` exists. Do this from the
   menu, never while a turned game runs: the cabinet restarted once at that moment.
2. `sh /media/fat/tate/tate.sh on` adds the games of `games.txt` to `MiSTer.ini`, `off` takes them out again.
   `tate/MiSTer.ini.before` is the file as it was before the first time.

To build it: `build.sh` (Docker; the toolchain image comes from LinkSync's `main/build.sh`, any arm-linux-gnueabihf GCC 10
with Main's Makefile does too), then `package.sh` for the archive.

- `tate/games.txt`: one line per game (MRA setname, or `core:` and the start of the core's file name) with options:
  `on=0` leave it alone (for a core that turns its own picture),
  `flip=1` turn the other way, `lines=224|232|240` height, `sharp=1`, `smooth=0`, `x=`, `y=`, `behind=` (ms).
- Live: the same options written to `/tmp/tate.ctl`. `on=0` shows the original sideways picture.
- `/tmp/tate.stats`: every 2 s, frames, late and missed frames, work time, distance from the target moment.

## Things that were not obvious

- The HDMI chip must send every pixel twice at 12.6 MHz. Main leaves that to the chip for the menu and off for games;
  without it the picture is completely out of sync. Left to itself the chip sometimes does not do it (Out Zone, 284
  lines), so it is ordered to (register 0x3B = 0x4A; 0x3D then reads 0x40 or more).
- Following the game by changing the line length does not work: whole frames now and then make the picture shake,
  part of every frame leaves a visible step where the length changes. So every line has the same length.
- Opening Main's menu switches its framebuffer off, and with it this picture: `video_fb_enable()` and the output part of
  `video_mode_adjust()` do nothing while a game is turned. The menu starts with "Back to menu", as in MiSTer-MagiK.
- Main's battery check holds the CPU in the kernel for up to 7 ms per read (`PREEMPT_NONE`), every 2 s on the menu's
  information page, if anything answers at its address, as a MiSTercade does. It is skipped. And a phase error is only
  believed after a second of clean frames: reacting to one bad measurement made the picture jump by 40 lines.
- The threads run on CPU 1, with Main. On CPU 0 USB interrupts hold them up for 5 to 40 ms at times.
- Showing the framebuffer changes the size the scaler stores (it no longer shrinks the core to its own window).
- The header of a scaler buffer changes when the *next* frame starts to be written there.
- The Linux text cursor draws into the same framebuffer: the console is put in graphics mode meanwhile.
- The MRA's rotation (cw/ccw) does not tell which way is up: `flip` is per game.

`src/` is the code, `patches/main.patch` the hooks in Main (FPGA lock taken from LinkSync), `tests/turn_test.cpp` checks
the turning against a plain reference. GPL-3.0, as Main.

## Games that stay as they are
- Seen in the run over all vertical games (2027-01-01, `review/rest-verdicts.json`): Breakout (63.4 Hz), Shot Rider and
  Traverse USA (50 Hz) are outside the range of 250 to 295 lines; Tac-Scan is 720 pixels wide; Complex X sends nothing.
- Gyruss: the DB9 builds (2026-09-30, 2026-10-24) keep sending their own picture whatever Main asks. Sign: `phase` stuck at
  about -4.3 ms and `fixes` counting up in `/tmp/tate.stats`. The official core works, so the cab has
  `_Arcade/cores/Gyruss_20261029.rbf` beside the DB9 one; Main takes the latest date. A newer DB9 build would win again.
  Undo: delete that file.
