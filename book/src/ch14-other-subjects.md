# Other subjects

This chapter collects what did not fit elsewhere and what every working
programmer needs sooner or later: arguments from the command line, functions
with any number of arguments, the ways a program can end, signals, numbers
that get too large, and dates.

## Arguments from the command line

A program can take arguments from the line that starts it, as
`rinkac -o shop shop.rkc` does. `main` then has two parameters: `argc`, the
number of arguments, and `argv`, an array of strings. `argv[0]` is the name
of the program itself, and `argv[argc]` is `NULL`.

**Program 14.1** — `repeat.rkc`

```c
// repeat COUNT WORD...: prints the words COUNT times.
import std;

int main(int argc, char **argv)
{
    int times = 0;

    if (argc < 3 || !parse_int(string_slice(argv[1]), &times) || times < 0)
    {
        fprintf(stderr, "usage: repeat COUNT WORD...\n");
        return 2;
    }
    for (int round = 0; round < times; round++)
    {
        for (int i = 2; i < argc; i++)
            printf("%s%s", argv[i], i < argc - 1 ? " " : "\n");
    }
    return 0;
}
```

Started as `repeat 3 hip hip hooray`:

<!-- file: repeat.args -->
```
3 hip hip hooray
```

<!-- output: repeat -->
```
hip hip hooray
hip hip hooray
hip hip hooray
```

With `rinkac --run`, what follows the name of the source file are the
program's arguments: `rinkac --run repeat.rkc 3 hip hip hooray`.

Arguments are text. A number among them has to be converted, and
`parse_int` refuses `three` and `3x` alike. The value that `main` returns is
the program's **exit status**, which the shell and other programs can ask
for: 0 for success, and by custom 2 for a wrong command line.

## Functions with any number of arguments

`printf` takes as many arguments as its format asks for. A function of your
own can do the same. Its head ends in `...`, and the body reaches the
unnamed arguments through a `va_list`:

| Operation | What it does |
|---|---|
| `va_start(ap, last)` | begins behind the last named parameter |
| `va_arg(ap, type)` | the next argument, which has to be of that type |
| `va_end(ap)` | ends it |

Nothing tells the function how many arguments there are, or of which types.
The caller has to say so, with a count or with a format.

**Program 14.2** — `variable.rkc`

```c
// Two functions that take any number of arguments.
import std;

// The largest of `count` numbers.
int largest(int count, ...)
{
    va_list ap;
    int result = INT_MIN;

    va_start(ap, count);
    for (int i = 0; i < count; i++)
    {
        int n = va_arg(ap, int);

        if (n > result)
            result = n;
    }
    va_end(ap);
    return result;
}

// Like printf, with the place of the call in front.
void note(const Location *at = here(), Format format, ...)
{
    va_list ap;

    printf("%s, line %v: ", at->function, at->line);
    va_start(ap, format);
    vprintf(format, ap);
    va_end(ap);
    printf("\n");
}

int main(void)
{
    int best = largest(4, 12, 99, -3, 57);

    note("the largest is %v", best);
    note("%v of %v tests passed", 7, 7);
    return 0;
}
```

<!-- output: variable -->
```
main, line 38: the largest is 99
main, line 39: 7 of 7 tests passed
```

`largest` shows the mechanism, and its danger: `largest(4, 12, 99)` would
read two arguments that are not there, and no compiler can notice.

`note` shows what RinkaC adds. A parameter of the type `Format` is a format
string that the compiler checks against the arguments behind it, exactly as
it does for `printf`. A wrong conversion in a call of `note` is an error.
Inside the function, the format is an ordinary string, to be handed to
`vprintf`, the `printf` that takes a `va_list`.

The first parameter of `note` has a value of its own: `here()`. It is left
out in calls, and the compiler fills in where the call stands: the file, the
line and the function. That is how a message says where it comes from.

## Ending a program

A program ends when `main` returns. `exit(status)` ends it from anywhere.
Before the program is gone, the functions that were registered with `atexit`
run, the last one first, and the open streams are written out and closed.
`abort()` ends the program at once, as after a fatal mistake, with none of
that.

**Program 14.3** — `leaving.rkc`

```c
// What happens on the way out.
import std;

void goodbye(void)
{
    printf("goodbye\n");
}

void save(void)
{
    printf("saving the settings\n");
}

void work(int step)
{
    defer printf("step %v is tidied up\n", step);
    if (step == 2)
    {
        printf("step 2 cannot go on\n");
        exit(1);
    }
    printf("step %v is done\n", step);
}

int main(void)
{
    atexit(goodbye);
    atexit(save);
    for (int step = 1; step <= 3; step++)
        work(step);
    return 0;
}
```

<!-- output: leaving -->
```
step 1 is done
step 1 is tidied up
step 2 cannot go on
saving the settings
goodbye
```

Step 2 is never tidied up. `exit` does not leave the blocks that the program
is in; it leaves the program. What was deferred does not run. So `exit` is
for `main` and for errors that nothing can be done about; everything else
returns to its caller and says what happened.

## Signals

A **signal** is the operating system tapping the program on the shoulder:
the user pressed Ctrl-C (`SIGINT`), someone asked the program to end
(`SIGTERM`), the program used memory that it does not have (`SIGSEGV`).
Without further ado, most signals end the program. `signal(number, function)`
names a function to be called instead.

**Program 14.4** — `signals.rkc`

