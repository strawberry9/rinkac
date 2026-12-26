# Close to the machine

C was made to write an operating system in, and it has stayed the language
for what sits directly on the hardware: kernels, drivers, the firmware of
small devices. RinkaC keeps all of that reach. This last chapter looks below
the surface of the language: how values lie in memory, how a program talks
to the processor directly, how it works with code written in C, and how it
runs with no operating system at all.

Much of this chapter is true for one kind of machine only, the x86-64
processor. That is the price of being close to the machine, and the reason
that everyday code stays away from it.

## How values lie in memory

The members of a structure lie in memory in the order in which they are
written. But a type wants its values at addresses that are multiples of its
**alignment**, which for the plain types is their size: an `int` at a
multiple of 4, a `double` at a multiple of 8. So the compiler leaves gaps
where needed, and the order of the members decides the size.

**Program 16.1** — `layout.rkc`

```c
// Where the members of a structure are.
import std;

typedef struct
{
    char kind;
    double value;
    char flag;
} Loose;

typedef struct
{
    double value;
    char kind;
    char flag;
} Tidy;

typedef packed struct
{
    char kind;
    double value;
    char flag;
} Packed;

int main(void)
{
    unsigned number = 0x11223344;
    const char *bytes = (const char *)&number;

    printf("Loose:  %2v bytes, value at %v, flag at %v\n", sizeof(Loose), offsetof(Loose, value),
           offsetof(Loose, flag));
    printf("Tidy:   %2v bytes, value at %v, flag at %v\n", sizeof(Tidy), offsetof(Tidy, value),
           offsetof(Tidy, flag));
    printf("Packed: %2v bytes, value at %v, flag at %v\n", sizeof(Packed), offsetof(Packed, value),
           offsetof(Packed, flag));
    printf("a double is aligned to %v, an int to %v, a Packed to %v\n", alignof(double), alignof(int),
           alignof(Packed));
    printf("%x lies in memory as %x %x %x %x\n", number, bytes[0], bytes[1], bytes[2], bytes[3]);
    return 0;
}
```

<!-- output: layout -->
```
Loose:  24 bytes, value at 8, flag at 16
Tidy:   16 bytes, value at 0, flag at 9
Packed: 10 bytes, value at 1, flag at 9
a double is aligned to 8, an int to 4, a Packed to 1
11223344 lies in memory as 44 33 22 11
```

- `offsetof(type, member)` is the distance of a member from the beginning.
- Ordering the members from the largest to the smallest closes the gaps:
  24 bytes become 16.
- `packed` forbids gaps altogether. That is for layouts that someone else
  has laid down, such as the header of a file format or of a network
  packet. A member may then lie at an address that its type would not
  choose, which this processor allows.
- `alignas(64)` before an object or a member asks for more alignment than
  the type has.
- The last line shows that the lowest byte of a number comes first in
  memory. This order is called **little-endian**. Network protocols use the
  other one, so programs that talk over a network turn their numbers around
  (`htonl`).

A pointer can be cast to another pointer type, as `bytes` is here. Looking
at the bytes of any object through a `char` pointer is always allowed. It
is the way to see what is really there.

## Talking to the processor

Some things have no expression in the language: an instruction of the
processor that no operator stands for, a register of the machine. `asm`
puts instructions straight into a function. After the text come the
registers that it uses: `%rax = a` loads a register before, `low = %rax`
stores one after.

**Program 16.2** — `processor.rkc`

```c
// Instructions that the language has no words for.
import std;

// The full product of two 64-bit numbers, which has 128 bits.
unsigned long product(unsigned long a, unsigned long b, unsigned long *high)
{
    unsigned long low;

    asm("mulq %rcx", %rax = a, %rcx = b, low = %rax, *high = %rdx);
    return low;
}

// The name that the maker of the processor has put into it.
void maker(char name[13])
{
    unsigned b, c, d;

    asm("cpuid", %eax = 0, b = %ebx, c = %ecx, d = %edx);
    memcpy(&name[0], &b, 4);
    memcpy(&name[4], &d, 4);
    memcpy(&name[8], &c, 4);
    name[12] = '\0';
}

int main(void)
{
    unsigned long high, low = product(1l << 40, 1l << 30, &high);
    char name[13];

    printf("2^40 * 2^30 = %v * 2^64 + %v\n", high, low);
    maker(name);
    printf("the maker's name in this processor has %v letters\n", strlen(name));
    return 0;
}
```

