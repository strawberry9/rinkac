# Pointers

Every variable lies somewhere in memory, and that place has a number: its
**address**. A **pointer** is a variable whose value is an address. Through
it a program reaches another variable without knowing its name. Pointers are
how functions change their caller's variables, how arrays are handed around,
and how data structures hang together. They are the most powerful tool of the
language, and the one that needs the most care.

## Addresses and what is there

Two operators belong together. `&x` is the address of `x`. `*p` is what the
pointer `p` points to.

```c
int count = 7;
int *where = &count;
```

`where` has the type `int *`, "pointer to `int`", and holds the address of
`count`. Now `*where` and `count` are two names for the same variable.

**Program 7.1** — `pointer.rkc`

```c
// A pointer is another way to a variable.
import std;

int main(void)
{
    int count = 7, other = 100;
    int *where = &count;

    printf("count is %v, and *where is %v\n", count, *where);
    *where = 8;                       // changes count
    printf("count is %v, and *where is %v\n", count, *where);
    where = &other;                   // now it points elsewhere
    *where += 1;
    printf("count is %v, other is %v\n", count, other);
    return 0;
}
```

<!-- output: pointer -->
```
count is 7, and *where is 7
count is 8, and *where is 8
count is 8, other is 101
```

The star has two jobs, which are easy to mix up at first. In a declaration,
`int *where`, it says that `where` is a pointer. In an expression, `*where`,
it goes to what the pointer points to.

## A pointer to nothing

A pointer that points to no variable holds the value `NULL`. Functions that
look for something return it when there is nothing to find, and the caller
has to ask before it uses the result. Going to what `NULL` points to is the
most common way for a program to crash.

**Program 7.2** — `null.rkc`

```c
// A pointer that is used without asking whether it points to anything.
import std;

// The first negative number of the array, or NULL.
const int *first_negative(const int[] a)
{
    for (size_t i = 0; i < len(a); i++)
        if (a[i] < 0)
            return &a[i];
    return NULL;
}

int main(void)
{
    int gains[] = { 12, 5, 30 };
    const int *loss = first_negative(gains);

    printf("the first loss was %v\n", *loss);
    return 0;
}
```

<!-- output: null -->
```
null.rkc:18: a null pointer is used
Segmentation fault
```

The operating system stops a program that uses a null pointer; that is all C
offers. RinkaC adds the line where it happened. The right program asks first:
`if (loss) ...`, or `if (loss != NULL) ...`, which is the same.

## Changing the caller's variables

Arguments are copies (chapter 5), so a function cannot change a variable of
its caller. It can change what a pointer points to, though. A function that
is to change a variable takes its address.

**Program 7.3** — `swap.rkc`

```c
// Functions that change their caller's variables, and return two results.
import std;

void swap(int *a, int *b)
{
    int kept = *a;

    *a = *b;
    *b = kept;
}

// Divides, and says whether that was possible.
bool divide(int a, int b, int *quotient, int *rest)
{
    if (b == 0)
        return false;
    *quotient = a / b;
    *rest = a % b;
    return true;
}

int main(void)
{
    int low = 9, high = 4, q = 0, r = 0;

    if (low > high)
        swap(&low, &high);
    printf("low %v, high %v\n", low, high);
    if (divide(47, 5, &q, &r))
        printf("47 = %v * 5 + %v\n", q, r);
    if (!divide(1, 0, &q, &r))
        printf("nothing can be divided by 0\n");
    return 0;
}
```

<!-- output: swap -->
```
low 4, high 9
47 = 9 * 5 + 2
nothing can be divided by 0
```

This is what `scanf("%d", &n)` does with its arguments. The second function
shows a common pattern: the result of the function says whether it worked,
and the values come back through pointers.

## const

`const` in the type of a pointer says what must not be changed through it:

| Declaration | Meaning |
|---|---|
| `int *p` | the pointer can change, and so can the `int` |
| `const int *p` | the `int` cannot be changed through `p`; `p` can point elsewhere |
| `int *const p` | `p` always points to the same `int`, which can be changed |
| `const int *const p` | neither can change |

Read such a declaration from the name to the left: "`p` is a constant pointer
to an `int` that is constant".

