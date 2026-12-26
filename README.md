> “A Bad Day with RinkaC is Better than a Good Day without It”

The rinkafadda (Irish: rince fada or rinnce fada, "long dance") or rinka
is a country or field dance that goes back to sixteenth-century Ireland.

## License

All code and documentation relating to RinkaC in this repository is under the
[BSD Zero Clause License](LICENSE) (0BSD): do what you like with it, with no
conditions, not even credit. That includes the standard library that is linked
into your programs.

The name RinkaC™ is not part of that licence: a changed version of the language
needs a name of its own. [TRADEMARKS.md](TRADEMARKS.md) says what is fine
without asking, which is most things.

# RinkaC

The design principles for RinkaC:
- Have a small conceptual surface area, and be small enough to understand deeply.
- Catch slips with rules, but leave the programmer in control.
- Someone familiar with C can become immediately productive.
- Be usable on x86-64 Linux, or without an operating system, for any project where
  a C-like language could be used.

The idea for RinkaC arose after the painful experience of designing and developing CobaltC,
a language whose many rules were meant to keep AI models from writing bad code. RinkaC bets
that future models won't need all of that: it catches the classic slips of C, and otherwise
leaves the programmer in control.

NOTE: Like CobaltC, RinkaC is experimental, likely has bugs, and may change at any time.

RinkaC is C89 with modules and a selection of C99 and C11 features. It is
written as C is: the types, the declarations, the statements and the
expressions are C's. This is what is new:

- **Modules**, taken from CobaltC: `module`, `import` and `export`. A module is
  a `.rkc` file. Header files do not exist.
- **C's spelling, on one machine.** `int`, `unsigned long`, `struct point p`,
  `int add(int a, int b)`, `int (*f)(int)`, `static`: all as in C. An `int` has
  32 bits and a `long` 64, and `char` has no sign.
- **Checked formats.** The formats of `printf` are C's, and the compiler checks
  them against the arguments: `%d` with a `long` is an error that says `%ld`.
  `%v` prints any number, `bool`, pointer or text by its type.
- **Enumerations that know their names.** `%v` prints `GREEN`, not 1, and a
  `switch` that forgets a constant is an error.
- **Checked indexes.** An index outside of its array stops the program and says
  where. `--no-bounds` turns that off.
- **Slices.** `int[]` is a part of an array that knows its length: what a
  function takes instead of a pointer and a count. `a[2..5]` makes one, `len`
  measures it, and its indexes are checked.
- **Fewer traps.** `if (x = 3)`, `for (...);`, a `case` that falls through and
  other classic slips are errors, each with a way to say that it is meant. So
  are a conversion that can lose a part of the value, a variable that is read
  before it has a value, an integer as the value of an enumeration, writing to a
  string literal, and ignoring the result of `malloc` or of any function
  declared `nodiscard`; a comparison that is always true, as `u >= 0` or
  `c != EOF` for a byte; `sum / count` of integers where a fraction is wanted; a
  loop whose condition nothing in it changes; `p->next` after `free(p)`; a
  condition that is there already, or `n != 1 || n != 2`; a statement that is
  indented like the one that belongs to an `if` without braces, and does not;
  `fgets`, `memcpy` or `scanf("%s")` told to write more than their array has;
  and `strcpy(p, s)` into a `malloc(strlen(s))`. `-1` is less than any unsigned
  number, integers wrap around instead of being undefined, and expressions are
  evaluated from left to right, so `f(i++, i++)` means one thing.
- **Crashes that say where.** A null pointer, a division by zero, a block that
  is freed twice or an `abort` ends the program with the file, the line and
  the calls that led there, without a debugger. A call that the optimizer has
  replaced by the code of the function is not listed; with `-O0` all are.
- **Messages that point.** An error shows the line and the column, and suggests
  the name that was probably meant. One mistake gets one message: what only
  follows from it is not reported. A missing brace is looked for where the
  layout of the lines disagrees with the braces, not at the end of the file.
- **Coming from C.** `rinkabind zlib.h` writes the module that a C library
  needs. `rinkaport -o new src/*.c` turns the source of a C program into RinkaC,
  with its comments, and says what is left for you to decide.
- **Close to the machine**, where that is wanted: threads and atomic operations,
  `asm`, packed structures, 128-bit integers, vectors that the SSE registers
  hold, and programs that run without an operating system.
- **`defer free(p);`** runs a statement when its block ends, however it ends.
- **`unittest` blocks**, as in CobaltC, stand beside the code they test.
- **No macros.** There is no preprocessor. A `const` object with a constant
  value is a true constant, so it can be an array size or a `case`.
- **No declaring before use.** The order of a program's items does not matter,
  so nothing has to be declared twice.
- **`import std;`** brings in the whole standard library. `std::stdc` is C's up
  to C11, with the names and the behavior a C programmer knows; it is complete
  and stays as it is. `std::posix` is the system's interface. `std::rinka` is
  what RinkaC does better with types of its own, such as text that grows,
  slices of text, maps, lists and arenas, and that is the part that grows.

```c
/* shapes.rkc */
export const int CORNERS = 4;

export typedef struct
{
    double side;
} Square;

export Square square(double side)
{
    return (Square){ side };
}
```