<!-- output: processor -->
```
2^40 * 2^30 = 64 * 2^64 + 0
the maker's name in this processor has 12 letters
```

The instruction `mulq` leaves the upper half of its result in the register
`%rdx`, which no C expression can reach. `cpuid` asks the processor about
itself; `name` is `GenuineIntel` or `AuthenticAMD` on most machines. The
program prints only its length, so that its output is the same on all of
them.

The compiler knows nothing about the instructions except what the list of
registers tells it. Whoever writes `asm` has left the checked ground.

## Four numbers at once

The processor has registers of 128 bits and instructions that treat one as
four `float`s, or sixteen bytes, and compute with all of them in one step.
A **vector** is the type for that: `vector float v[4]` is four numbers that
are one value. The operators work on each element.

**Program 16.3** — `vectors.rkc`

```c
// Computing with four numbers in one instruction.
import std;

typedef vector float Quad[4];
typedef vector char Bytes[16];

// The sum of the products of two arrays; n is a multiple of 4.
float dot(const float *a, const float *b, size_t n)
{
    Quad sum = { 0 };

    for (size_t i = 0; i < n; i += 4)
        sum = sum + *(const Quad *)&a[i] * *(const Quad *)&b[i];
    return sum[0] + sum[1] + sum[2] + sum[3];
}

// Where the character c is in the 16 bytes at p, or -1.
int find(const char *p, char c)
{
    return lowest_bit((unsigned)vector_signs(*(const Bytes *)p == c));
}

int main(void)
{
    float a[8] = { 1, 2, 3, 4, 5, 6, 7, 8 }, b[8] = { 8, 7, 6, 5, 4, 3, 2, 1 };
    Quad v = { -1.5f, 4.0f, 0.25f, 9.0f };

    v = vector_sqrt(vector_max(v, 0.0f)) * 2.0f;
    printf("the roots, doubled: %v %v %v %v\n", v[0], v[1], v[2], v[3]);
    printf("the sum of the products: %v\n", dot(a, b, len(a)));
    printf("'b' is at index %v\n", find("sixteen bytes long", 'b'));
    return 0;
}
```

<!-- output: vectors -->
```
the roots, doubled: 0.0 4.0 1.0 6.0
the sum of the products: 120.0
'b' is at index 8
```

- `v * 2.0f` doubles all four elements; a single number is taken for each
  of them.
- A comparison of two vectors gives a vector too, with all bits set where
  it is true. `vector_signs` makes an ordinary number of that, one bit for
  each element, and `lowest_bit` finds the first.
- `*(const Quad *)&a[i]` reads four `float`s of an array as one vector.

This is how the library's own `strcmp` and `strstr` look at sixteen
characters at a time. It is worth the effort in the innermost loops of a
program that handles much data, and nowhere else.

## Working with C

Half a century of libraries is written in C, and a RinkaC program can use
them. The two languages agree on how functions are called and how data is
laid out, so their compiled code can simply be linked together.

An item that is declared `extern` has the plain name that C knows it by.
`extern` without a body says that the function exists elsewhere; with a
body, it defines a function that C code can call.

**Program 16.4** — `extern.rkc`

```c
// Functions with C's names.
import std;

extern long labs(long n);             // exists elsewhere: C's labs

// C code can declare and call this as `long rinka_twice(long)`.
extern long rinka_twice(long n)
{
    return 2 * n;
}

int main(void)
{
    printf("%v\n", rinka_twice(labs(-21)));
    return 0;
}
```

<!-- output: extern -->
```
42
```

C code that is already compiled, and libraries, are given to the compiler
along with the program:

    rinkac -o viewer viewer.rkc decode.o -glibc -lz

