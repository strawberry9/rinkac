# Structures, unions, enumerations and bits

An array holds many values of one type. A **structure** holds values of
different types that belong together: the name, the year and the price of a
book; the two coordinates of a point. With structures a program gets types of
its own, made for its subject.

## Structures

**Program 10.1** — `point.rkc`

```c
// A type for points, and functions that work on it.
import std;

typedef struct
{
    double x, y;
} Point;

double distance(Point a, Point b)
{
    return sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y));
}

// Moves the caller's point.
void move(Point *p, double dx, double dy)
{
    p->x += dx;
    p->y += dy;
}

Point middle(Point a, Point b)
{
    return (Point){ (a.x + b.x) / 2, (a.y + b.y) / 2 };
}

int main(void)
{
    Point home = { 1.0, 2.0 };
    Point work = { .y = 6.0, .x = 4.0 };
    Point copy = home;

    printf("from home to work: %v\n", distance(home, work));
    move(&copy, 10, 10);
    printf("home is at (%v, %v), the copy at (%v, %v)\n", home.x, home.y, copy.x, copy.y);
    copy = middle(home, work);
    printf("halfway: (%v, %v)\n", copy.x, copy.y);
    return 0;
}
```

<!-- output: point -->
```
from home to work: 5.0
home is at (1.0, 2.0), the copy at (11.0, 12.0)
halfway: (2.5, 4.0)
```

- `struct { ... }` describes the type: its **members** and their types.
  `typedef` gives it the name `Point`, which is then used like `int`.
- A structure gets its values from a list in braces, in the order of the
  members, or by name with `.x =` in any order. Members that are not named
  are 0.
- `home.x` is the member `x` of `home`. The dot selects a member.
- A structure is a value. It is copied by `=`, passed to a function as a
  copy, and returned from one. `(Point){ ... }` makes a value of the type on
  the spot.
- Through a pointer, a member is selected with `->`. `p->x` means `(*p).x`.
  `move` takes a pointer because it changes its caller's point.

> **Good practice.** Pass a large structure as `const T *`. Nothing is
> copied, and the `const` promises what the copy would have guaranteed.

Structures cannot be compared with `==`. Compare the members, in a function
that says what "equal" means for the type.

## Arrays of structures

**Program 10.2** — `books.rkc`

```c
// A shelf: an array of structures, sorted in two ways.
import std;

typedef struct
{
    const char *title;
    int year;
    double price;
} Book;

int by_year(const void *a, const void *b)
{
    return ((const Book *)a)->year - ((const Book *)b)->year;
}

int by_title(const void *a, const void *b)
{
    return strcmp(((const Book *)a)->title, ((const Book *)b)->title);
}

void list(const Book[] shelf)
{
    double total = 0;

    for (size_t i = 0; i < len(shelf); i++)
    {
        printf("%-28s %4d %6.2f\n", shelf[i].title, shelf[i].year, shelf[i].price);
        total += shelf[i].price;
    }
    printf("%-28s %4s %6.2f\n\n", "", "", total);
}

int main(void)
{
    Book shelf[] = {
        { "The C Programming Language", 1978, 45.00 },
        { "Algorithms + Data Structures", 1976, 38.50 },
        { "The Mythical Man-Month", 1975, 29.90 }
    };

    qsort(shelf, len(shelf), sizeof shelf[0], by_year);
    list(shelf);
    qsort(shelf, len(shelf), sizeof shelf[0], by_title);
    list(shelf);
    return 0;
}
```

<!-- output: books -->
```
The Mythical Man-Month       1975  29.90
Algorithms + Data Structures 1976  38.50
The C Programming Language   1978  45.00
                                  113.40

Algorithms + Data Structures 1976  38.50
The C Programming Language   1978  45.00
The Mythical Man-Month       1975  29.90
                                  113.40
```

