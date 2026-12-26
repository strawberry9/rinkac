# Decisions and loops

Every program, however large, is built from three ways of putting statements
together: one after the other, one or the other, and one again and again. The
first needs no word. This chapter has the words for the other two: `if` with
`else`, and `while`.

## Before the program: the algorithm

A program carries out an **algorithm**: actions, and the order in which they
happen. It pays to write the algorithm down in ordinary words before the first
line of the program, as in this plan for an average:

    set the total to zero
    for each of the five readings
        read it and add it to the total
    divide the total by five and print the result

Such a text is called **pseudocode**. It has no rules. Its job is to get the
thinking done while nothing has to compile yet.

## if and else

`if` alone does something or leaves it. With `else` it does one thing or
another:

```c
if (points >= 50)
    printf("passed\n");
else
    printf("failed\n");
```

An `else` can hold the next `if`, which gives a chain that picks one case of
many. The conditions are tried from the top, and the first true one wins.

**Program 3.1** — `ticket.rkc`

```c
// The price of a ticket depends on the age of the visitor.
import std;

int main(void)
{
    int age = 0, price;

    printf("Age: ");
    if (scanf("%d", &age) != 1 || age < 0)
    {
        printf("That is not an age.\n");
        return 1;
    }
    if (age < 6)
        price = 0;
    else if (age < 18)
        price = 5;
    else if (age < 65)
        price = 12;
    else
        price = 8;
    printf("A ticket for the age of %v costs %v.\n", age, price);
    return 0;
}
```

<!-- file: ticket.in -->
```
17
```

<!-- output: ticket -->
```
Age: A ticket for the age of 17 costs 5.
```

`price` has no value where it is declared, and that is fine here: every way
through the chain gives it one before `printf` reads it. Take the last `else`
away, and the compiler reports that `price` may not have a value yet.

`||` in the first condition means "or": the input is refused if it is no
number, or if it is negative. Chapter 4 has more on this.

Where an `if` only chooses between two values, the **conditional operator**
says it in one expression. `a ? b : c` is `b` if `a` is true, and else `c`:

```c
printf("%v\n", points >= 50 ? "passed" : "failed");
```

## Blocks, and what belongs to an if

An `if` governs exactly one statement. Braces make one statement, a **block**,
out of several:

```c
if (points >= 50)
{
    printf("passed\n");
    passed = passed + 1;
}
```

Without the braces, only the first line would belong to the `if`, whatever
the indentation suggests. This is such a common accident that RinkaC reads the
indentation and compares:

**Program 3.2** — `indent.rkc`

```c
import std;

int main(void)
{
    int points = 40, passed = 0;

    if (points >= 50)
        printf("passed\n");
        passed = passed + 1;
    printf("%v\n", passed);
    return 0;
}
```

<!-- errors: indent -->
```
indent.rkc:9:9: error: this looks like a part of the 'if' before it, and is none: without braces, one statement belongs to the 'if'
    passed = passed + 1;
    ^
```

> **Slip.** A semicolon directly after the condition is a whole statement, an
> empty one, and it becomes all that the `if` governs. The block below it then
> always runs. `if (points >= 50);` is an error in RinkaC; an `if` that is
> really meant to do nothing gets `{}`.

> **Slip.** `if (a) if (b) x(); else y();` — to which `if` does the `else`
> belong? The language says: to the nearest. The reader may think otherwise,
> so RinkaC wants braces wherever an `else` follows two `if`s.

## while

`while` repeats its statement as long as its condition is true. The condition
is tested before each round, so the statement may run no times at all.

The first use of a loop is counting. The plan from the beginning of the
chapter becomes this program:

**Program 3.3** — `average.rkc`

```c
// The average of five readings: a loop that counts.
import std;

int main(void)
{
    int count = 0, total = 0;

    while (count < 5)
    {
        int reading = 0;

        if (scanf("%d", &reading) != 1)
        {
            printf("A reading is missing.\n");
            return 1;
        }
        total = total + reading;
        count = count + 1;
    }
    printf("total %v, average %.2f\n", total, (double)total / count);
    return 0;
}
```

<!-- file: average.in -->
```
18 21 19 24 22
```

<!-- output: average -->
```
total 104, average 20.80
```

A counting loop has four parts: a variable that counts (`count`), its first
value (0), the condition that looks at it (`count < 5`), and the statement
that moves it on (`count = count + 1`). Forget the last, and the loop never
ends.

`reading` is declared inside the block of the loop. A variable lives from its
declaration to the end of its block, and is best declared where it is needed.

### Whole numbers and numbers with a fraction

The average of whole numbers is seldom whole. The type for numbers with a
fraction is `double`. `(double)total` is a **cast**: it gives the value of
`total` as a `double`. When one side of `/` is a `double`, the other one is
converted too, and the division keeps its fraction. `%.2f` prints a `double`
with two digits behind the point.

What happens without the cast? Both sides are `int`, the fraction is cut off,
and only then would the result become a `double`: 20.00 instead of 20.80. C
does that without a word. RinkaC asks which was meant:

**Program 3.4** — `mean.rkc`

```c
import std;

int main(void)
{
    int total = 104, count = 5;
    double average = total / count;

    printf("%.2f\n", average);
    return 0;
}
```

<!-- errors: mean -->
```
mean.rkc:6:28: error: this divides integers, so there is no fraction in what becomes a 'double': write '(double)' before an operand, or before the division if that is meant
    double average = total / count;
                           ^
```

The other direction loses something, the fraction, so it never happens by
itself: `int whole = average;` is an error, and `int whole = (int)average;`
says that cutting off is meant.

