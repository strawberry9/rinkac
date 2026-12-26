# A first program

This chapter writes five small programs. They print text, keep numbers in
variables, read what the user types, compute with it, and decide what to do.

## Printing a line

**Program 2.1** — `hello.rkc`

```c
// The first program: it prints a line of text.
import std;

int main(void)
{
    printf("Welcome to RinkaC!\n");
    return 0;
}
```

<!-- output: hello -->
```
Welcome to RinkaC!
```

Line by line:

- `// The first program ...` is a **comment**. From `//` to the end of the line
  the compiler reads nothing; the text is for people. A comment that goes over
  several lines stands between `/*` and `*/`.
- `import std;` makes the standard library known to this file. `printf` is a
  function of that library. Nearly every program begins with this line.
- `int main(void)` begins the **function** `main`. A program is made of
  functions, and it starts with the one that has this name. `int` says that
  `main` gives a whole number back to whoever started the program, and
  `(void)` that it takes nothing from them.
- The braces `{` and `}` hold the **body** of the function: the statements that
  it carries out, from top to bottom.
- `printf("Welcome to RinkaC!\n");` is a **statement**. It calls `printf` and
  hands it a **string**, the characters between the quotation marks. `printf`
  writes them to the screen. A statement ends with a semicolon.
- `\n` is not printed as a backslash and an `n`. The backslash is the **escape
  character**: together with the next one it stands for a character that
  cannot be typed as it is. `\n` is the end of a line.
- `return 0;` ends `main` and gives 0 back. By convention 0 means that all went
  well. `main` may leave this statement out; it then returns 0 by itself.

## Several lines, and other escapes

`printf` does not begin a new line unless it is told to, so one line can be
printed in pieces, and one call can print several lines.

**Program 2.2** — `lines.rkc`

```c
// One line from two calls, three lines from one, and some escapes.
import std;

int main(void)
{
    printf("Welcome ");
    printf("to RinkaC!\n");
    printf("One\nTwo\nThree\n");
    printf("A tab\tin a line, \"quotation marks\", and a backslash: \\\n");
    return 0;
}
```

<!-- output: lines -->
```
Welcome to RinkaC!
One
Two
Three
A tab	in a line, "quotation marks", and a backslash: \
```

| Escape | Stands for |
|---|---|
| `\n` | the end of the line |
| `\t` | a tab |
| `\"` | a quotation mark inside a string |
| `\\` | one backslash |
| `\0` | the character with the number 0, which ends every string (chapter 8) |

## Variables and input

A program that always prints the same is of little use. The next one asks for
two numbers and adds them.

**Program 2.3** — `sum.rkc`

```c
// Adds two whole numbers that the user types.
import std;

int main(void)
{
    int first = 0, second = 0;
    int sum;

    printf("Enter two whole numbers: ");
    scanf("%d %d", &first, &second);
    sum = first + second;
    printf("%d + %d = %d\n", first, second, sum);
    return 0;
}
```

If the user types `45 72` and presses Enter, the screen shows:

<!-- file: sum.in -->
```
45 72
```

<!-- output: sum -->
```
Enter two whole numbers: 45 + 72 = 117
```

(The book's check feeds the input from a file. On your screen, the numbers
that you type and the end of their line stand between the question and the
answer.)

`int first = 0, second = 0;` is a **declaration**. It makes two **variables**:
places in memory that have a name, a type and a value. The type `int` is a
whole number between about minus and plus two thousand million. Both start
with the value 0. `int sum;` makes a third one, which gets its value further
down.

A name consists of letters, digits and underscores, and does not begin with a
digit. Capitals count: `sum` and `Sum` are two names.

`scanf` is the opposite of `printf`: it reads. Its first argument, the
**format**, says what to expect. `%d` is a **conversion**: "a whole number in
decimal". The other arguments say where the numbers go. `&first` is the
address of the variable `first`: `scanf` needs to know where the variable is
to put something into it. Chapter 7 explains `&` fully.

`sum = first + second;` is an **assignment**. The right side is computed, and
the result becomes the value of the variable on the left. `=` does not mean
"is equal to"; read it as "gets".

In the last `printf`, each `%d` is replaced by the value of the next argument.

> **Slip.** A variable that is read before it has a value holds whatever was
> in its memory before. In C that is a quiet source of results that change
> from run to run. RinkaC follows each variable through the function and
> refuses the program:

**Program 2.4** — `novalue.rkc`

```c
import std;

int main(void)
{
    int total;

    printf("%d\n", total);
    return 0;
}
```

<!-- errors: novalue -->
```
novalue.rkc:7:20: error: 'total' may not have a value yet: give it one before, or where it is declared
    printf("%d\n", total);
                   ^
```

## %v: the value, whatever its type

`%d` is C's conversion for an `int`, and each type has its own: the chapters
to come meet `%ld`, `%f`, `%s`, `%c` and more. The compiler checks that the
conversion and the argument fit, so a wrong one is an error and not a wrong
number on the screen.

RinkaC adds one conversion that needs no such care. `%v` prints a value in the
way that suits its type:

**Program 2.5** — `values.rkc`

```c
// %v prints numbers, text and truth values alike.
import std;

int main(void)
{
    int year = 1989;
    double third = 1.0 / 3;

    printf("%v %v %v %v\n", year, third, "text", true);
    printf("%d %f %s\n", year, third, "text");
    return 0;
}
```

