# Modules in place of a preprocessor

A program of a few thousand lines does not belong in one file. It is divided
into parts that each deal with one subject, and that show the rest of the
program only what it needs to know. In RinkaC such a part is a **module**,
and a module is a file.

This is the place where RinkaC differs most from C. C has a
**preprocessor**: a program that runs before the compiler and pastes files
into each other (`#include`), replaces names by text (`#define`) and cuts
parts out (`#if`). RinkaC has none of that. The chapter shows what it has
instead.

## A program of three files

The program below is a small shop. Money has a module, the stock has a
module, and the root file, the one that is given to the compiler, puts them
together.

**Program 13.1** — `shop.rkc`

```c
// The root of the program: it names the other files.
import std;

module money "shop/money.rkc";
module stock "shop/stock.rkc";

import stock;

int main(void)
{
    money::Cents total = 0;

    total += sell("tea", 3);
    total += sell("mugs", 2);
    total += sell("spoons", 1);       // there are none
    total += sell("tea", 40);         // there is not that much
    printf("to pay: ");
    money::print(money::with_tax(total));
    printf("\n%v packets of tea are left\n", in_stock("tea"));
    return 0;
}
```

The module for money, `shop/money.rkc`:

```c
// Amounts of money, counted in cents.
import std;

export typedef long Cents;

const int TAX_PER_CENT = 20;

export Cents with_tax(Cents amount)
{
    return amount + rounded(amount * TAX_PER_CENT, 100);
}

export void print(Cents amount)
{
    printf("%ld.%02ld", amount / 100, amount % 100);
}

// a / b, rounded to the nearest whole number
Cents rounded(Cents a, Cents b)
{
    return (a + b / 2) / b;
}
```

The module for the stock, `shop/stock.rkc`:

```c
// What the shop has, and what it costs.
import std;
import money::Cents;

typedef struct
{
    const char *name;
    Cents price;
    int count;
} Item;

Item items[] = {
    { "tea", 450, 12 },
    { "mugs", 795, 5 }
};

Item *find(const char *name)
{
    for (int i = 0; i < len(items); i++)
        if (strcmp(items[i].name, name) == 0)
            return &items[i];
    return NULL;
}

// Takes items out of the stock, and returns what they cost: 0 if there are too few.
export Cents sell(const char *name, int count)
{
    Item *item = find(name);

    if (!item || item->count < count)
        return 0;
    item->count -= count;
    return item->price * count;
}

export int in_stock(const char *name)
{
    const Item *item = find(name);

    return item ? item->count : 0;
}
```

<!-- output: shop -->
```
to pay: 35.28
9 packets of tea are left
```

    rinkac -o shop shop.rkc

The compiler gets the root file only, and finds the others from there.
`rinkac --files shop.rkc` lists them.

- `module money "shop/money.rkc";` says that this file is the module
  `money`. The path is relative to the file that the line stands in.
- What a module shows to others is marked `export`. Everything else is
  **private**: `rounded`, `TAX_PER_CENT`, `Item`, `items` and `find` do not
  exist for the rest of the program. They can be changed without anyone else
  having to care, which is the whole point of dividing a program.
- An exported item is reached by its **path**: `money::print`. The names of
  two modules never collide: this `print` and another module's `print` are
  different things.
- `import stock;` makes the exported names of `stock` usable without the
  path, as `sell` is in `main`. `import money::Cents;` brings in one name.
  An import counts for the file that it stands in.
- The module `stock` uses the module `money`, though it does not declare it:
  a module sees the modules that the files above it have named.

`import std;` is the same thing. The standard library is the module `std`,
and its parts are modules too: `printf` is also `std::printf`, and
`std::stdc::io::printf`.

> **Slip.** Using a private item of another module is an error. The message
> says how to make it usable, if that is what its author wants:

**Program 13.2** — `private.rkc`

```c
import std;

module money "private/money.rkc";

int main(void)
{
    printf("%v\n", money::rounded(250, 100));
    return 0;
}
```

with the file `private/money.rkc`:

```c
long rounded(long a, long b)
{
    return (a + b / 2) / b;
}
```

<!-- errors: private -->
```
private.rkc:7:27: error: 'money::rounded' is not exported
    printf("%v\n", money::rounded(250, 100));
                          ^
private/money.rkc:1:6: note: it is declared here; mark it 'export' to use it outside its module
    long rounded(long a, long b)
         ^
```

> **Coming from C.** In C, each file is compiled alone, and learns about
> the others from **header files** that are pasted in by `#include`: a file
> of declarations for each file of code, kept in step by hand, guarded
> against being pasted twice, and read again for every file that includes it.
> A module needs none of that. The file is its own description; `export` is
> the one mark that a header's existence used to make.

## Types whose inside is hidden

A module can export a structure's name and keep its members to itself. Other
modules then hold pointers to such objects and hand them back to the
module's functions, but cannot look inside. The module is free to change the
inside without breaking anyone. C's `FILE` is such a type.

