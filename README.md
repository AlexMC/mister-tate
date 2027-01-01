# mister-tate

Vertical (TATE) arcade games, upright, on a horizontal 15 kHz CRT over MiSTer's direct video, with **unmodified cores**.
Status: prototype. Seen working on one monitor (arcade cabinet, MiSTercade V2, composite sync) with 1943, DoDonPachi and Donkey Kong.

A fork of MiSTer's `Main` (pinned in `MAIN_COMMIT`) that runs only for the games listed in `MiSTer.ini`:

1. The scaler stores every frame the core draws in DDR3, even when direct video shows the core itself.
2. A thread copies the finished frame, turns it and draws it in the Linux framebuffer (about 2 ms of work per frame).
3. The scaler shows the framebuffer at 15 kHz, the way MiSTer's own menu works over direct video.
4. The output follows the game's own speed: each frame's top part has lines one pixel longer than the rest.

Added delay: one frame plus 5 ms (`behind`) in theory; not measured.

## Use

- `build.sh` builds `build/MiSTer_tate` (Docker; toolchain image from LinkSync's `main/build.sh`).
- On the SD card: `tate/MiSTer_tate`, `tate/games.txt`, `tate/install.sh`.
- `sh /media/fat/tate/install.sh on 1943 dkong ddonpach` adds the games to `MiSTer.ini`; `... off` removes them all.
  `tate/MiSTer.ini.before` is the file as it was before the first install.
- `tate/games.txt`: one line per game (MRA setname) with options:
  `flip=1` turn the other way, `lines=224|232|240` height, `sharp=1`, `smooth=0`, `x=`, `y=`, `behind=` (ms).
- Live: the same options written to `/tmp/tate.ctl`. `on=0` shows the original sideways picture.
  `px=` and `rows=` fix the pixels per line and lines per frame, to find what a monitor holds.
- `/tmp/tate.stats`: every 2 s, frames, late and missed frames, work time, distance from the target moment.

Never replace `MiSTer_tate` while a game is using it: the cabinet restarted once at that moment.

## Things that were not obvious

- The HDMI chip must repeat pixels at 12.587 MHz. Main sets that only for the menu (`hdmi_config_set_mode`);
  without it the picture has no sync on a direct-video DAC.
- Changing the line length of whole frames now and then makes the picture shake; a change that wanders up and down
  makes lines tremble. So the change stays at one place in every frame and moves only when the drift requires it.
- Showing the framebuffer changes the size the scaler stores (it no longer shrinks the core to its own window).
- The header of a scaler buffer changes when the *next* frame starts to be written there.
- The Linux text cursor draws into the same framebuffer: the console is put in graphics mode meanwhile.
- The MRA's rotation (cw/ccw) does not tell which way is up: `flip` is per game.

`src/` is the code, `patches/main.patch` the hooks in Main (FPGA lock taken from LinkSync), `tests/turn_test.cpp` checks
the turning against a plain reference. GPL-3.0, as Main.
