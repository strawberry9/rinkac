# The house style

`rinkafmt` lays out RinkaC source in one style, that of the code in `std/` and in
these documents. It is close to `cobfmt`, CobaltC's formatter, and like it a
program in its own language: its source is in `fmt/`.

    build/rinkafmt program.rkc             # rewrite a file
    build/rinkafmt src/                   # all .rkc files in a directory
    build/rinkafmt --check src/           # list what would change
    build/rinkafmt --diff program.rkc      # show it
    build/rinkafmt - <program.rkc          # from standard input to output

`--backup` keeps the previous text of each file as `NAME.rkc.format.bak`,
`--stdout` writes the result of one file to standard output, and `-q` prints
only errors. The exit status is 0 when all is done, 1 if `--check` or `--diff`
found something, 2 for a file that cannot be read, written or understood, and 3
for an error in `rinkafmt` itself.

It only changes white space. Before it writes a file, it makes sure that the
tokens and the comments are the same as before. A file with unbalanced brackets
or a missing `;` is reported and left alone. That is all it looks for:
`rinkac --check` finds the other errors.

Some of those errors are in the layout itself (language.md, section 5.5), and a
new layout must not hide them:

- A statement that looks like a part of the `if` or the loop before it, and is
  none, is reported like a missing `;`, and the file is left alone.
- The signs in `x =- 1` and in a list like `{ 1.0, 2.5 -3.5 }` keep their
  spaces as they were written, so that the compiler still asks what is meant.

## Braces

```c
import std;

typedef struct { double x, y; } Point;

typedef struct Shape Shape;
struct Shape
{
    Point center;                     // in the middle
    Shape *next;
};

int count(const Shape *s, double left)
{
    int n = 0;

    for (; s; s = s->next)
    {
        if (s->center.x < left) { continue; }
        n++;
    }
    return n;
}

void main(void)
{
    const int numbers[] = {
        1, 2, 3
    };
    int k = 3;

    do
    {
        k--;
    } while (numbers[k] > 1);
    switch (k)
    {
    case 0:
        printf("%v\n", count(NULL, 0));
        break;
    default:
        printf("none\n");
    }
}
```

- The body of a function has its braces on lines of their own, however short.
- So has every other block, structure or enumeration that takes more than one
  line. One that is on a single line stays there.
- `else` begins a line after such a brace. `while` follows the brace of its
  `do`.
- `unittest` blocks are laid out like functions, and what follows `defer` like
  any other statement: `defer free(p);`.
- The braces of an initializer stay where they are.
- Each statement has its own line, except in a block on one line and after a
  label on the same line, as in `case 1: n = 2; break;`.

## Lines

- Each level is indented by four spaces, whether or not it has braces. Labels
  are one level less deep than the statements around them.
- No other line breaks are added or removed, so long lines are not broken.
- A line that continues a statement stays below what it was below, or keeps its
  distance from the beginning of the statement.
- There is at most one blank line between two others, and none next to the
  braces of a block.
- Comments behind code keep their column if they can. Those on successive lines
  that share a column move together.

## Spaces

- One space goes around operators with two operands and after a comma, none
  after operators with one operand: `a = -b * c[i++]`.
- `*` belongs to the name in a declaration: `const char *text`, `Node *f(void)`.
- One space comes after `if`, `for`, `while`, `switch` and `return`, none
  between a function and its arguments, nor after a conversion: `(int)x`.
- The colon of a bit-field has a space on both sides, that of a label only
  behind it.
- Inside of braces on one line there are spaces: `{ 1, 2 }`.

Where only the compiler can tell what is meant, such as in `(a) - b`, which
could convert `-b` to a type `a`, the space stays as it is.
