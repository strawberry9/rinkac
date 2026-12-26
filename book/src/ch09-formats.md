# Formatted input and output

`printf` and `scanf` have been in every program so far. This chapter looks at
them closely: all the conversions, and what stands between the `%` and the
letter. The formats are those of C, with a few additions, and with one large
difference: the compiler reads them.

## A conversion, piece by piece

    %  flags  width  .precision  length  letter

Only the letter is needed. `%-8.3f` has the flag `-`, the width 8, the
precision 3 and the letter `f`.

## Whole numbers

| Conversion | Prints |
|---|---|
| `%d` | an `int`, in decimal |
| `%u` | the same bits as a number without a sign |
| `%x`, `%X`, `%o`, `%b` | the same, in hexadecimal, octal and binary |
| `%ld`, `%lu`, `%lx` | a `long`: the length `l` goes before the letter |
| `%c` | the character with that number |

**Program 9.1** — `integers.rkc`

```c
// Whole numbers in several bases, widths and dresses.
import std;

int main(void)
{
    int n = 2024;
    long far = 9460730472580800;      // a light year, in metres

    printf("[%d] [%8d] [%-8d] [%08d] [%+d]\n", n, n, n, n, n);
    printf("[%x] [%X] [%#x] [%o] [%b]\n", n, n, n, n, n);
    printf("[%ld] [%lx]\n", far, far);
    printf("[%c%c%c] [%5c]\n", 82, 'K', 67, '!');
    printf("[%*d] [%-*d]\n", 6, n, 6, n);
    return 0;
}
```

<!-- output: integers -->
```
[2024] [    2024] [2024    ] [00002024] [+2024]
[7e8] [7E8] [0x7e8] [3750] [11111101000]
[9460730472580800] [219c7bf72246c0]
[RKC] [    !]
[  2024] [2024  ]
```

| Flag | Effect |
|---|---|
| `-` | the value stands on the left of its width |
| `0` | zeros fill the width, and not spaces |
| `+` | a positive number gets its sign too |
| `#` | `0x` before a hexadecimal number |
| a space | a space where a positive number would have its sign |

The **width** is the least number of places; a value that needs more takes
more, so a column never cuts a number off. A `*` in place of the width takes
it from the argument list, as in the last line.

## Numbers with a fraction

| Conversion | Prints a `double` or `float` |
|---|---|
| `%f` | with six digits behind the point, or as many as the precision says |
| `%e` | with an exponent: `1.234560e+03` |
| `%g` | in whichever of the two is shorter, without zeros at the end |

**Program 9.2** — `floats.rkc`

```c
// Numbers with a fraction, by precision and by form.
import std;

int main(void)
{
    double pi = 3.14159265358979, avogadro = 6.02214076e23, tiny = 0.000012;

    printf("[%f] [%.2f] [%10.4f] [%.0f]\n", pi, pi, pi, pi);
    printf("[%e] [%.3e] [%g] [%g]\n", avogadro, avogadro, avogadro, tiny);
    printf("[%v] [%v] [%v] [%v]\n", pi, avogadro, tiny, 0.1 + 0.2);
    return 0;
}
```

<!-- output: floats -->
```
[3.141593] [3.14] [    3.1416] [3]
[6.022141e+23] [6.022e+23] [6.02214e+23] [1.2e-05]
[3.14159265358979] [6.02214076e23] [0.000012] [0.30000000000000004]
```

`%f` rounds to its precision. `%v` prints as many digits as it takes to read
exactly the same value back, and no more. That is why `0.1 + 0.2` shows its
true face in the last line: neither number has an exact binary form, and
their sum is the `double` next to 0.3.

## Text

`%s` prints a string. Its precision is the largest number of characters to
print, and its width works as for numbers. That makes tables:

**Program 9.3** — `table.rkc`

```c
// A table with columns of text and of numbers.
import std;

int main(void)
{
    const char *const names[] = { "Mercury", "Venus", "Earth", "Mars" };
    const double days[] = { 87.969, 224.701, 365.256, 686.98 };
    const int moons[] = { 0, 0, 1, 2 };

    printf("%-10s %10s %6s\n", "planet", "year/days", "moons");
    for (int i = 0; i < len(names); i++)
        printf("%-10s %10.1f %6d\n", names[i], days[i], moons[i]);
    printf("%.3s. is short for %s\n", names[0], names[0]);
    return 0;
}
```

<!-- output: table -->
```
planet      year/days  moons
Mercury          88.0      0
Venus           224.7      0
Earth           365.3      1
Mars            687.0      2
Mer. is short for Mercury
```

## The compiler reads the format

In C, the format is just a string, and `printf` believes it. If it says `%d`
and the argument is a `long` or a `double`, the program prints nonsense, or
crashes. In RinkaC the format of `printf`, `scanf` and their relatives has to
be a string literal, and the compiler checks every conversion against its
argument: too few, too many, or one of the wrong type or size are errors.

