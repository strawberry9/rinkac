# Functions

The programs so far were one function, `main`. Real programs are far too large
for that. They are divided into functions, each of which does one thing and
has a name that says what. A function is written once and used wherever it is
needed; it can be tested alone; and whoever calls it needs to know only what
it does, not how.

## Functions of the library

Many functions are there already. The standard library has several hundred,
among them the mathematical ones:

| Function | Result |
|---|---|
| `sqrt(x)` | the square root of x |
| `pow(x, y)` | x to the power of y |
| `fabs(x)` | x without its sign |
| `floor(x)`, `ceil(x)` | the nearest whole number below, and above |
| `round(x)` | the nearest whole number |
| `sin(x)`, `cos(x)`, `tan(x)` | the trigonometric functions, of an angle in radians |
| `exp(x)`, `log(x)`, `log10(x)` | e to the power of x, and the logarithms |

They take `double` values and return one. A function is **called** by its
name and its **arguments** in parentheses, and the call stands for the value
that comes back.

**Program 5.1** — `maths.rkc`

```c
// Some functions of the library.
import std;

int main(void)
{
    double a = 3.0, b = 4.0;

    printf("The diagonal of a %v by %v rectangle is %v.\n", a, b, sqrt(a * a + b * b));
    printf("2 to the power of 10 is %v.\n", pow(2, 10));
    printf("7.5 lies between %v and %v, and rounds to %v.\n", floor(7.5), ceil(7.5), round(7.5));
    printf("The cosine of pi is %v.\n", cos(M_PI));
    return 0;
}
```

<!-- output: maths -->
```
The diagonal of a 3.0 by 4.0 rectangle is 5.0.
2 to the power of 10 is 1024.0.
7.5 lies between 7.0 and 8.0, and rounds to 8.0.
The cosine of pi is -1.0.
```

## Functions of your own

A function definition has a **head** and a body. The head says what comes
back, what the function is called, and what it takes:

```c
int largest(int a, int b, int c)
```

`a`, `b` and `c` are its **parameters**: variables that get their first
values from the arguments of the call. The body is a block, and `return`
ends the function and hands a value back. A function that has nothing to give
back returns `void`, and can simply reach its end.

**Program 5.2** — `functions.rkc`

```c
// Two functions, and a main that calls them.
import std;

int main(void)
{
    line(24);
    printf("largest(3, 9, 5) is %v\n", largest(3, 9, 5));
    printf("largest(8, 8, 2) is %v\n", largest(8, 8, 2));
    line(24);
    return 0;
}

// The largest of three numbers.
int largest(int a, int b, int c)
{
    int result = a;

    if (b > result)
        result = b;
    if (c > result)
        result = c;
    return result;
}

// Prints a line of n dashes.
void line(int n)
{
    for (int i = 0; i < n; i++)
        printf("-");
    printf("\n");
}
```

<!-- output: functions -->
```
------------------------
largest(3, 9, 5) is 9
largest(8, 8, 2) is 8
------------------------
```

`main` comes first here, and calls two functions that are defined further
down. The order of the functions in a file does not matter in RinkaC: put them
in the order in which a reader wants to meet them.

> **Coming from C.** There are no prototypes and no header files. C needs a
> declaration before the first use, and so C programs repeat the head of every
> function, once to declare and once to define it. RinkaC reads the whole
> module before it looks at any body. A declaration without a body is still
> allowed, for code that comes from C.

> **Slip.** A function that promises a value has to return one on every way
> through it. In C, a function that runs off its end hands back whatever
> happened to be in a register.

**Program 5.3** — `noresult.rkc`

```c
import std;

int sign(int n)
{
    if (n > 0)
        return 1;
    if (n < 0)
        return -1;
}

int main(void)
{
    printf("%v\n", sign(0));
    return 0;
}
```

<!-- errors: noresult -->
```
noresult.rkc:3:5: error: 'sign' can reach its end without a 'return'
    int sign(int n)
        ^
```

## Arguments are copies

When a function is called, each argument is computed and its value is copied
into the parameter. The function works on that copy. Whatever it does to its
parameter, the caller's variable stays as it was.

**Program 5.4** — `byvalue.rkc`