The second form is by far the most frequent. A parameter of type
`const int *`, or `const int[]`, tells the caller that the function only
looks. Take every pointer parameter as `const` unless the function is meant
to write.

## How large things are

`sizeof` gives the number of bytes that a type or a variable takes:

**Program 7.4** — `sizes.rkc`

```c
// The sizes of the types, in bytes.
import std;

int main(void)
{
    double readings[12];
    const double *first = readings;

    printf("char %v, short %v, int %v, long %v\n", sizeof(char), sizeof(short), sizeof(int), sizeof(long));
    printf("float %v, double %v, bool %v\n", sizeof(float), sizeof(double), sizeof(bool));
    printf("an array of 12 doubles: %v, with %v elements\n", sizeof readings, len(readings));
    printf("a pointer to it: %v\n", sizeof first);
    return 0;
}
```

<!-- output: sizes -->
```
char 1, short 2, int 4, long 8
float 4, double 8, bool 1
an array of 12 doubles: 96, with 12 elements
a pointer to it: 8
```

RinkaC is made for one kind of machine, so these numbers are fixed, where C
only promises minimums. A pointer has 8 bytes whatever it points to, and that
is the trap in the last two lines: the size of a pointer says nothing about
the array behind it.

> **Slip.** `memset(p, 0, sizeof p)` clears 8 bytes, the size of the
> pointer, and not what `p` points to. RinkaC reports the size of a pointer
> as an argument beside the pointer itself, and `sizeof a` of a parameter
> that is written like an array.

## Pointers and arrays

The name of an array, used as a value, is the address of its first element.
A pointer into an array can be moved: `p + 1` points to the next element,
whatever its size, `p++` moves `p` there, and the difference of two pointers
is the number of elements between them. `p[i]` means `*(p + i)`.

**Program 7.5** — `walk.rkc`

```c
// Walking through an array with a pointer.
import std;

int main(void)
{
    int heights[] = { 154, 162, 171, 180, 149 };
    const int *p = heights;           // the same as &heights[0]
    const int *tallest = p;

    for (; p < &heights[len(heights)]; p++)
        if (*p > *tallest)
            tallest = p;
    printf("the tallest is %v cm, at index %v\n", *tallest, tallest - heights);
    p = heights + 1;
    printf("p[0] is %v, p[2] is %v, *(p + 3) is %v\n", p[0], p[2], *(p + 3));
    return 0;
}
```

<!-- output: walk -->
```
the tallest is 180 cm, at index 3
p[0] is 162, p[2] is 180, *(p + 3) is 149
```

`&heights[len(heights)]` is the address just behind the last element. It may
be computed and compared with, but nothing is there to be read.

A pointer does not know how many elements lie behind it. So `p[i]` is **not
checked**, unlike `heights[i]`: with a pointer, the programmer is in charge.
That is the freedom that C is known for, and the reason for the slice. A
function that takes `const int[]` gets the length along with the address, and
checks. Where code hands you a pointer and a count, as C libraries do,
`p[0..n]` makes a slice of them.

> **Slip.** A local variable is gone when its function returns, and a pointer
> to it then points to memory that the next call will use for something else.

**Program 7.6** — `local.rkc`

```c
import std;

int *counter(void)
{
    int count = 0;

    return &count;
}

int main(void)
{
    int *c = counter();

    printf("%v\n", *c);
    return 0;
}
```

<!-- errors: local -->
```
local.rkc:7:5: error: 'return' of the address of a local object, which ends with the function
    return &count;
    ^
```

## Arrays of pointers

The elements of an array can be pointers. The most frequent case is an array
of strings: a string in quotation marks is stored somewhere in the program,
and its value is a `const char *`, the address of its first character.

**Program 7.7** — `weekday.rkc`

```c
// The day of the week for a date.
import std;

const char *const DAYS[] = {
    "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"
};

// 0 for Sunday to 6 for Saturday, by a rule of Tomohiko Sakamoto.
int weekday(int year, int month, int day)
{
    const int shift[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };

    if (month < 3)
        year--;
    return (year + year / 4 - year / 100 + year / 400 + shift[month - 1] + day) % 7;
}

int main(void)
{
    printf("1 January 2000 was a %s.\n", DAYS[weekday(2000, 1, 1)]);
    printf("20 July 1969 was a %s.\n", DAYS[weekday(1969, 7, 20)]);
    printf("29 February 2024 was a %s.\n", DAYS[weekday(2024, 2, 29)]);
    return 0;
}
```

