# More control

Chapter 3 had `if` and `while`, which are enough to write any program. This
chapter has the statements that say common things more directly: `for`,
`switch` and `do`, the two that leave a loop early, and the operators that
combine conditions.

## for

A counting loop has four parts, and with `while` they are spread over the
program. `for` puts three of them in one line:

```c
for (int i = 1; i <= 10; i++)
    statement
```

The first part runs once, before anything else. The second is the condition,
tested before each round. The third runs after each round. `i` is declared in
the loop itself and exists only there.

**Program 4.1** — `squares.rkc`

```c
// A table of squares and cubes, and a sum that skips every other number.
import std;

int main(void)
{
    int sum = 0;

    printf("%4s %6s %6s\n", "n", "n*n", "n*n*n");
    for (int n = 1; n <= 5; n++)
        printf("%4d %6d %6d\n", n, n * n, n * n * n);
    for (int n = 2; n <= 100; n += 2)
        sum += n;
    printf("The even numbers up to 100 add up to %v.\n", sum);
    return 0;
}
```

<!-- output: squares -->
```
   n    n*n  n*n*n
   1      1      1
   2      4      8
   3      9     27
   4     16     64
   5     25    125
The even numbers up to 100 add up to 2550.
```

A number between `%` and the letter is a **width**: `%4d` prints an `int` in
at least four places, filled with spaces on the left. That is how the columns
line up.

Any of the three parts can be left out. `for (;;)` has no condition at all and
runs until something inside ends it.

> **Slip.** Loops that count are the home of the **off-by-one** mistake.
> `for (int i = 0; i < 10; i++)` runs ten times, with 0 to 9;
> `i <= 10` would run eleven times. Decide what the first and the last value
> of the counter are, and check the condition against the last one.

> **Slip.** `for (int i = 0; i < n; i--)` counts the wrong way and ends only
> when the number wraps around, two thousand million rounds later. RinkaC
> reports a counter with a sign that the loop moves away from its end.

### Numbers with a fraction in a loop

The next program shows how savings grow at a fixed rate of interest.

**Program 4.2** — `savings.rkc`

```c
// What 1000.00 becomes at 5 % a year.
import std;

int main(void)
{
    double amount = 1000.0;
    const double RATE = 0.05;

    printf("%4s %10s\n", "year", "amount");
    for (int year = 1; year <= 10; year++)
    {
        amount += amount * RATE;
        if (year % 2 == 0)
            printf("%4d %10.2f\n", year, amount);
    }
    return 0;
}
```

<!-- output: savings -->
```
year     amount
   2    1102.50
   4    1215.51
   6    1340.10
   8    1477.46
  10    1628.89
```

`const` makes `RATE` a **constant**: a variable that keeps the value it
starts with. Assigning to it is an error. A name tells the reader what 0.05
is, and if the rate changes, it changes in one place. Constants are written
in capitals by custom.

`%10.2f` prints a `double` in ten places, two of them behind the point.

> **Slip.** A `double` holds about sixteen digits, in binary, and most
> decimal fractions have no exact binary form: 0.1 is stored as a number very
> near to it. Do not count with a `double`, and do not compare two of them
> with `==` after a computation. For money, professional programs count the
> cents in whole numbers.

## switch

A chain of `else if` that compares one value with one constant after another
is written more clearly as a `switch`. The value is computed once, and the
program goes on at the `case` that has it, or at `default` if none has.

**Program 4.3** — `letters.rkc`

```c
// Counts the kinds of characters in its input.
import std;

int main(void)
{
    int vowels = 0, digits = 0, spaces = 0, others = 0;
    int c;

    while ((c = getchar()) != EOF)
    {
        switch (c)
        {
        case 'a': case 'e': case 'i': case 'o': case 'u':
        case 'A': case 'E': case 'I': case 'O': case 'U':
            vowels++;
            break;
        case '0': case '1': case '2': case '3': case '4':
        case '5': case '6': case '7': case '8': case '9':
            digits++;
            break;
        case ' ':
        case '\n':
            spaces++;
            break;
        default:
            others++;
        }
    }
    printf("%v vowels, %v digits, %v spaces and line ends, %v others\n", vowels, digits, spaces, others);
    return 0;
}
```

<!-- file: letters.in -->
```
In 1989 the language C
became a standard.
```

<!-- output: letters -->
```
12 vowels, 4 digits, 8 spaces and line ends, 18 others
```

`getchar()` reads one character and returns it as an `int`. A character in
single quotes, `'a'`, is the number that the machine has for that character.
At the end of the input `getchar` returns `EOF`, a value that is no character,
which is why `c` is an `int`.

`while ((c = getchar()) != EOF)` assigns and compares in one line: the
character is read into `c`, and then the value of `c` is compared with `EOF`.
The inner parentheses are needed, and they are also how one tells RinkaC that
an assignment inside a condition is meant.

`break` leaves the `switch`. In C, a `case` without one simply goes on into
the next. Now and then that is wanted; much more often the `break` was
forgotten. RinkaC wants the rare case said aloud, with `fallthrough;`:

**Program 4.4** — `fall.rkc`

```c
import std;

int main(void)
{
    int day = 6;

    switch (day)
    {
    case 6:
        printf("Saturday\n");
    case 7:
        printf("Sunday\n");
        break;
    default:
        printf("a working day\n");
    }
    return 0;
}
```

<!-- errors: fall -->
```
fall.rkc:11:5: error: the case before this one goes on here: end it by 'break;', or by 'fallthrough;' if that is meant
    case 7:
    ^
```