```c
// A function changes its parameter, and the caller's variable keeps its value.
import std;

void twice(int n)
{
    n = 2 * n;
    printf("in the function: %v\n", n);
}

int main(void)
{
    int number = 21;

    twice(number);
    printf("after the call: %v\n", number);
    return 0;
}
```

<!-- output: byvalue -->
```
in the function: 42
after the call: 21
```

This is called **passing by value**. It keeps functions from disturbing each
other. A function that is meant to change something of its caller's gets the
address of it, as `scanf` does; chapter 7 shows how.

## Where a name is known, and how long a variable lives

- A **local variable** is declared in a block. It is known from its
  declaration to the end of the block, and it is made anew each time the block
  is entered. Parameters are local variables of the function's body.
- A variable declared outside of all functions belongs to the module. Every
  function of the file can use it, and it lives as long as the program. It
  starts as 0 if nothing else is said.
- A local variable declared `static` is known only in its block, but lives as
  long as the program and keeps its value from one call to the next.

**Program 5.5** — `scope.rkc`

```c
// Three kinds of variables.
import std;

int calls;                              // of the module: all functions see it

int ticket(void)
{
    static int last = 100;            // keeps its value between calls
    int fresh = 0;                    // made anew at each call

    calls++;
    fresh++;
    last++;
    return last * 10 + fresh;
}

int main(void)
{
    int calls_before = calls;

    for (int i = 0; i < 3; i++)
        printf("%v ", ticket());
    printf("\n%v calls, %v before\n", calls, calls_before);
    return 0;
}
```

<!-- output: scope -->
```
1011 1021 1031 
3 calls, 0 before
```

> **Good practice.** Prefer local variables and parameters. A variable of the
> module can be changed by every function, so when its value is wrong, every
> function is a suspect.

## Chance

`rand()` returns a whole number that looks random: each call gives the next
one of a long fixed sequence, between 0 and `RAND_MAX`. The remainder cuts it
down to a range: `1 + rand() % 6` is a throw of a die.

`srand(seed)` chooses where in the sequence to start. The same seed gives the
same numbers, which is what a test wants. A game wants a new sequence each
time, and takes the clock for a seed: `srand((unsigned)time(NULL));`.

The next program answers a question by trying it out many times: how many
throws does it take, on average, until a die shows a six?

**Program 5.6** — `dice.rkc`

```c
// How long until a six?  A simulation.
import std;

int throw(void)
{
    return 1 + rand() % 6;
}

// Throws a die until it shows a six, and returns the number of throws.
int throws_until_six(void)
{
    int n = 1;

    while (throw() != 6)
        n++;
    return n;
}

int main(void)
{
    const int GAMES = 100000;
    long total = 0;
    int longest = 0;

    srand(2024);
    for (int i = 0; i < GAMES; i++)
    {
        int n = throws_until_six();

        total += n;
        if (n > longest)
            longest = n;
    }
    printf("%v games: %.3f throws on average, %v in the longest\n", GAMES, (double)total / GAMES, longest);
    return 0;
}
```

<!-- output: dice -->
```
100000 games: 5.993 throws on average, 68 in the longest
```

Theory says 6. Each function here is three or four lines long and does one
thing, and `main` reads almost like the plan of the experiment.

## Functions that call themselves

A function may call any function, also itself. That is **recursion**, and it
fits problems that contain a smaller copy of themselves. The factorial of n,
written n!, is the product of the numbers from 1 to n. So n! is n times
(n − 1)!, and 0! is 1. The definition is recursive, and so is the function:

**Program 5.7** — `recursion.rkc`

```c
// Factorials and Fibonacci numbers, by recursion.
import std;

long calls;

long factorial(int n)
{
    if (n <= 1)
        return 1;                     // the case that needs no further call
    return n * factorial(n - 1);
}

// Each Fibonacci number is the sum of the two before it: 0 1 1 2 3 5 8 ...
long fibonacci(int n)
{
    calls++;
    if (n < 2)
        return n;
    return fibonacci(n - 1) + fibonacci(n - 2);
}

int main(void)
{
    for (int n = 0; n <= 20; n += 5)
        printf("%2d! = %v\n", n, factorial(n));
    printf("fibonacci(30) = %v, after %v calls\n", fibonacci(30), calls);
    return 0;
}
```

