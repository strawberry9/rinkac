# Fireworks, in RinkaC

New Year's Eve over a harbour, full screen, with no sound: one of the
[milkshakes](https://github.com/strawberry9/milkshakes) that were written in
CobaltC, in RinkaC. Like [`xmastree.rkc`](../merryxmas), it is a standalone
`.rkc` file that uses two C libraries, SDL2 and OpenGL, and so glibc.

| File | What it is | Try |
|---|---|---|
| [`fireworks.rkc`](fireworks.rkc) | A three-minute show with a countdown fired into the sky, the new year written in stars at midnight and a finale; then another, not the same. It can also keep the real time and wait for the real new year | `./fireworks`, `./fireworks midnight`, `./fireworks window`, `./fireworks shot 77 a.ppm`, `./fireworks check` |

Build it with

    rinkac -glibc -l:libSDL2-2.0.so.0 -l:libGL.so.1 -o fireworks fireworks.rkc

`-l:` names a library by its file, as Debian and Ubuntu have these two without
the `libSDL2.so` and `libGL.so` that `-lSDL2` and `-lGL` would look for. The
card needs OpenGL 3.3.

Controls: click for a shell that breaks where you point, space for five at
once, `n` straight to the countdown, `f` full screen or window, `p` pause, `esc`
or `q` leave. With `midnight`, `n` and `p` do nothing.

`./film.sh fireworks` makes `video/fireworks.mp4`, the whole show, and
`./film.sh fireworks 60` a minute of it: 1920×1080 at 60 pictures a second,
H.264 with a silent sound track. It needs `ffmpeg`. The program's `film` mode
draws every picture at its best quality, however long each takes.

    SONG=Chingiz-Truth.m4a CREDIT='2019 Chingiz (Çingiz Mustafayev) - Truth' ./film.sh fireworks

makes the whole show with a song under it, which fades out over the last eight
seconds, and a line of text over the first nine that says whose it is. That
takes about five minutes on the machine below. `SONG` can be any sound file that
`ffmpeg` reads, and either of the two can be left out.

## How it is put together

- **No star is stored or moved.** A shell is some twenty numbers. From those,
  its age and a star's own number the card works out where the star is, and
  where it was for each piece of its trail.
- **The programme** is written in RinkaC from a random start: 75 seconds before
  midnight and 104 after, in acts. The figures and letters are strokes on a 4 by
  6 sheet, turned into 1,024 places each.
- **The tower clock shows the time of the show**, which with `midnight` is the
  real time. The real new year is found with `localtime_r` and `mktime`, so it
  follows this computer's time zone.
- **It asks less of a slower card**: four steps, each a smaller picture with
  fewer stars.

## What became of CobaltC's things

The shaders, the numbers and the order in which the dice are thrown are those
of `fireworks.cb`. [`merryxmas`](../merryxmas) says how most of the rest was
translated. What is new here:

- **`Vec<Shell>`** is a pointer and a count, with room made by `grow` of
  `std::rinka`. Functions that only read take a slice, `const Shell[]`.
- **The kinds of shell** are an `enum`, so the `switch` over them has to name
  each one.
- **A list whose length is known**, such as the 1,024 places of a sign, is an
  array of the caller's, passed as a slice to be filled.
- **`struct tm`** is `std`'s, where the CobaltC program counts its bytes.

## Checked

On 2026-12-26, on an NVIDIA GeForce GT 710 with NVIDIA's driver 470.256.02:

- **The pictures are the same as CobaltC's, byte for byte**, optimized and with
  `-O0`: 21 of `shot`, from 2 to 300 seconds in, most at 1920×1080 and one each
  at 1280×720, 640×1024 and 4096×64. So is the first second of `film`, optimized.
- `./fireworks check` passes with the same counts as the CobaltC program's: a
  figure 7 alone in the sky lights all 1,024 of its places where the camera's
  sums put them, and nothing else. The busiest moments take about 11 ms a
  picture at 1920×1080, against 16.7 at 60 a second.
- 11 `unittest` blocks pass, also with `-O0`. `../run_all.sh` runs them where
  the two libraries are.
- An unknown word, a `shot` without a file, a path that cannot be written and a
  video driver that does not exist each exit 1 with a message.
- `window` and `midnight` ran on SDL's `offscreen` driver, where nobody sees
  them, with a script in place of the mouse and the keys: a click, space, `n`,
  `f`, `p` and `q`. They went on drawing and left when asked to.

Not checked: the window on a real screen; `midnight` reaching a real new year;
the steps down in quality as they happen; any other card.