Several labels in a row, as in `case 6: case 7:`, share their statements and
need nothing between them.

## do while

`while` tests before each round, `do` ... `while` after it. So the body of a
`do` runs at least once. That fits wherever something has to happen before
there is anything to test: ask, then check the answer; take a digit, then see
if any are left.

**Program 4.5** — `digits.rkc`

```c
// The digits of a number, counted and added up.
import std;

int main(void)
{
    long number = 9081726354, rest = number;
    int count = 0, sum = 0;

    do
    {
        sum += (int)(rest % 10);
        rest /= 10;
        count++;
    } while (rest != 0);
    printf("%v has %v digits, which add up to %v\n", number, count, sum);
    return 0;
}
```

<!-- output: digits -->
```
9081726354 has 10 digits, which add up to 45
```

With `while`, the number 0 would have no digits. With `do` it has one, as it
should.

`rest % 10` is a `long`, because `rest` is one, and `sum` is an `int`. A
`long` does not go into an `int` by itself, as its upper half would be lost.
The compiler would in fact accept this one without the cast, since it can see
that a remainder by 10 always fits; the cast says so to the reader too.

## break and continue

`break` leaves the nearest loop or `switch` at once. `continue` skips the rest
of this round and goes on with the next.

**Program 4.6** — `primes.rkc`

```c
// The prime numbers below 60: loops inside loops.
import std;

int main(void)
{
    for (int n = 2; n < 60; n++)
    {
        bool prime = true;

        if (n > 2 && n % 2 == 0)
            continue;                 // even: no need to try
        for (int d = 3; d * d <= n; d += 2)
        {
            if (n % d == 0)
            {
                prime = false;
                break;                // one divisor is enough
            }
        }
        if (prime)
            printf("%v ", n);
    }
    printf("\n");
    return 0;
}
```

<!-- output: primes -->
```
2 3 5 7 11 13 17 19 23 29 31 37 41 43 47 53 59 
```

`bool` is the type of truth values. It has two, `true` and `false`. A
condition can be any expression: 0 counts as false, and everything else as
true.

## Combining conditions

| Operator | Meaning | True if |
|---|---|---|
| `a && b` | and | both are true |
| `a \|\| b` | or | at least one is true |
| `!a` | not | `a` is false |

`&&` and `||` evaluate their left side first, and the right side only if it
is still needed. `count != 0 && total / count > 10` is safe: if `count` is 0,
the division never happens.

**Program 4.7** — `leap.rkc`

```c
// A year is a leap year if 4 divides it, but not 100, unless 400 does.
import std;

int main(void)
{
    for (int year = 1896; year <= 2004; year += 4)
    {
        bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);

        if (!leap)
            printf("%v is no leap year\n", year);
        else if (year % 100 == 0)
            printf("%v is a leap year, by the rule of 400\n", year);
    }
    return 0;
}
```

<!-- output: leap -->
```
1900 is no leap year
2000 is a leap year, by the rule of 400
```

`&&` binds more tightly than `||`, as `*` does than `+`. Few people remember
that reliably, so RinkaC wants parentheses where the two meet, as in the
program above.

> **Slip.** Mathematics writes 0 < x < 5. As an expression of C that
> compares `0 < x` first, which gives 0 or 1, and then compares that with 5:
> always true. Likewise `x == 1 || 2` does not ask whether x is 1 or 2; the
> `2` alone counts as true. RinkaC refuses both:

**Program 4.8** — `range.rkc`

```c
import std;

int main(void)
{
    int x = 7;

    if (0 < x < 5)
        printf("a small number\n");
    if (x == 1 || 2)
        printf("one or two\n");
    return 0;
}
```

<!-- errors: range -->
```
range.rkc:7:15: error: this compares the result of '<', which is 0 or 1: write '&&' between two comparisons, or parentheses
    if (0 < x < 5)
              ^
range.rkc:9:19: error: 2 as an operand of '||' is always true: is a comparison missing?
    if (x == 1 || 2)
                  ^
```

## Summary

- `for` holds the start, the condition and the step of a counting loop in one
  line.
- `switch` picks a `case` by a value. Each case ends with `break`, or says
  `fallthrough;`.
- `do` ... `while` tests after the round, so there is at least one.
- `break` leaves a loop, `continue` goes on with its next round.
- `&&`, `||` and `!` combine conditions, and evaluate no more than they need.

With these and chapter 3, all the control statements of the language are on
the table. Every program is some arrangement of them: in sequence, or one
inside another.

## Exercises

1. How many times does each of these loops run?
   `for (int i = 0; i < 8; i++)`, `for (int i = 1; i <= 8; i += 3)`,
   `for (int i = 10; i > 0; i -= 2)`.
2. Write a program that prints the multiplication table from 1 × 1 to
   10 × 10 in neat columns.
3. Write a program that prints a triangle of stars: one in the first line,
   two in the second, up to a number of lines that the user enters.
4. Change Program 4.2 so that it prints how many years it takes for the
   amount to double at 3, 5 and 7 per cent.
5. Write a program that reads a month and a year and prints the number of
   days of that month, with a `switch`. Use the rule of Program 4.7.
6. Rewrite Program 4.6 without `break` and `continue`. Which version is
   easier to follow?
7. The numbers 3, 4 and 5 can be the sides of a right triangle, because
   3 · 3 + 4 · 4 = 5 · 5. Write a program that finds all such triples of
   whole numbers with sides up to 30.
8. Write a program that reads its input and prints how many lines, words and
   characters it has. A word is what stands between spaces and ends of lines.
