# Things to watch, in RinkaC

Programs for the graphics card, full screen, with no sound: the
[milkshakes](https://github.com/strawberry9/milkshakes) that were written in
CobaltC, in RinkaC. One is here so far. It is a standalone `.rkc` file that
uses two C libraries, SDL2 and OpenGL, and so glibc.

| File | What it is | Try |
|---|---|---|
| [`xmastree.rkc`](xmastree.rkc) | A Christmas tree with 700 lamps in falling snow under northern lights, with glass balls, parcels, a snowman and a turning star | `./xmastree`, `./xmastree window`, `./xmastree shot 20 a.ppm`, `./xmastree check` |

Build it with

    rinkac -glibc -l:libSDL2-2.0.so.0 -l:libGL.so.1 -o xmastree xmastree.rkc

which takes a quarter of a second. `-l:` names a library by its file, as Debian
and Ubuntu have these two without the `libSDL2.so` and `libGL.so` that `-lSDL2`
and `-lGL` would look for. The card needs OpenGL 3.3.

`xmastree` controls: space for the next way of lighting the lamps, `f` full
screen or window, `p` pause, `esc` or `q` leave.

`./film.sh xmastree` makes `video/xmastree.mp4`, and `./film.sh xmastree 60` a
minute of it: 1920×1080 at 60 pictures a second, H.264 with a silent sound
track. It needs `ffmpeg`. The program's `film` mode draws every picture at its
best quality, however long each takes.

## What became of CobaltC's things

The shaders, the numbers and the order in which the card is asked for things are
those of `xmastree.cb`. The rest is written as RinkaC has it:

- **`Vec<f32>`** is a structure of a pointer, a count and the room there is,
  grown by `realloc`. Functions that only read take a slice, `const float[]`,
  whose indexes are checked. What CobaltC frees by itself is freed here by
  `free`, in some places with `defer`.
- **`Result` and `?`** are gone. Nothing here can go on after an error, so the
  function that finds one leaves by `give_up`, a `noreturn` function whose
  format the compiler checks like `printf`'s.
- **A shader's text** is a `const` array of pieces, each a row of string
  literals that the compiler joins. What several shaders share is a piece of
  each, by its name. The card's driver takes the pieces as they are, so nothing
  is put together when the program runs.
- **`unsafe`, `rawptr<u8>`** have no counterpart: the C functions are declared
  with `extern` and take pointers. `SDL_Window` is a structure that only SDL
  knows.
- **An `enum` that carries a value**, the key of an input, is a structure of an
  `enum` and a number.
- **`foreach (s in [-1.0, 1.0])`** is a `for` that counts from -1 by 2, and
  `if` as an expression is `? :`.
- **`assert` with a message** is `assert` without: it says the file and line.
- **`Card::open`, `Gpu::paint`** are functions with plain names. A module for
  each would have given `card::open`, but one file of this size reads well
  without.

## Checked

On 2026-12-25, on an NVIDIA GeForce GT 710 with NVIDIA's driver 470.256.02:

- **The pictures are the same as CobaltC's, byte for byte**: `shot` at 0.25,
  0.5, 1, 2, 2.9, 20, 47.3 and 100 seconds at 1920×1080, and at 1280×720,
  640×1024 and 4096×64 at other times; and the first two pictures of `film`.
- `./xmastree check` passes with the same numbers as the CobaltC program's:
  349,152 needles, 29,308 triangles, 190 of 208 lamps bright where the camera's
  sums put them, 1,931,399 pixels changed after three seconds.
- `rinkac -glibc -l:libSDL2-2.0.so.0 -l:libGL.so.1 --unittest --run xmastree.rkc`:
  8 tests pass. `../run_all.sh` runs them where the two libraries are.
- An unknown word, a `shot` without a file, a path that cannot be written and a
  video driver that does not exist each exit 1 with a message.
- The loop that shows pictures in a window ran for six seconds on SDL's
  `offscreen` driver, where nobody sees it, and left when asked to.

Not checked: the window on a real screen, so neither the keys, nor full screen,
nor the steps down in quality as they happen. The code for these is the CobaltC
program's, line for line, but it has not run here.

One thing was seen that belongs to neither language: the **first** run of a
newly built program, CobaltC's or RinkaC's, draws a slightly different picture
from all later runs, with fewer snowflakes. The driver keeps compiled shaders
for each program on disk, and what it compiles the first time seems to compute
the flakes' places a little differently from what it loads afterwards.
