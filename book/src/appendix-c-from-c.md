# Appendix C: Coming from C

This appendix is for the reader who knows C. It collects, in one place, what
is different in RinkaC, with the chapter that explains each point. The exact
account is `docs/language.md`; its section 7.2 is about moving C code over,
which the tool `rinkaport` does for the most part.

RinkaC is C89 with modules and a selection of features from C99 and C11.
Most C code reads the same in both. Types, declarations, statements,
operators, structures, pointers and formats are C's, and the library
`std::stdc` is C's library up to C11.

## What is not there

| C | RinkaC | Chapter |
|---|---|---|
| `#include` | `import std;`, or `import` of a module of the program | 13 |
| `#define` for constants | `const` objects, which are constant expressions, and `enum` | 13 |
| `#define` for code | functions | 13 |
| `#if`, `#ifdef` | `if` on a constant; another file for the module | 13 |
| header files, prototypes | nothing: the order of a file is free, and `export` marks what others see | 5, 13 |
| `long double` | `double` | |
| `inline`, `register` | nothing | |
| octal `017` | `0o17` | B |
| `while (...) ;` | `while (...) {}` | 3 |

## What is new

| Feature | In short | Chapter |
|---|---|---|
| modules | a file is a module; `module`, `import`, `export`, paths `a::b` | 13 |
| `%v` | prints a value by its type | 2, 9 |
| checked formats | the compiler compares each conversion with its argument | 9 |
| `len(a)` | the number of elements of an array or slice | 6 |
| checked arrays | an index outside of an array stops the program and says where | 6 |
| slices | `T[]`: a pointer with a length; `a[from..to]` | 6, 8 |
| `defer` | a statement that runs when the block is left | 11 |
| `fallthrough;` | says that a `case` is meant to go on | 4 |
| `unittest` | tests beside the code, run with `--unittest` | 5 |
| checked enumerations | a named `enum` is a type of its own; `switch` covers all values | 10 |
| `Format`, `here()` | own functions with checked formats, and the place of a call | 14 |
| `Text`, `Map`, `Arena` | text that grows, a dictionary, memory that is freed at once | 8, 12 |
| vectors | `vector float v[4]` | 16 |
| `asm(...)` with named registers | | 16 |

From C99 and C11, RinkaC has `//` comments, declarations anywhere and in
`for`, `bool`, designated initializers, compound literals, flexible array
members, `long long` (which is `long`), `restrict`, `static_assert`,
`alignas` and `alignof`, `noreturn`, anonymous structures and unions,
`thread_local` and the atomic operations. It has no variable-length arrays,
no `_Complex`, no `_Generic` and no `_Atomic` types.

## What means something else

A C name never does something else than in C, with these exceptions, which
come from decisions about the types:

| | C (gcc, x86-64) | RinkaC |
|---|---|---|
| `char` | has a sign: -128 to 127 | has none: 0 to 255 |
| `-1 < 1u` | false: -1 is converted to unsigned | true: the values are compared |
| overflow of a signed number | undefined | wraps around |
| order of evaluation of operands and arguments | unspecified | left to right |
| a variable without a value | holds anything | an error where it may be read |
| a conversion that can lose something, `int n = strlen(s);` | silent | an error without a cast |

Check a C program for the first two before moving it:
`gcc -funsigned-char` and `gcc -Wsign-compare`.

## What is an error

The slips of the chapters, in one list. Each is correct C that is rarely
meant, and each has a short way to say that it is meant.

| Slip | Meant after all | Chapter |
|---|---|---|
| `if (x = 3)` | `if ((x = 3))` | 2 |
| `if (x);` | `{}` | 3 |
| indentation that says something else than the braces | braces | 3 |
| `else` after two `if`s without braces | braces | 3 |
| a `case` that runs into the next | `fallthrough;` | 4 |
| a function with a result that can reach its end | `return` | 5 |
| a loop that cannot end | `for (;;)` | 3 |
| `0 < x < 5`, `x == 1 \|\| 2` | the full comparisons | 4, A |
| `x & 1 == 0`, `a \|\| b && c` | parentheses | 10, A |
| `sum / count` of integers for a `double` | a cast | 3 |
| `s == "abc"` | `strcmp` | 8 |
| `char *p = "abc";` | `const char *` | 8 |
| `scanf("%s", word)` | the width: `"%15s"` | 8 |
| `printf("%d", a_long)` | `%ld`, or `%v` | 9 |
| use after `free` | | 12 |
| the address of a local variable as a result | | 7 |
| `sizeof p` for the block that `p` points to | `sizeof *p` | 7 |
| `fopen(name, "rw")` | `"r+"` | 11 |

There are more; section 5.5 of `docs/language.md` has them all.

## What happens when a program fails

| Event | C | RinkaC |
|---|---|---|
| an index outside of an array | anything | a message with the file, the line and the index, then the program ends |
| a null pointer, a division by zero | `Segmentation fault`, `Floating point exception` | the same, with the line where it happened |
| the stack is full | `Segmentation fault` | a message that says so, and where |
| a block freed twice | anything | a message, then the program ends |

`--no-bounds` leaves the check of indices out, for the program that has
proved itself and needs the last bit of speed. A pointer is never checked:
`p[i]` is C's.

## The command line

| | |
|---|---|
| `rinkac -o prog prog.rkc` | compile and link |
| `rinkac --run prog.rkc args` | compile and run, without leaving a file |
| `rinkac --check prog.rkc` | only report the errors |
| `rinkac --unittest --run prog.rkc` | run the tests |
| `rinkac -O0` | do not optimize |
| `rinkac -c part.rkc` | make an object file, to link with C |
| `rinkac -glibc ... -lz` | use the system's C library, and others |
| `rinkac --freestanding` | for a program without an operating system |
| `rinkafmt file.rkc` | lay the file out in the standard style |
| `rinkabind lib.h -o lib.rkc` | make a module of a C header |
| `rinkaport -o prog.rkc prog.c` | turn C into RinkaC |