```c
import std;
import shapes;

module shapes "shapes.rkc";

int main(void)
{
    Square s = square(1.5);

    printf("%v corners, side %v\n", CORNERS, s.side);
    return 0;
}
```

A module is a file. The compiler gets the root file only, which names the
others.

[docs/language.md](docs/language.md) describes the language,
[docs/library.md](docs/library.md) the library, [docs/style.md](docs/style.md)
the house style, and [showcase/](showcase) has programs that demonstrate the language.

**[Learning to Program with RinkaC](https://strawberry9.github.io/rinkac/)** is
a book that teaches programming with the language from the first program on.
The link is the whole book as a single page; its source is in [book/](book).

## Building and using it

It runs on x86-64 Linux and needs make and any C89 compiler, gcc by default.

    make -j4
    build/rinkac -o shapes showcase/shapes.rkc
    build/rinkac --run showcase/ledger/main.rkc
    make check                        # run the showcases and the book's programs, compare the output
    make PREFIX=$HOME/.local install
    build/rinkafmt program.rkc         # lay out a file in the house style
    build/rinkabind curses.h          # a C library's header as a module
    build/rinkaport -o new old/*.c    # a C program as RinkaC

    rinkac [options] program.rkc [object.o | code.s | library.a]...

| Option | Meaning |
|---|---|
| `-o FILE` | write the output to `FILE` instead of `a.out` |
| `--run` | compile, run and remove the program; what follows `program.rkc` are its arguments |
| `--check` | only report errors |
| `--max-errors N` | stop after N errors, and not after 20; 0 is all of them |
| `--files` | list the files of the program |
| `-c`, `-S` | stop after the object file, or the assembly code; `-o -` writes it to standard output |
| `--unittest` | make a program that runs the `unittest` blocks instead of `main`; with `--run`, run it |
| `--unittest-filter TEXT` | the same, only for those with `TEXT` in their names |
| `--no-assert` | let `assert(e)` do nothing |
| `--no-bounds` | do not check indexes |
| `-g` | put in what a debugger like `gdb` needs: lines, types and variables. Does not optimize, except with `-O` |
| `-O0` | do not optimize |
| `-w` | no warnings |
| `-lNAME`, `-LDIR` | link with `libNAME.a`, found in `DIR` |
| `-glibc` | link with the system's C library, using its `ld` |
| `--freestanding` | make a program that runs without an operating system; with `--entry NAME`, `--base ADDRESS` and `--binary` ([section 10](docs/language.md#10-without-an-operating-system)) |
| `--home DIR` | use `DIR/std` and `DIR/lib` as the standard library |

Programs are static binaries that need no other library. The compiler has its
own optimizer, assembler and linker. A program has in it what it uses, of its
own functions and of the library's, and no more: one that prints a line has
25 KB, or 34 KB if it does so with `printf`.

An editor that is told to treat `.rkc` files as C colours them well enough: in
Vim `autocmd BufNewFile,BufRead *.rkc setfiletype c`, in VS Code
`"files.associations": { "*.rkc": "c" }`.

## How it is made

The compiler is a fork of the `c89` compiler and library. It is written in C89,
so that any C compiler can build it. The library in `std/` is written in RinkaC.
The compiler reads those files for what they declare, and links what they
define from `build/lib/libstd.a`, which is compiled from the same files.

| File | Job |
|---|---|
| `src/main.c` | command line |
| `src/util.c` | memory, buffers, names, and messages |
| `src/lex.c` | tokens |
| `src/module.c` | files, modules, imports, and looking up names |
| `src/parse.c` | declarations, on demand; initializers, statements |
| `src/expr.c`, `src/type.c` | expressions and types |
| `src/flow.c` | variables that are read before they have a value, or after `free`; loops that cannot end |
| `src/blocks.c` | blocks of `malloc` that are one element too short |
| `src/wide.c`, `src/machine.c` | 128-bit integers, `asm` and atomic operations |
| `src/vector.c` | vectors: their operators as instructions of SSE2 |
| `src/conditions.c` | conditions that others before them have decided |
| `src/format.c` | the formats of `printf` and `scanf` |
| `src/library.c` | mistakes in calls of the library |
| `src/ir.c`, `src/opt.c`, `src/x86.c`, `src/gen.c` | optimizer and code generators |
| `src/debug.c` | what debuggers read |
| `src/as.c`, `src/ld.c`, `src/ar.c` | assembler, linker, archiver |
| `std/` | the standard library: C's in `stdc/`, the system's in `posix/`, RinkaC's own in `rinka/` |
| `fmt/` | `rinkafmt`, the formatter, written in RinkaC |
| `bind/` | `rinkabind`, which reads C headers, written in RinkaC |
| `port/` | `rinkaport`, which turns C source into RinkaC, written in RinkaC |
| `showcase/` | sample programs; `run_all.sh` compares what they print |
| `book/` | the book *Learning to Program with RinkaC*, for mdBook; `check.sh` runs its programs and compares what they print |

This repository is pushed without history. It has one commit, which is the
current state, and each push replaces it: the log shows nothing of what came
before. A clone can therefore not be updated with `git pull`; use `git fetch`
and `git reset --hard origin/main`, or clone again.

Last pushed: 2026-12-26 15:36 UTC