A structure can have a tag, `struct book { ... };`, and is then also known
as `struct book`. A structure that points to its own kind needs that:
`struct node { int value; struct node *next; };`. Chapter 12 lives on such
structures.

## Enumerations

An **enumeration** is a type whose values have names. It is the right type
for "one of these": a colour, a state, a kind.

```c
typedef enum { NORTH, EAST, SOUTH, WEST } Direction;
```

The names stand for 0, 1, 2 and 3, unless other numbers are given
(`RED = 1`). In RinkaC a value of an enumeration knows its name, and `%v`
prints it. A `switch` over an enumeration has to deal with every one of its
values, so when a new one is added, the compiler points at every `switch`
that does not yet know it:

**Program 10.3** — `missing.rkc`

```c
import std;

typedef enum { NORTH, EAST, SOUTH, WEST } Direction;

int dx(Direction d)
{
    switch (d)
    {
    case EAST: return 1;
    case WEST: return -1;
    case NORTH: return 0;
    }
    return 0;
}

int main(void)
{
    printf("%v\n", dx(SOUTH));
    return 0;
}
```

<!-- errors: missing -->
```
missing.rkc:7:5: error: this switch has no case for 'SOUTH'
    switch (d)
    ^
missing.rkc:7:5: note: a switch over 'Direction' handles every constant or has a 'default'
    switch (d)
    ^
```

A plain number is not a value of an enumeration: `Direction d = 7;` is an
error, and `d = (Direction)n;` says that it is meant.

## Unions

A **union** looks like a structure, but its members lie on top of each
other: it holds one of them at a time, and is as large as the largest. It is
for a value that is one of several kinds. The union does not know which
member is the current one, so a structure around it remembers that in an
enumeration.

**Program 10.4** — `shapes.rkc`

```c
// A shape is a circle or a rectangle or a triangle.
import std;

typedef enum { CIRCLE, RECTANGLE, TRIANGLE } Kind;

typedef struct
{
    Kind kind;
    union
    {
        double radius;                           // of a circle
        struct { double width, height; };       // of a rectangle
        struct { double a, b, c; };             // the sides of a triangle
    };
} Shape;

double area(const Shape *s)
{
    switch (s->kind)
    {
    case CIRCLE:
        return M_PI * s->radius * s->radius;
    case RECTANGLE:
        return s->width * s->height;
    case TRIANGLE:
    {
        double half = (s->a + s->b + s->c) / 2;

        return sqrt(half * (half - s->a) * (half - s->b) * (half - s->c));
    }
    }
    return 0;
}

int main(void)
{
    const Shape shapes[] = {
        { CIRCLE, .radius = 1.5 },
        { RECTANGLE, .width = 4, .height = 2.5 },
        { TRIANGLE, .a = 3, .b = 4, .c = 5 }
    };

    for (int i = 0; i < len(shapes); i++)
        printf("%-9v %6.2f\n", shapes[i].kind, area(&shapes[i]));
    return 0;
}
```

<!-- output: shapes -->
```
CIRCLE      7.07
RECTANGLE  10.00
TRIANGLE    6.00
```

The union and the structures inside it have no names of their own, so their
members are used as if they were members of `Shape`. Reading a member other
than the one that was stored gives the same bytes seen as another type, which
is seldom what a program wants.

## Bits

Underneath, every value is a row of bits. Six operators work on them:

| Operator | Meaning |
|---|---|
| `a & b` | and: 1 where both have a 1 |
| `a \| b` | or: 1 where at least one has a 1 |
| `a ^ b` | exclusive or: 1 where exactly one has a 1 |
| `~a` | not: every bit turned over |
| `a << n` | the bits of `a` moved n places to the left, which doubles it n times |
| `a >> n` | moved n places to the right, which halves it n times |

Their common use is a set of **flags**: yes-or-no values, one bit each, kept
together in one number.

**Program 10.5** — `bits.rkc`

