# RinkaC showcases

Six small, complete programs, and six larger ones further down. Each shows a
different side of the language, and the comment at its top says which. What it
prints is in the `.out` file beside it.

| Showcase | What it shows |
|---|---|
| [`shapes.rkc`](shapes.rkc) | **Types and values.** Structures and enumerations, an anonymous union, initializers that name members, `%v` for any value and for the names of an enumeration, functions used before they are declared |
| [`life.rkc`](life.rkc) | **Constants and values.** `const` as the size of an array, `static_assert`, structures as arguments and results |
| [`machine.rkc`](machine.rkc) | **Functions as values.** Pointers to functions, a table of functions indexed by an enumeration, a `const` table in a function that exists once |
| [`words.rkc`](words.rkc) | **Memory by hand.** A hash table from `malloc`, structures that end in an array of any length, `qsort`, `defer`, a `noreturn` function, standard input and arguments |
| [`server.rkc`](server.rkc) | **Threads and connections.** Workers that take connections from a queue, `pthread_mutex_t` with `defer`, `thread_local` and atomic objects, `here()` in an own function that checks results, `Format` in one that prints |
| [`ledger/`](ledger) | **A program of several files.** Modules in files of their own, a module that has one of its own, `export import`, a type that others have pointers to and cannot look into, `unittest` blocks |

They can be read in this order. After `make` in the directory above:

    ../build/rinkac --run shapes.rkc
    ../build/rinkac --run words.rkc 5 <words.in
    ../build/rinkac --run ledger/main.rkc
    ../build/rinkac --unittest --run ledger/main.rkc
    ./run_all.sh

`run_all.sh` runs all of them, optimized and with `-O0`, and compares the output
with the `.out` files. `make check` does that too.

## Six that go further

Larger programs, each of which leans on one side of the language until it
either holds or gives. Each checks itself against something that is known from
elsewhere.

| Showcase | What it is | What it leans on |
|---|---|---|
| [`lisp.rkc`](lisp.rkc) | An interpreter for a small Lisp, which runs [`lisp.in`](lisp.in): functions that remember where they were made, calls in the last place that need no stack, and a store of 20,000 cells through which eight million pass | A value in one word, told apart by its lowest bits; a collector that finds what is in use by reading the stack itself, after `setjmp` has put the registers there; `longjmp` out of an error at any depth; `__int128` to notice a product that does not fit |
| [`deflate.rkc`](deflate.rkc) | gzip's format, written and read: the search for repetitions, Huffman codes made to measure, all three kinds of blocks. gzip reads what it writes, and it reads what gzip writes | Bits put together in an `unsigned long`; slices for everything that is read, so that almost 3,000 damaged streams end in a message and none in a read past an end; constant tables |
| [`rays.rkc`](rays.rkc) | A ray tracer: mirrors that show mirrors, a sun with soft shadows. `rays picture.ppm 1920 1080` writes the picture | A point as a structure of three numbers, passed and returned as a value; threads that take rows from an atomic counter; floating numbers that come to the same bits on one thread and on seven, with the optimizer and without |
| [`perft.rkc`](perft.rkc) | Counts the games of chess from five positions, 4,865,609 of five moves from the beginning, and compares with the numbers that are known | Sets of squares as `unsigned long`, whose pieces `lowest_bit` finds with one instruction; structures as values, so that a move makes a new position and none is taken back |
| [`jit.rkc`](jit.rkc) | Reads formulas such as `if(x % 2 = 0, x / 2, 3 * x + 1)` and turns them into machine code in memory, which the processor runs; a walk over the same tree has to agree at 40,401 points | Memory from `mmap` that is written, then made executable, and called through a cast to `long (*)(long, long)`; a tree in an array; a message that shows with `^` where the reading stopped |
| [`json.rkc`](json.rkc) | Reads JSON and lays it out, or finds the part that `rooms.2.id` leads to; what is wrong is told with its line and column. It accepted and refused the same as Python's reader, for 6,000 documents of which most were damaged | `std::rinka`: what is read are slices of the file, copied only where a `\` is to be replaced; a tree in an arena; `Text` for the output; UTF-8 |

    ../build/rinkac --run lisp.rkc <lisp.in
    ../build/rinkac --run deflate.rkc <deflate.in
    ../build/rinkac -o deflate deflate.rkc && ./deflate -c <README.md | gzip -d
    ../build/rinkac -o rays rays.rkc && ./rays picture.ppm 1920 1080
    ../build/rinkac -o perft perft.rkc && ./perft "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq -" 6
    ../build/rinkac -o jit jit.rkc && ./jit "x * x - y" 12 5
    ../build/rinkac -o json json.rkc && ./json json.in rooms.2.id

### What they found

Writing them was also a test of the language. All six were possible as they
are, in between 350 and 980 lines each, and each ran correctly within a few
corrections of being written. What gave:

- **Fixed since.** There was no way to ask how many processors there are:
  `sysconf(_SC_NPROCESSORS_ONLN)` is in `std::posix::env` now.
  `strchr("KQkq", c) - "KQkq"` compiled, and was wrong, as the two literals are
  two objects: it is an error now, like `s == "abc"`. There were no functions
  for `float`, such as the `sqrtf` that `rays.rkc` now has, nothing that finds or
  counts bits, for which `perft.rkc` had `asm`, and four of the programs had
  their own way to read all of a file.
- **A choice between two literals is not a slice.** `"}"` is one where a slice
  is wanted, but `table ? "}" : "]"` is a pointer, which `json.rkc` met twice.
- **Nothing is computed when compiling.** A table that follows from a rule,
  such as `deflate.rkc`'s 256 sums or `perft.rkc`'s moves of a knight, is filled
  when the program starts, or written out in the source.
- **Speed.** `deflate.rkc` packs text and programs to within half a percent of
  `gzip -6`, in 1.4 to 1.7 times gzip's time; `perft.rkc` makes 19 million
  positions a second on the machine these were written on, an i3-2120 of 2011.

## Two for the graphics card

[`merryxmas/xmastree.rkc`](merryxmas) draws a Christmas tree with OpenGL: 2,500
lines that use two C libraries, SDL2 and OpenGL, with `-glibc`. It makes, byte
for byte, the pictures of the CobaltC program it was first written from. `run_all.sh`
runs its `unittest` blocks, which need no card.

[`happynewyear/fireworks.rkc`](happynewyear) is a New Year's Eve show over a
harbour, made in the same way and compared with its CobaltC program in the same
way.

For the rules behind what they show, see [the language](../docs/language.md) and
[the library](../docs/library.md).