**Program 9.4** — `mismatch.rkc`

```c
import std;

int main(void)
{
    long population = 8100000000;
    double share = 0.178;

    printf("%d people, %d of them here\n", population, share);
    printf("%s\n");
    return 0;
}
```

<!-- errors: mismatch -->
```
mismatch.rkc:8:44: error: '%d' prints an 'int', but its argument is 'long': write '%ld'
    printf("%d people, %d of them here\n", population, share);
                                           ^
mismatch.rkc:8:56: error: '%d' needs an integer, but its argument is 'double'
    printf("%d people, %d of them here\n", population, share);
                                                       ^
mismatch.rkc:9:12: error: '%s' has no argument
    printf("%s\n");
           ^
```

`%v` needs none of this care, as it takes the value by its type. Use the
classic conversions when you want what they add: a precision, a base, a sign.

## Where the output goes

`printf` writes to the **standard output**, which is the screen unless the
user sends it elsewhere. Messages about what went wrong belong on the
**standard error**, so that they do not end up in a file of results:

```c
fprintf(stderr, "cannot read %s\n", name);
```

`snprintf(array, sizeof array, format, ...)` writes into an array of `char`,
and never more than it holds. `text_printf` of chapter 8 writes into a `Text`.

## Reading with scanf

`scanf` reads characters from the input and converts them as its format
says. A space in the format skips any spaces and line ends in the input, and
most conversions do that by themselves before they read. Every argument is an
address.

| Conversion | Reads | Into |
|---|---|---|
| `%d` | a whole number | an `int *` |
| `%ld` | a whole number | a `long *` |
| `%f` | a number with or without a fraction | a `float *` |
| `%lf` | the same | a `double *` |
| `%c` | one character, also a space | a `char *` |
| `%15s` | a word of at most 15 characters | a `char` array of 16 |
| `%15[a-z]` | characters from a set | the same |

The result of `scanf` is the number of values that it stored. Compare it with
the number that you asked for.

`sscanf` reads from a string instead. Reading a whole line with `fgets` and
taking it apart with `sscanf` is the sturdy way to handle input: a line that
does not fit is refused as a whole, and the next one starts clean.

**Program 9.5** — `scan.rkc`

```c
// Lines of a log, taken apart with sscanf.
import std;

int main(void)
{
    char line[100];
    double total = 0;

    while (fgets(line, sizeof line, stdin))
    {
        int year = 0, month = 0, day = 0;
        char what[16];
        double amount = 0;

        if (sscanf(line, "%d-%d-%d %15s %lf", &year, &month, &day, what, &amount) != 5)
        {
            fprintf(stderr, "not understood: %s", line);
            continue;
        }
        printf("%02d.%02d.%d %-8s %8.2f\n", day, month, year, what, amount);
        total += amount;
    }
    printf("%19s %8.2f\n", "total", total);
    return 0;
}
```

<!-- file: scan.in -->
```
2024-02-27 books 34.5
2024-03-01 coffee 3.2
yesterday tea 2
2024-03-04 train 61
```

<!-- output: scan -->
```
not understood: yesterday tea 2
27.02.2024 books       34.50
01.03.2024 coffee       3.20
04.03.2024 train       61.00
              total    98.70
```

The complaint about the third line stands first, though it was written
third. Output to a file is collected and written in large pieces, while the
standard error is written at once. On a screen, each line appears as it is
printed, and the complaint stands where it belongs.

`scanf` cannot read a `bool`, and it has no `%v`: for input, the program has
to say exactly what it expects.

## Summary

- A conversion is `%`, then flags, width, precision and length, then a
  letter.
- The width is a minimum; the precision is the digits behind the point, or
  the most characters of a string.
- The compiler checks each format against its arguments.
- `%v` prints any value by its type, and `%b` prints bits.
- `scanf` returns how many values it stored. `fgets` with `sscanf` is the
  safer pair.

## Exercises

1. What do these print? `printf("[%5d] [%-5d] [%05d]", 42, 42, 42);` and
   `printf("[%.1f] [%6.2f] [%e]", 2.75, 2.75, 2.75);`
2. Print the numbers from 0 to 20 in decimal, hexadecimal, octal and binary,
   in four neat columns.
3. Write a program that reads amounts and prints them in a column in which
   the points stand below each other, with a line and the total below.
4. Write a program that reads times as `hh:mm` and prints them as minutes
   since midnight, and refuses anything that is no time.
5. Print a table of the sines and cosines of the angles from 0 to 90 degrees
   in steps of 15, with four digits behind the point.
6. Write a function that returns how many characters a `long` needs when it
   is printed, using `snprintf`.
7. Change `%lf` in Program 9.5 to `%f` and read the message. Why is this
   mistake so dangerous in C?
