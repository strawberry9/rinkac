# Preface

This book teaches programming with RinkaC. It starts with a program of one
line and ends with programs of several files, threads, and code that talks to
the processor directly. It expects no knowledge of programming. A reader who
knows C will go through the first chapters quickly; appendix C is the short way
in for them.

## How the book teaches

**Whole programs first.** Each subject is shown in a complete program that you
can compile and run, followed by what it prints, and then explained part by
part. Fragments are used only for small points. The programs are numbered
within their chapters, and each one is a file under `book/examples/` with the
name that its caption gives.

**Every program is tested.** The script `book/check.sh` compiles and runs each
program and compares what it prints with what the book shows. If the language
changes in a way that makes a page wrong, the check fails until the page is
corrected. What you read here is what the compiler does.

**Mistakes are part of the subject.** RinkaC is C with rules that catch the
slips that C lets through: a `=` where `==` was meant, a missing `break`, an
index past the end of an array, a number that loses its top half on the way
into a smaller type. Most chapters have notes of three kinds:

> **Slip.** A mistake that is easy to make, with the message that the compiler
> or the running program gives for it. These messages are tested like the
> programs.

> **Good practice.** A habit that makes programs easier to read or to change.

> **Coming from C.** What is different for a reader who has written C before.

**Exercises** end each chapter. The first ones check that the chapter was
understood, the later ones ask for programs of your own.

## Where the plan comes from

The order of the subjects is that of the classic courses in C, the best known
of which is Deitel's *C How to Program*: control flow, then functions, arrays,
pointers, text, input and output, structures, files, data structures, and the
rest of the language. The method of whole programs with their output is theirs
too. The text, the programs and the exercises here are this book's own, and
where RinkaC goes another way than C, as with modules, slices and `defer`, the
book follows RinkaC.

## What you need

A computer with x86-64 Linux, `make`, and any C compiler to build RinkaC
itself. Chapter 1 shows how.

## The other documents

The book teaches; it does not list everything. For that there are
[the language](https://github.com/strawberry9/rinkac/blob/main/docs/language.md),
[the library](https://github.com/strawberry9/rinkac/blob/main/docs/library.md)
and [the house style](https://github.com/strawberry9/rinkac/blob/main/docs/style.md),
and the programs in `showcase/`.