**Program 13.3** — `tally.rkc`

```c
// Uses a type without knowing what is in it.
import std;

module counter "tally/counter.rkc";

int main(void)
{
    counter::Counter *visitors = counter::create(3);

    for (int i = 0; i < 5; i++)
        if (!counter::count(visitors))
            printf("visitor %v has to wait\n", i + 1);
    printf("%v are inside\n", counter::value(visitors));
    counter::destroy(visitors);
    return 0;
}
```

The module, `tally/counter.rkc`:

```c
// A counter that stops at a limit.
import std;

export typedef struct counter Counter;  // the name, for everyone

struct counter                          // the members, for this file
{
    int value, limit;
};

export Counter *create(int limit)
{
    Counter *c = need(sizeof *c);

    c->limit = limit;
    return c;
}

export bool count(Counter *c)
{
    if (c->value == c->limit)
        return false;
    c->value++;
    return true;
}

export int value(const Counter *c)
{
    return c->value;
}

export void destroy(Counter *c)
{
    free(c);
}
```

<!-- output: tally -->
```
visitor 4 has to wait
visitor 5 has to wait
3 are inside
```

`visitors->value = 100;` in `main` would be an error: for the root file,
`Counter` has no members. The only way to a counter is through the four
functions, so the rule "the value never passes the limit" is safe in one
small file.

## What replaces the preprocessor

| In C | In RinkaC |
|---|---|
| `#include "m.h"` | `import m;` |
| `#define SIZE 10` | `const int SIZE = 10;`, or an `enum` |
| `#define SQUARE(x) ((x) * (x))` | a function; short ones are put in place of their calls by the compiler |
| `#if` ... `#endif` | an `if` on a constant, or another file for the module |
| `#error` | `static_assert` |
| `__FILE__`, `__LINE__` | `here()` (chapter 14) |
| include guards, prototypes | nothing |

A `const` variable with a constant value is a true constant in RinkaC. It
can be the size of an array or a `case` of a `switch`, which C does not
allow. Macros had to do that job in C, and a macro knows nothing of types or
scopes: it is text that is pasted in.

**Program 13.4** — `constants.rkc`

```c
// Constants, and checks that happen when the program is compiled.
import std;

const int ROWS = 3;
const int SEATS = ROWS * 4;
const bool VERBOSE = false;

enum { FREE, TAKEN };

static_assert(SEATS <= 64, "the seats have to fit into the bits of a long");

int square(int x)
{
    return x * x;
}

int main(void)
{
    int seats[SEATS] = { FREE };
    int taken = 0;

    seats[5] = TAKEN;
    seats[square(3)] = TAKEN;
    for (int i = 0; i < len(seats); i++)
    {
        if (VERBOSE)
            printf("seat %v: %v\n", i, seats[i]);
        taken += seats[i] == TAKEN;
    }
    printf("%v of %v seats are taken\n", taken, SEATS);
    switch (taken)
    {
    case SEATS: printf("sold out\n"); break;
    default: printf("%v are free\n", SEATS - taken);
    }
    return 0;
}
```

<!-- output: constants -->
```
2 of 12 seats are taken
10 are free
```

- `static_assert` is checked by the compiler. If the condition is false,
  the program does not compile, and the message is the text. It is for facts
  that the code relies on.
- `if (VERBOSE)` is an ordinary `if`. As the condition is a constant, the
  compiler leaves the dead branch out of the program, yet it still checks
  that the branch is correct. Code that a C program has switched off with
  `#if 0` rots unnoticed.
- `square` is a function, so a call such as `square(i++)` would compute
  `i++` once. The macro of the table would have pasted it in twice.

## Tests in modules

A `unittest` block (chapter 5) stands in the module that it tests, and sees
all of it, the private parts too. So a module can test its inner workings
without exporting them. `rinkac --unittest --run shop.rkc` runs the tests of
all modules of the program.

## Summary

- A module is a file. The root file names the others with `module`.
- Everything is private unless it is marked `export`.
- `a::b` is the item `b` of the module `a`; `import` lets the path be left
  out.
- A structure can be exported by name alone, which hides its members.
- Constants, functions, `static_assert` and `if` do what C's preprocessor
  was used for, and the compiler understands all of them.

## Exercises

1. Add a module `shop/customers.rkc` to Program 13.1 that gives regular
   customers a discount, and use it in `main`.
2. In Program 13.1, `stock` could keep its prices in `double`. Why is a
   whole number of cents the better choice for money?
3. Split Program 12.4 into a module for the list and a root file that uses
   it. Hide the nodes from the root file.
4. Add a function `reset` to the counter of Program 13.3. Which files have
   to change?
5. Add `unittest` blocks to `shop/money.rkc` for `rounded`, which is
   private. Run them.
6. What is the difference between `import money;` and
   `import money::Cents;`? When is the second one the better choice?