### As many values as there are

Often nobody knows ahead how many values will come. Then the loop goes on
until the input ends. `scanf` gives back 1 for each number that it could read,
and something else at the end:

**Program 3.5** — `total.rkc`

```c
// Adds up all the numbers that it is given.
import std;

int main(void)
{
    double total = 0, value = 0;
    int count = 0;

    while (scanf("%lf", &value) == 1)
    {
        total += value;
        count++;
    }
    if (count == 0)
        printf("There were no numbers.\n");
    else
        printf("%v numbers, total %v, average %v\n", count, total, total / count);
    return 0;
}
```

<!-- file: total.in -->
```
2.5 4
10.25
0.75
```

<!-- output: total -->
```
4 numbers, total 17.5, average 4.375
```

`scanf` reads a `double` with `%lf`. At the keyboard, Ctrl-D on a line of its
own ends the input.

An older way to end a list is a **sentinel**: a value that cannot be a real
one, such as -1 for an age, typed after the last. It works, but someone will
one day have a real value that looks like the sentinel.

The `if` before the division matters. With no numbers at all, `total / count`
would divide by zero.

> **Slip.** A loop whose condition can never change runs for ever. If the
> condition reads only local variables, and nothing in the loop changes any of
> them, RinkaC says so:

**Program 3.6** — `forever.rkc`

```c
import std;

int main(void)
{
    int count = 0, total = 0;

    while (count < 5)
    {
        total = total + count;
    }
    printf("%v\n", total);
    return 0;
}
```

<!-- errors: forever -->
```
forever.rkc:7:5: error: this loop does not end once its condition is true: nothing in it changes 'count'
    while (count < 5)
    ^
```

## Shorter ways to change a variable

Program 3.5 used two shorthands. `total += value` means
`total = total + value`, and there is one such operator for each of the
arithmetic ones: `+=`, `-=`, `*=`, `/=`, `%=`.

Adding and subtracting 1 is so common that it has operators of its own, `++`
and `--`. They stand before or behind the variable. As a statement of its own,
`count++;` and `++count;` do the same. Inside an expression they differ:
`++count` adds first and then gives the new value, `count++` gives the old
value and adds afterwards.

**Program 3.7** — `increments.rkc`

```c
// The assignment operators, and ++ before and behind.
import std;

int main(void)
{
    int n = 10, before, behind;

    n += 5;
    printf("n += 5 gives %v\n", n);
    n *= 2;
    printf("n *= 2 gives %v\n", n);
    n %= 7;
    printf("n %%= 7 gives %v\n", n);
    before = ++n;
    printf("++n is %v, and n is %v\n", before, n);
    behind = n++;
    printf("n++ is %v, and n is %v\n", behind, n);
    return 0;
}
```

<!-- output: increments -->
```
n += 5 gives 15
n *= 2 gives 30
n %= 7 gives 2
++n is 3, and n is 3
n++ is 3, and n is 4
```

> **Good practice.** Use `++` and `--` in statements of their own, or where
> the meaning is plain, as in `a[i++] = x`. An expression that changes a
> variable and reads it elsewhere is hard to read, even though RinkaC, unlike
> C, defines what it does: operands are evaluated from left to right.

## Loops and decisions together

Control statements can stand inside each other to any depth. The next program
has an `if` with `else` inside a `while`. It follows a famous rule: if the
number is even, halve it; if it is odd, triple it and add one. Nobody has yet
found a starting number for which this does not arrive at 1, and nobody knows
why.

**Program 3.8** — `hailstone.rkc`

```c
// How long does it take from a starting number down to 1?
import std;

int main(void)
{
    long n = 27, highest = 27;
    int steps = 0;

    while (n != 1)
    {
        if (n % 2 == 0)
            n /= 2;
        else
            n = 3 * n + 1;
        if (n > highest)
            highest = n;
        steps++;
    }
    printf("27 arrives at 1 after %v steps, by way of %v\n", steps, highest);
    return 0;
}
```

<!-- output: hailstone -->
```
27 arrives at 1 after 111 steps, by way of 9232
```

`long` is a whole number with room for nineteen digits, where an `int` has
room for nine. The numbers of this rule climb high before they fall, so the
program takes the larger type.

## Summary

- `if` chooses, `else` gives the other case, and a chain of `else if` picks
  one of many.
- An `if` or a loop governs one statement. Braces make one of several, and the
  indentation has to agree with them.
- `while` repeats while its condition holds. Something in the loop has to
  change what the condition reads.
- Dividing two whole numbers gives a whole number. For a fraction, cast one
  side to `double`.
- `+=` and its relatives change a variable by a value; `++` and `--` change it
  by one.

## Exercises

1. What do `x` and `y` hold after `int x = 5, y; y = x++ + 2;`? And after
   `y = ++x + 2;`, starting again from 5?
2. Rewrite Program 3.1 so that visitors of exactly 100 years get in free, by
   adding one case to the chain. Does it matter where?
3. Write a program that reads whole numbers until the input ends, and prints
   the smallest and the largest.
4. Write a program that reads the litres used and the kilometres driven for
   several tanks of fuel, and prints the consumption in litres per 100 km for
   each tank and for all together.
5. Write a program that prints the powers of 2 from 1 up to the largest one
   below a million, each with its exponent.
6. Change Program 3.8 to read the starting number. What does it do for 0, and
   how should the program treat that input?
7. A palindrome reads the same in both directions, like 12321. Write a program
   that reads a positive whole number and says whether it is one. (Build the
   number with its digits reversed, using `% 10` and `/ 10`.)