`-glibc` uses the system's C library in place of RinkaC's own, which the
libraries of the system expect. In the other direction, `rinkac -c part.rkc`
makes an object file that a C compiler can link into its program.

Two tools do the tedious part:

- **`rinkabind`** reads the header files of a C library and writes a module
  with its functions, types and constants:
  `rinkabind zlib.h -o zlib.rkc`.
- **`rinkaport`** turns C source into RinkaC source, and lists what a
  person has to look at.

Three differences matter when C and RinkaC share data: `char` has no sign
in RinkaC and has one in C on this machine, RinkaC has no `long double`,
and a structure that holds a vector is passed differently. Appendix C has
the full list of what changes for code that comes from C.

## Without an operating system

An ordinary program rests on an operating system: it asks it for memory,
for files, for the screen. With `--freestanding` the compiler makes a
program that needs nothing to be there: a kernel, a boot stage, the
firmware of a device. The language works as before: there is no hidden
part of it that would have to be set up first. Of the library, everything
works that does not need a system: the functions for strings and memory,
`snprintf`, `qsort`, the mathematics. A function that does need one, such
as `printf` or `malloc`, is an error where it is used.

Such a program begins at the function `_start`. The one below is a complete
kernel for a PC: it writes onto the text screen by storing characters at
the address where the screen's memory is, and then halts the processor.

```c
import std;

export extern void _start(void)
{
    volatile unsigned short *screen = (volatile unsigned short *)0xb8000;
    char text[80];
    int n = snprintf(text, sizeof text, "%v bits", 8 * sizeof(void *));

    for (int i = 0; i < n; i++)
        screen[i] = 0x0700 | text[i];
    for (;;)
        asm("hlt");
}
```

    rinkac --freestanding --base 0x100000 -o kernel kernel.rkc

It cannot be run from the command line, since it is no program for Linux.
A boot loader has to put it into memory and jump to it.

- `0xb8000` is a number that is cast to a pointer. That is how a program
  reaches hardware that sits at a fixed address.
- `volatile` tells the compiler that every access to the screen counts,
  and that none may be left out or put together with another. Use it for
  memory behind which there is a device.
- The loop without an end is wanted here: there is nothing to return to.

The checks of this book still work in such a program. An index outside of
its array ends in an instruction that the kernel can catch.

## Where to go from here

You have seen the whole language. Three documents take over from here:

- `docs/language.md` describes the language exactly, section by section.
- `docs/library.md` lists every function of the library.
- `README.md` shows what the compiler and its tools can do.

And then: write programs. Take something that you want to exist, a tool
for your own work, a game, an interpreter for a small language, and build
it. Read the programs of others. No book replaces either.

## Summary

- The compiler leaves gaps between members for alignment. `sizeof`,
  `offsetof` and `alignof` show the layout; `packed` and `alignas` change it.
- `asm` puts processor instructions into a function.
- A vector is several numbers that are computed with at once.
- `extern` gives an item C's name, so that RinkaC and C can call each
  other; `rinkabind` makes modules of C headers.
- `--freestanding` makes programs that run without an operating system.

## Exercises

1. Predict `sizeof` for `struct { char a; int b; char c; short d; }`, then
   check. Reorder the members to make it as small as possible.
2. Write a function that tells whether the machine is little-endian, and
   one that turns the four bytes of an `unsigned` around.
3. Write a `packed` structure for the first 14 bytes of a BMP image file
   (two characters, a 32-bit size, two 16-bit numbers that are reserved and
   a 32-bit offset), and print these fields for a file.
4. With `asm` and the instruction `rdtsc`, which counts the processor's
   clock ticks into `%eax` and `%edx`, measure how many ticks a loop takes.
5. Write a function that adds two arrays of `float` into a third, four
   elements at a time, and deals with a length that is no multiple of 4.
6. Write `size_t count(const char *p, size_t n, char c)`, which counts how
   often a character occurs, sixteen bytes at a time. (`count_ones` counts
   the bits of what `vector_signs` returns.)
7. If you have a C compiler: write a function in C, compile it with
   `cc -c`, and call it from a RinkaC program.