<!-- output: weekday -->
```
1 January 2000 was a Saturday.
20 July 1969 was a Sunday.
29 February 2024 was a Thursday.
```

`DAYS` is an array of seven pointers. The names have different lengths, and
each takes only the room that it needs; a table of characters would need
seven rows as long as "Wednesday". The two `const` say that neither the
letters nor the pointers change.

## Pointers to functions

A function has an address too, and a pointer can hold it. That makes it
possible to hand a function to another function: "sort this, and here is how
to compare two elements".

```c
int (*compare)(const void *, const void *)
```

declares `compare` as a pointer to a function that takes two pointers and
returns an `int`. The parentheses around `*compare` are needed. `void *` is
a pointer to anything: such a pointer can hold any address, and has to be
converted to a real type before something is read through it.

The library's `qsort` sorts any array. It takes the array, the number of its
elements, the size of one, and the function that compares two of them.

**Program 7.8** — `order.rkc`

```c
// qsort with three ways to compare, and a table of functions.
import std;

int by_value(const void *a, const void *b)
{
    int x = *(const int *)a, y = *(const int *)b;

    return (x > y) - (x < y);
}

int by_last_digit(const void *a, const void *b)
{
    return *(const int *)a % 10 - *(const int *)b % 10;
}

int by_name(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

void print(const int[] a)
{
    for (size_t i = 0; i < len(a); i++)
        printf("%v ", a[i]);
    printf("\n");
}

int main(void)
{
    int numbers[] = { 42, 17, 305, 8, 91, 64 };
    const char *names[] = { "pear", "apple", "quince", "fig" };
    int (*const orders[])(const void *, const void *) = { by_value, by_last_digit };

    for (int i = 0; i < len(orders); i++)
    {
        qsort(numbers, len(numbers), sizeof numbers[0], orders[i]);
        print(numbers);
    }
    qsort(names, len(names), sizeof names[0], by_name);
    for (int i = 0; i < len(names); i++)
        printf("%s ", names[i]);
    printf("\n");
    return 0;
}
```

<!-- output: order -->
```
8 17 42 64 91 305 
91 42 64 305 17 8 
apple fig pear quince 
```

A comparing function returns a negative number, 0 or a positive one, for
"comes before", "equal" and "comes after". `(x > y) - (x < y)` is a compact
way to get -1, 0 or 1. Subtracting the two numbers is shorter but wrong when
they are far apart, as the difference of two large numbers of opposite sign
does not fit into an `int`. For last digits it is safe.

In `by_name` the elements are themselves pointers, so the function gets
pointers to pointers.

## Summary

- A pointer holds an address. `&x` takes the address of `x`, and `*p` is
  what `p` points to.
- `NULL` points to nothing. Ask before using a pointer that may be `NULL`.
- A function changes its caller's variable through a pointer to it.
- `const int *p` promises not to change what `p` points to.
- An array's name is the address of its first element. Pointers can be moved
  and subtracted; what they point to is not checked. Slices are.
- A pointer to a function lets one function be handed to another.

## Exercises

1. After `int a = 1, b = 2; int *p = &a, *q = &b; *p = *q; p = q; *p = 5;`,
   what are `a` and `b`?
2. Write `void order(int *a, int *b, int *c)` that puts three variables of
   its caller into ascending order, using `swap`.
3. Write `bool smallest_and_largest(const double[] a, double *low, double *high)`
   that is `false` for an empty slice.
4. Write a function that returns a pointer to the first element of an array
   of `int` that is larger than a given value, or `NULL`. Use it in a loop to
   print all such elements.
5. Rewrite `sum` of Program 6.5 to walk through its slice with a pointer.
   (`numbers.ptr` is the address of the first element.)
6. Write a program that sorts an array of `double` from the largest to the
   smallest with `qsort`.
7. Write a small calculator: an array of four functions, for `+`, `-`, `*`
   and `/`, and a matching array of their signs. Read lines such as `7 * 6`
   and call the right function.
8. Why can a function not return the address of one of its local variables,
   while it can return the address of one of its `static` local variables?