<!-- output: values -->
```
1989 0.3333333333333333 text true
1989 0.333333 text
```

The book uses `%v` where the plain value is wanted, and C's conversions where
they do more: a number of digits, a width, another base. Chapter 9 has all of
them.

## Arithmetic

| Operator | Meaning | Example | Result |
|---|---|---|---|
| `+` | sum | `7 + 2` | 9 |
| `-` | difference | `7 - 2` | 5 |
| `*` | product | `7 * 2` | 14 |
| `/` | quotient | `7 / 2` | 3 |
| `%` | remainder | `7 % 2` | 1 |

Two things are different from school. The quotient of two whole numbers is a
whole number: what is behind the point is cut off, so `7 / 2` is 3 and
`-7 / 2` is -3. And `%` gives what is left over: `7 % 2` is 1, because
7 = 3 · 2 + 1. A number is even exactly if its remainder by 2 is 0.

The order is that of school: `*`, `/` and `%` before `+` and `-`, from left
to right among equals, and parentheses first.

**Program 2.6** — `arithmetic.rkc`

```c
// The arithmetic operators, and the order in which they are applied.
import std;

int main(void)
{
    int minutes = 135;
    int hours = minutes / 60;
    int rest = minutes % 60;

    printf("%v minutes are %v h %v min\n", minutes, hours, rest);
    printf("2 + 3 * 4 = %v\n", 2 + 3 * 4);
    printf("(2 + 3) * 4 = %v\n", (2 + 3) * 4);
    printf("20 / 3 * 3 + 20 %% 3 = %v\n", 20 / 3 * 3 + 20 % 3);
    return 0;
}
```

<!-- output: arithmetic -->
```
135 minutes are 2 h 15 min
2 + 3 * 4 = 14
(2 + 3) * 4 = 20
20 / 3 * 3 + 20 % 3 = 20
```

To print a percent sign, `printf` wants `%%`, since a single one begins a
conversion.

> **Slip.** Dividing by zero has no result. The compiler reports a division by
> the constant 0. If the divisor becomes 0 only while the program runs, the
> program stops and says in which line: `a division by zero`.

## Decisions

A program becomes interesting when it can do one thing or another. The `if`
statement carries out its statement only if a **condition** is true.

| Operator | Meaning |
|---|---|
| `==` | is equal to |
| `!=` | is not equal to |
| `<`, `>` | is less than, is greater than |
| `<=`, `>=` | is less than or equal to, is greater than or equal to |

**Program 2.7** — `weather.rkc`

```c
// Says something about a temperature, in whole degrees Celsius.
import std;

int main(void)
{
    int degrees = 0;

    printf("Temperature: ");
    if (scanf("%d", &degrees) != 1)
    {
        printf("That is not a number.\n");
        return 1;
    }
    if (degrees <= 0)
        printf("It is freezing.\n");
    if (degrees > 0)
        printf("It is not freezing.\n");
    if (degrees >= 25)
        printf("A day for the beach.\n");
    if (degrees == 100)
        printf("Water boils.\n");
    if (degrees != 100)
        printf("%v degrees to go until water boils.\n", 100 - degrees);
    return 0;
}
```

<!-- file: weather.in -->
```
27
```

<!-- output: weather -->
```
Temperature: It is not freezing.
A day for the beach.
73 degrees to go until water boils.
```

The first `if` uses what `scanf` gives back: the number of values that it
could read. If the user types a word instead of a number, that is 0. The braces
make one statement of two, so that both belong to the `if`. `return 1;` ends
the program there, with a number that says that something went wrong.

Each of the other `if`s has one statement, which is indented under it. The
indentation is for the reader. The compiler reads it too, but only to check
that it says the same as the braces do.

> **Slip.** `=` assigns and `==` compares. Writing one for the other is the
> classic mistake of C: `if (degrees = 100)` puts 100 into the variable and
> then counts as true, because 100 is not 0. RinkaC asks:

**Program 2.8** — `assign.rkc`

```c
import std;

int main(void)
{
    int degrees = 20;

    if (degrees = 100)
        printf("Water boils.\n");
    return 0;
}
```

<!-- errors: assign -->
```
assign.rkc:7:17: error: '=' assigns: write '==' to compare, or another pair of parentheses to assign
    if (degrees = 100)
                ^
```

> **Good practice.** Check what `scanf` returns. Input comes from people and
> from files, and both can hold something else than the program expects.

## Summary

- A program starts in `main`. Statements are carried out in order and end in a
  semicolon.
- `import std;` brings in the library; `printf` writes and `scanf` reads.
- A variable has a name, a type and a value. It needs a value before it is
  read.
- `/` on whole numbers cuts off the fraction, and `%` is the remainder.
- `if` decides by a condition. `==` compares; `=` assigns.

## Exercises

1. What does `printf("a\nb\tc\\n");` print? Check your answer.
2. Write a program that prints a rectangle of 4 lines of 10 stars with one
   call of `printf`, and then with four.
3. Write a program that reads a number of seconds and prints it as hours,
   minutes and seconds: 3725 is `1 h 2 min 5 s`.
4. Write a program that reads two whole numbers and prints their sum,
   difference, product, quotient and remainder. What happens if the second
   number is 0?
5. Write a program that reads a whole number and says whether it is even or
   odd.
6. Write a program that reads three whole numbers and prints the largest.
7. In Program 2.7, type `warm` in place of a number. Then remove the check of
   `scanf` and try again. Why is the second program's answer worse?