```c
// A program that finishes its work when it is asked to stop.
import std;

volatile sig_atomic_t stop;

void on_interrupt(int signal)
{
    stop = signal;
}

int main(void)
{
    int done = 0;

    signal(SIGINT, on_interrupt);
    while (!stop)
    {
        done++;
        if (done == 3)
            raise(SIGINT);            // as if the user had pressed Ctrl-C
    }
    printf("interrupted by signal %v after %v rounds; closing the files and leaving\n", (int)stop, done);
    return 0;
}
```

<!-- output: signals -->
```
interrupted by signal 2 after 3 rounds; closing the files and leaving
```

A signal can arrive between any two instructions, so its handler may do very
little: this one sets a variable, and the loop looks at it. `volatile` tells
the compiler that the variable can change at any moment, and
`sig_atomic_t` is a type that is written in one step.

## Jumps

`goto label;` continues at the statement that has the label. It can turn a
program into a knot that nobody can follow, and structured programming, the
subject of chapters 3 and 4, began as the proof that it is not needed. C
programs still use it for one thing: jumping to the cleaning up at the end
of a function when something fails. `defer` does that job in RinkaC. The
statement exists; this book has not needed it.

## Numbers that get too large

A whole number has a fixed number of bits. When a result needs more, the top
is cut off and the number **wraps around**: one more than the largest `int`
is the smallest one. In C that is undefined for types with a sign, which
means that anything may happen. In RinkaC it is defined: the result wraps.
That is predictable, but seldom what was wanted.

Where it matters, ask. `checked_add(a, b, &result)`, `checked_sub` and
`checked_mul` store the result only if it fits, and say whether it did.

**Program 14.5** — `overflow.rkc`

```c
// Where the numbers end.
import std;

int main(void)
{
    int big = INT_MAX;
    long factorial = 1;
    unsigned __int128 huge = 1;
    int n = 1;

    printf("the largest int is %v, and one more is %v\n", big, big + 1);
    while (checked_mul(factorial, (long)n + 1, &factorial))
        n++;
    printf("%v! = %v is the last factorial that fits into a long\n", n, factorial);
    for (int i = 2; i <= 30; i++)
        huge *= (unsigned)i;
    printf("30! = %v needs 128 bits\n", huge);
    return 0;
}
```

<!-- output: overflow -->
```
the largest int is 2147483647, and one more is -2147483648
20! = 2432902008176640000 is the last factorial that fits into a long
30! = 265252859812191058636308480000000 needs 128 bits
```

The limits of the types have names: `INT_MAX`, `INT_MIN`, `LONG_MAX`,
`UINT_MAX`, `SIZE_MAX`. `__int128` is a whole number of 128 bits for the rare
case that 64 are not enough. It is slower, as the processor has no
instructions for it.

The compiler does a part of this checking for constants: `24 * 60 * 60 *
1000000` does not fit into an `int`, and writing it is an error. `(long)24`
at the front makes the whole product a `long`.

## Dates and times

`time(NULL)` returns the time as a `time_t`: the number of seconds since the
beginning of 1970. `gmtime` and `localtime` break it into the fields of a
`struct tm`, `mktime` goes the other way, and `strftime` formats the fields
as text.

**Program 14.6** — `dates.rkc`

```c
// A moment in time, taken apart and put into words.
import std;

int main(void)
{
    time_t moment = 1000000000;       // a billion seconds after 1970
    const struct tm *t = gmtime(&moment);
    char text[64];

    if (!t)
        return 1;
    strftime(text, sizeof text, "%A, %d %B %Y, %H:%M:%S", t);
    printf("%s\n", text);
    printf("day %v of the year %v\n", t->tm_yday + 1, t->tm_year + 1900);
    moment += 100 * 24 * 60 * 60;
    t = gmtime(&moment);
    if (t)
    {
        strftime(text, sizeof text, "%F", t);
        printf("a hundred days later: %s\n", text);
    }
    return 0;
}
```

<!-- output: dates -->
```
Sunday, 09 September 2001, 01:46:40
day 252 of the year 2001
a hundred days later: 2001-12-18
```

The fields have their quirks, which come from the 1970s: `tm_year` counts
from 1900 and `tm_mon` from 0. To measure how long something takes, `clock()`
returns the processor time that the program has used, in units of
`CLOCKS_PER_SEC`.

## Summary

- `main(int argc, char **argv)` gets the arguments of the command line.
- A function with `...` takes any number of arguments. With a `Format`
  parameter, the compiler checks them.
- `exit` ends the program from anywhere, and `atexit` functions run; what
  was deferred does not.
- A signal handler sets a flag and leaves the work to the program.
- Whole numbers wrap around. The `checked_` operations say when.

## Exercises

1. Write a program that adds up the numbers on its command line and
   complains about arguments that are no numbers.
2. Write `double average(int count, ...)` for `double` arguments.
3. Write a function `void fail(Format format, ...)` that prints a message to
   the standard error and ends the program with status 1.
4. Change Program 14.3 so that step 2 returns `false` in place of calling
   `exit`, and `main` stops the loop. What is printed now?
5. Write a program that prints the powers of 3 for as long as they fit into
   an `int`, using `checked_mul`.
6. Write a program that prints on which day of the week you were born, with
   `mktime` and `strftime`.
7. Write a program that measures with `clock()` how long the two functions
   of Program 5.7 take for the same argument.
