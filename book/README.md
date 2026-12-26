# Learning to Program with RinkaC

A book that teaches programming with RinkaC from the first program on. It
takes nothing for granted but the will to try the programs, and it has notes
for the reader who comes from C.

Read it at **https://strawberry9.github.io/rinkac/**: the whole book as a
single page, which can also be saved from the browser and read offline. It is
made on every push by `.github/workflows/book.yml`.

Or start with [`src/SUMMARY.md`](src/SUMMARY.md), the table of contents, and
read the chapters as plain Markdown. With
[mdBook](https://rust-lang.github.io/mdBook/), `mdbook serve` in this
directory shows the book in a browser, one page for each chapter, and
`mdbook build` followed by `python3 single_html.py` makes the single page as
`build/rinkac-book.html`.

The plan of the book, from a first program through control, functions,
arrays, pointers, text, structures and files to data structures, and its
method of teaching with complete programs that are shown with what they
print, follow the classic courses on C, above all Deitel's *C How to
Program*. The text, the programs and the exercises are its own.

## The examples are tested

Every complete program of the book exists twice: in the chapter that explains
it, and as a file under `examples/`, beside what it prints (`NAME.out`) or,
for a program that shows a mistake, what the compiler says about it
(`NAME.err`). `./check.sh` compiles and runs each one, compares the result,
confirms that the files and the chapters show the same text, and checks that
every program is laid out as `rinkafmt` would do it. `make check` runs it, so
a change to the language that would make the book wrong is noticed.

To change an example: edit the program in the chapter and in its file under
`examples/`, run `./check.sh --regenerate` to rewrite the results, put them
into the chapter, and run `./check.sh`.

## Licence

The book is under the same licence as the rest of the repository:
[`../LICENSE`](../LICENSE).