```c
// A set of permissions in the bits of one number.
import std;

typedef enum { READ = 1, WRITE = 2, RUN = 4, SHARE = 8 } Permission;

void show(const char *what, unsigned bits)
{
    printf("%-22s %04b  %v%v%v%v\n", what, bits, bits & READ ? "r" : "-", bits & WRITE ? "w" : "-",
           bits & RUN ? "x" : "-", bits & SHARE ? "s" : "-");
}

int main(void)
{
    unsigned rights = READ | WRITE;

    show("READ | WRITE", rights);
    rights |= SHARE;                  // set a bit
    show("with SHARE", rights);
    rights &= ~(unsigned)WRITE;       // clear a bit
    show("without WRITE", rights);
    rights ^= RUN;                    // turn a bit over
    show("RUN turned over", rights);
    show("moved left by 1", rights << 1 & 15);
    printf("13 has %v bits that are 1, and 1 << 10 is %v\n", count_ones(13u), 1 << 10);
    return 0;
}
```

<!-- output: bits -->
```
READ | WRITE           0011  rw--
with SHARE             1011  rw-s
without WRITE          1001  r--s
RUN turned over        1101  r-xs
moved left by 1        1010  -w-s
13 has 3 bits that are 1, and 1 << 10 is 1024
```

`x | bit` sets a bit, `x & ~bit` clears it, `x ^ bit` turns it over, and
`x & bit` asks for it. `%b` prints a number in binary.

> **Slip.** The bit operators bind less tightly than comparisons, which is
> the wrong way round for nearly every use: `x & 1 == 0` means
> `x & (1 == 0)`. RinkaC wants parentheses when a comparison stands beside
> `&`, `|` or `^`. And `2 ^ 8` is no power: it would be 10, and is an error
> as well. `1 << 8` is the power of two.

## Bit-fields

A member of a structure can be given a number of bits. Several such
**bit-fields** share one number, which saves memory when there are millions
of them.

**Program 10.6** — `fields.rkc`

```c
// A date in 32 bits.
import std;

typedef struct
{
    unsigned day : 5;                   // 1 to 31
    unsigned month : 4;                 // 1 to 12
    unsigned year : 23;
} Date;

int main(void)
{
    Date d = { 29, 2, 2024 };

    d.day += 1;
    printf("%v.%v.%v in %v bytes\n", d.day, d.month, d.year, sizeof d);
    d.day += 2;                       // 32 does not fit into 5 bits
    printf("%v.%v.%v\n", d.day, d.month, d.year);
    return 0;
}
```

<!-- output: fields -->
```
30.2.2024 in 4 bytes
0.2.2024
```

A bit-field wraps around like any whole number that gets too large for its
type, only sooner. It has no address, so `&d.day` is an error.

## Summary

- A structure groups values of different types. The dot selects a member,
  `->` selects it through a pointer.
- Structures are values: they are assigned, passed and returned as copies.
- An enumeration names the values of "one of these". A `switch` over it has
  to cover them all.
- A union holds one of its members at a time; an enumeration beside it says
  which.
- `&`, `|`, `^`, `~`, `<<` and `>>` work on bits, most often on flags.

## Exercises

1. Define a type `Time` with hours, minutes and seconds, and a function that
   returns the time a given number of seconds later.
2. Write a function `bool same(const Book *a, const Book *b)` for
   Program 10.2. What should "the same book" mean?
3. Add a function to Program 10.2 that returns a pointer to the most
   expensive book of a shelf, or `NULL` for an empty one.
4. Define a type `Fraction` of two whole numbers, with functions to add and
   multiply two fractions and to reduce one to its lowest terms.
5. Add a square to Program 10.4. Which lines does the compiler point to?
6. Write functions that set, clear and test bit n of an `unsigned long`,
   and one that prints which bits are set.
7. Write a function that turns the order of the bits of a `char` around.
8. An enumeration of the days of the week, and a function that returns the
   next day. What does it return after the last one?