<!-- output: recursion -->
```
 0! = 1
 5! = 120
10! = 3628800
15! = 1307674368000
20! = 2432902008176640000
fibonacci(30) = 832040, after 2692537 calls
```

Every recursive function needs a **base case** that is answered without
another call, and each call has to come nearer to it. Each call has its own
parameters and local variables; they wait while the inner call runs.

The second function shows the price that recursion can have. It computes the
same numbers again and again: more than two and a half million calls for the
thirtieth number, which a loop finds in thirty steps. Recursion is the right
tool when it makes the program clearer and does not repeat work; chapter 12
has structures that are made for it.

> **Slip.** Without a base case, the calls never end. Each one needs a little
> memory to wait in, and that memory, the **stack**, runs out. A C program
> then dies with the words "Segmentation fault" and nothing else. A RinkaC
> program says where it happened first:

**Program 5.8** — `endless.rkc`

```c
import std;

long count_down(long n)
{
    return n + count_down(n - 1);
}

int main(void)
{
    printf("%v\n", count_down(10));
    return 0;
}
```

<!-- output: endless -->
```
endless.rkc:5: the stack is full: does a function call itself without end?
Segmentation fault
```

## Testing functions

A function that does one thing can be tested alone. RinkaC has a place for
such tests right in the source: a `unittest` block. It is not part of the
program. `rinkac --unittest --run` runs the tests instead of `main`.

**Program 5.9** — `tested.rkc`

```c
// A function with its tests.
import std;

// The number of days in a month of a year that is or is not a leap year.
int days(int month, bool leap)
{
    switch (month)
    {
    case 2:
        return leap ? 29 : 28;
    case 4: case 6: case 9: case 11:
        return 30;
    default:
        return 31;
    }
}

unittest "February"
{
    assert(days(2, false) == 28);
    assert(days(2, true) == 29);
}

unittest "a year has 365 days"
{
    int total = 0;

    for (int month = 1; month <= 12; month++)
        total += days(month, false);
    assert(total == 365);
}

int main(void)
{
    printf("%v\n", days(4, false));
    return 0;
}
```

<!-- file: tested.opts -->
```
--unittest
```

<!-- output: tested -->
```
test tested.rkc:18 February ... ok
test tested.rkc:24 a year has 365 days ... ok
2 tests: 2 passed, 0 failed
```

`assert(condition)` stops the program with a message if the condition is
false. A test passes if it gets to its end. Each test runs by itself, so one
that fails, or crashes, does not keep the others from running.

> **Good practice.** Write the test when you write the function, next to it.
> A test that exists is run; a test that is planned is not.

## Summary

- A function has a head, which says what it takes and returns, and a body.
- The order of functions in a file is free. Nothing is declared ahead.
- Arguments are passed by value: the function gets copies.
- Local variables live as long as their block, `static` ones and those of the
  module as long as the program.
- A recursive function needs a base case, and every call has to approach it.
- `unittest` blocks test functions where they stand.

## Exercises

1. Write a function `double celsius(double fahrenheit)` and its opposite,
   and a program that prints a table of both from -40 in steps of 20.
2. Write a function `bool is_prime(int n)` and use it to print the primes
   below 100. Add a `unittest` block for it. Which numbers should it test?
3. Write a function that returns the greatest common divisor of two whole
   numbers. Euclid's rule: the divisor of a and b is that of b and a % b, and
   the divisor of a and 0 is a. Write it with a loop and with recursion.
4. Write a function `long power(long base, int exponent)` with a loop, and
   compare its results with `pow`.
5. Simulate throwing two dice 60 000 times. How often does each sum from 2
   to 12 come up? (Until chapter 6 shows arrays, count one sum at a time.)
6. Write a program in which the computer picks a number between 1 and 100,
   and the user guesses until it is found, being told "higher" or "lower".
7. The towers of Hanoi: a pile of discs, each smaller than the one below,
   is to be moved from one peg to another, one disc at a time, with a third
   peg to help, and never a larger disc on a smaller one. Write a recursive
   function that prints the moves. (To move n discs, move n − 1 out of the
   way, move the largest, and move the n − 1 on top of it.)
8. Change `fibonacci` in Program 5.7 to use a loop. How many steps does it
   take for the ninetieth number, and what type does the result need?
