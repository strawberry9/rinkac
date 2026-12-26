# Introduction

A computer does what its programs tell it to do, one small step after another:
add these two numbers, compare that one with zero, go on at another place if it
is. A **program** is a list of such steps. This book is about writing them.

## From text to a running program

The processor understands only its own instructions, which are numbers.
Nobody wants to write those, so programs are written as text in a
**programming language**, and another program, the **compiler**, translates
the text into instructions.

RinkaC is such a language. A program in it goes through these stations:

1. You write the program with any text editor and save it in a file whose name
   ends in `.rkc`. That text is the **source**.
2. The compiler, `rinkac`, reads the source. If it breaks a rule of the
   language, the compiler says where and why, and stops.
3. Otherwise the compiler translates it, and puts it together with the parts of
   the **standard library** that it uses: functions that others have written
   already, for printing, for mathematics, for text and files.
4. The result is a file that the operating system can run.

Many languages have more stations: a preprocessor before the compiler, a
separate linker behind it, a runtime system beside the program. RinkaC has one
tool for all of it, and what comes out is a single file that needs nothing
else on the machine.

## What RinkaC is

RinkaC is the language C, in its classic form of 1989, with a few later
additions and with one large difference: where C lets a likely mistake pass,
RinkaC reports it. C has been in use for fifty years, for operating systems,
databases, compilers, the software in cars and telephones. It is small, it is
fast, and it lets the programmer reach everything the machine has. It is also
famous for the ways in which a program can go wrong quietly.

RinkaC keeps the first part and works on the second. Its design follows four
principles:

- Have a small conceptual surface area, and be small enough to understand
  deeply.
- Catch slips with rules, but leave the programmer in control.
- Someone familiar with C can become immediately productive.
- Be usable on x86-64 Linux, or without an operating system, for any project
  where a C-like language could be used.

For a learner, the second one matters most. When the compiler refuses a
program, it says what is wrong, where, and how to fix it, or how to say that
you meant it. Much of what a C programmer learns from long evenings with a
debugger, you will learn from these messages.

## Getting the compiler

RinkaC is built from its source. You need x86-64 Linux, `make`, `git`, and a C
compiler such as `gcc`:

    git clone https://github.com/strawberry9/rinkac
    cd rinkac
    make -j4

After a minute there is a directory `build/` with four programs in it:

| Program | What it does |
|---|---|
| `build/rinkac` | the compiler |
| `build/rinkafmt` | lays out source in the house style |
| `build/rinkabind` | makes a C library usable from RinkaC |
| `build/rinkaport` | turns C source into RinkaC |

`make PREFIX=$HOME/.local install` puts them where your shell finds them. The
book writes `rinkac` from here on; without the installation, write
`build/rinkac`.

## Trying it

Type this program into a file `first.rkc`. Chapter 2 explains each line; for
now it only has to arrive in the file as it stands here.

**Program 1.1** — `first.rkc`

```c
import std;

int main(void)
{
    printf("The compiler works.\n");
    return 0;
}
```

There are two ways to go on. The first makes a program and then runs it:

    rinkac -o first first.rkc
    ./first

The second does both at once, and leaves no file behind. It is handy while a
program is being written:

    rinkac --run first.rkc

Either way this appears:

<!-- output: first -->
```
The compiler works.
```

If the compiler prints something else, it is telling you where the text in
your file differs from the text above. Read the message: it names the line and
the column, and shows the line with a mark under the place.

> **Good practice.** Run `rinkafmt first.rkc` on your programs. It changes
> only spaces and line breaks, and gives every program the same shape: the one
> that the programs in this book have. A program that is laid out as it is
> meant is much easier to find mistakes in.

## How the book goes on

Part I is about programs of a single function: printing and reading, numbers,
decisions, loops. Part II has the building blocks of every larger program:
functions, arrays, pointers, text, structures. Part III puts them to work on
files and data structures, splits programs into modules, and ends close to the
machine: with threads, with instructions of the processor, and with programs
that run without an operating system.

## Exercises

1. Build the compiler and run Program 1.1 in both ways.
2. Change the text between the quotation marks and run the program again.
3. Remove the `;` at the end of the line with `printf`, and read what the
   compiler says. Then put it back.
4. Run `rinkac --help`. Which option only checks a program for errors, without
   making anything?
