# The RinkaC language

RinkaC is C89 (ISO 9899:1990) with modules, slices and `defer`, without a
preprocessor, and with the features of C99 and C11 that section 8 lists. Types,
declarations and functions are written as in C. Everything not mentioned is as
in C89, and other features of later C are errors, not extensions.

## 1. Programs and modules

A module is a file, and a program is a tree of modules. The **root module** is
the file given to the compiler. It has no name, and C's `main` is the `main`
declared in it. Every other module is named by the one above it.

A module contains declarations and function definitions, and two forms of its
own, besides the tests of section 1.3:

```
module name "path.rkc";         /* the file path.rkc is the module name */
import path::to::module;       /* use the names of a module */
import path::to::module::name; /* use one name */
```

They can stand anywhere among the items, but not in functions. `module`,
`import` and `export` are keywords.

### 1.1 Files

The file of `module name "path.rkc";` is the body of the module. The path is
relative to the directory of the file that contains the declaration, and ends
in `.rkc`. Escapes in it are not interpreted.

A file belongs to one module: declaring it twice is an error, and so is a file
that contains itself. If two modules need a third, one of the modules above
them declares it and both import it.

The examples here that have more than one file name each file but the root in
its first line.

### 1.2 Order

The order of a module's items does not matter. A function can call one that is
defined further down, and a type can be used before its definition. Two modules
can import each other.

So nothing is declared ahead of its use. C's declarations of functions without
a body are allowed and change nothing (section 5.2).

```c
import std;

int main(void)
{
    Node last = { NULL, LIMIT };

    printf("%d\n", length(&last));
    return 0;
}

int length(const Node *n)
{
    return n ? 1 + length(n->next) : 0;
}

typedef struct Node Node;
struct Node { Node *next; int value; };    /* names itself */
const int LIMIT = 10;
```

### 1.3 Tests

A `unittest` block is a test. It stands among the items of a module, sees all
of them, the private ones too, and can have a name, which no other test of the
module has.

```c
import std;

int middle(int a, int b)
{
    return a + (b - a) / 2;
}

unittest "middle rounds down"
{
    assert(middle(1, 4) == 2);
    assert(middle(3, 3) == 3);
}

unittest "middle of large numbers"
{
    assert(middle(INT_MAX - 2, INT_MAX) == INT_MAX - 1);
}

void main(void)
{
    printf("%v\n", middle(10, 20));
}
```

Tests are checked whenever the program is compiled, but are not part of it.
`rinkac --unittest --run middle.rkc` runs them instead of `main`, which can be
missing:

```
test middle.rkc:8 middle rounds down ... ok
test middle.rkc:14 middle of large numbers ... ok
2 tests: 2 passed, 0 failed
```

Each test has a process of its own. It fails if it ends in any other way than by
reaching its end, a `return`, or `exit(0)`: a failed `assert` or a crash does
not keep the next one from running. The exit status is 1 if a test failed.
`--unittest-filter TEXT` chooses the tests with `TEXT` in their names, and
`--unittest -o FILE` keeps the program that runs them. The tests are those of
the program, not of `std`.

### 1.4 Messages

An error or a warning names the file, the line and the column, and shows the
line with a mark under the place:

```
sums.rkc:7:16: error: 'totl' undeclared; did you mean 'total'?
    return totl / n;
           ^
```

A name that is not known is compared with those that are: the variables and
functions in sight, the members of the structure, the items of the module.

One mistake gets one message. What only follows from it is left out: the uses
of a variable whose declaration has an error, a name that is not declared the
second time in its function, the calls of a function whose head is wrong, the
names that a module may lack because an `import` in it failed.
After an error no warning is shown, as it may follow from the error as well;
it comes when the program compiles. A brace too many or too few is looked for
where the layout of the lines and the braces disagree: the message names the
`}` that does not stand below the line of its `{`, not the end of the file.

The compiler has four limits, and says so when a program goes beyond one: an
expression is nested at most 2000 levels deep, which a sum of 2000 terms is
too; blocks are nested at most 4095 levels; statements at most 10000, where
each `else if` of a chain is a level; and structures at most 1000. Beyond
them it would have to stop without a message.

## 2. Export and privacy

Everything is private unless it is marked `export`. A private item can be used
in its own module and in the modules below it. An exported one can be used
wherever its module can be.

`export` stands before a function, object, type, `enum`, `module` or `import`:

```c
/* counter.rkc */
export typedef struct
{
    int value, limit;
} Counter;

export enum { STEP = 1, LEAP = 10 };

export void reset(Counter *c, int limit)
{
    c->value = 0;
    c->limit = limit;
}

export int add(Counter *c, int n)
{
    if (over(c, n))
        return 0;
    c->value += n;
    return 1;
}

int over(const Counter *c, int n)
{
    return c->value + n > c->limit;
}
```

```c
module counter "counter.rkc";

int main(void)
{
    counter::Counter c;

    counter::reset(&c, 12);
    counter::add(&c, counter::LEAP);
    return counter::add(&c, counter::LEAP) || c.value != 10;
}
```

- **Members** of structures and unions are exported with their type: who sees
  the declaration that has the members sees them all. `export` inside of a
  structure is an error.
- **Enumeration constants** are exported with their `enum`.
- **A structure whose members are hidden** is exported by its name alone, as a
  header in C does it: `export struct stack;`, or
  `export typedef struct stack Stack;`, beside a `struct stack { ... };` that
  is not exported. For other modules it is an incomplete type, as `FILE` is.
  They have pointers to it and pass them on, but cannot name its members, take
  its `sizeof`, or have an object of it.
- `static` means what it does in C. Before an item of a module that is what a
  module does anyway, so the word can be left out; `export static` contradicts
  itself and is an error. Section 5.3 has `static` in functions.

```c
/* stack.rkc */
import std;

export typedef struct stack Stack;      /* its name, for all */

struct stack                            /* its members, for this module */
{
    int items[16];
    int count;
};

export Stack *create(void)
{
    return calloc(1, sizeof(Stack));
}

export void push(Stack *s, int item)
{
    if (s->count < len(s->items))
        s->items[s->count++] = item;
}

export int pop(Stack *s)
{
    return s->count ? s->items[--s->count] : 0;
}
```

```c
import std;

module stack "stack.rkc";

void main(void)
{
    stack::Stack *s = stack::create();

    if (!s)
        return;
    stack::push(s, 3);
    stack::push(s, 4);
    printf("%v %v\n", stack::pop(s), stack::pop(s));     // s->count: an error
    free(s);
}
```

### 2.1 Exporting again

`export import` makes what it imports part of the module's own exports:

```c
/* graphics/color.rkc */
export const int RED = 0xff0000;
```

```c
/* graphics/internal.rkc */
export int area(int w, int h)
{
    return w * h;
}
```

```c
/* graphics.rkc */
export module color "graphics/color.rkc";
module internal "graphics/internal.rkc";

export import graphics::color;           /* graphics::RED */
export import graphics::internal::area;  /* graphics::area */
```

```c
import std;
import graphics;

module graphics "graphics.rkc";

int main(void)
{
    printf("%x %d\n", RED, graphics::area(3, 4));
    return 0;
}
```

It is another name for the same item, not a copy. An `export import` cannot give
one name to two different items, or name an item that is not exported. That of a
module does not pass on the modules in it: if `graphics::color` had a module
`names`, its path would still be `graphics::color::names`.

## 3. Names

### 3.1 Paths

`a::b::c` starts at a module that is known by the name `a` in the current
module, or the modules above it, and descends.

A module can always write its own name or the name of a module above it, and
`std` is known everywhere.

### 3.2 Names without a path

A block's own names come first, as in C. After that, a name means the first of
these that exists:

1. an item of the current module;
2. an item imported by its name, `import m::name;`;
3. an exported item of an imported module, `import m;`. A module of the
   program precedes `std`;
4. an item of the module above this one, and so on up to the root.

So a program can define a function that std also has, such as
`strlen`: its own is used, std still uses its own, and `std::strlen` names the
other.

If two imports of the same step give a name different meanings, it is ambiguous.
That is an error only where the name is used.

An import counts for the file that it is in, and for no other.
`import m;` brings no names of modules: after it, a module `n` in `m` is still
`m::n`.

Each module has a name space of its own, so equal names in different modules
have nothing to do with each other. Within a module, the tags of `struct`,
`union` and `enum` have names of their own, as in C: `struct stat` is a type
beside the function `stat`. Every other name stands for one thing.

A function has to be declared somewhere: calling an unknown one does not declare
it, as it does in C89. Nor is there an implicit `int`: every declaration of an
object names its type.

## 4. Types

The basic types are C's, with the sizes that they have on this machine:

| Type | Bits | Values |
|---|---|---|
| `signed char`, `short`, `int`, `long` | 8, 16, 32, 64 | integers with a sign |
| `char`, `unsigned short`, `unsigned`, `unsigned long` | 8, 16, 32, 64 | integers without one |
| `__int128`, `unsigned __int128` | 128 | integers, under the name that gcc has for them |
| `float`, `double` | 32, 64 | IEEE single and double precision |
| `bool` | 8 | `false` and `true` |
| `void` | | none |

- They are written in every way that C has: `unsigned int`, `short int`,
  `long int`, `signed`.
- **`char` has no sign.** `unsigned char` is another way to write it, and not
  a third type as in C.
- **`long long` is `long`**: one type with two names, where C has two types of
  one size.
- There is no `long double`.
- `vector float v[4]` is a vector: 16 bytes of numbers that are one value, and
  that the processor works on all at once (section 9.4).
- `std` has the names of `<stddef.h>` and `<stdint.h>`: `size_t`,
  `ptrdiff_t`, `int32_t`, `uint8_t`, `intptr_t` and the others. They are other
  names for the types above, so a `size_t` is an `unsigned long` wherever one
  is asked for.

Arithmetic follows C's rules: smaller types and enumerations become `int` in
expressions. `sizeof` yields an `unsigned long`, which is `size_t`, and the
difference of two pointers a `long`, which is `ptrdiff_t`.

Integers wrap around. `INT_MAX + 1` is `INT_MIN`, with or without a sign, and
the optimizer does not assume otherwise: in C that is undefined for the types
with a sign. So `INT_MIN / -1` is `INT_MIN`, like `-INT_MIN`, and its remainder
is 0. One thing has no result and ends the program, which says where (section
4.7): a division by zero.

Two integers are compared by their values, whatever their types. In C, `-1 < u`
is false if `u` is unsigned, because -1 is converted to a large number first; in
RinkaC it is true. To compare the bits, cast: `u == (unsigned)-1`.

#### Conversions

A value becomes one of another type by itself where it is assigned, passed,
returned or used to initialize, as in C, but only if nothing of it can get
lost. Otherwise that is an error, and a cast says that it is meant:

```c
import std;

void main(void)
{
    long large = 5000000000;
    double ratio = 2.75;
    char bytes[4] = { 0 };
    int n = (int)strlen("four");      /* a size_t: not without the cast */
    char low = large & 0xff;            /* fits, whatever large is */
    int whole = (int)ratio;           /* the fraction is cut off */
    float single = (float)ratio;

    bytes[0] = (char)(large >> 8);
    bytes[1] = bytes[0] + 1;          /* arithmetic of char wraps as char */
    large = n;                        /* wider: always fine */
    ratio = n;
    printf("%v %v %v %v %v\n", low, whole, single, bytes[1],
           large + (long)ratio);
}
```

- An integer goes into an integer type that has room for all values that the
  expression can have. The compiler follows these through constants, masks,
  shifts, remainders and comparisons, so `x & 0xff`, `x % 10` and `a < b` fit
  into a `char`.
- The sum, difference or product of values that fit, and `-`, `~`, `&`, `|`,
  `^` and `<<` of them, are accepted too: such arithmetic wraps in the type it
  is stored in. So `char c = a + b;` needs no cast if `a` and `b` are `char`,
  and `int n = (int)a + b;` is how to say that a `long` and an `int` are meant
  to be added as `int`.
- A change of sign alone is not a loss: `unsigned u = i;` for an `int`, as the
  bits stay.
- A floating number becomes an integer only by a cast, and a `double` a
  `float` only if it is computed from `float` values and constants. Integers
  become floating numbers by themselves.
- A constant fits or is an error, as before: `char k = 300;`.
- `bool b = n;` is `n != 0`, which loses nothing that a `bool` has.

`__int128` and `unsigned __int128` work like the other integers, also in
formats: `%v`, `%d` and `%x` print them. They are slower, as each takes two
registers, and a division is a call. A constant is as large as an
`unsigned long`; larger ones are written as `(unsigned __int128)1 << 100`. They
cannot be the type of a bit-field or a `switch`.

### 4.1 Characters and strings

Text consists of `char`. A string literal is an array of `const char` that
nothing can write to, so it is passed and assigned as a `const char *`:
`char *p = "abc";` is an error. An array is how to get text that changes:
`char name[] = "abc";`. A character constant is an `int` from 0 to 255:
`'\377'` is 255, where C on this machine has -1. A string can also initialize
an array of `signed char`. `char *` and `signed char *` are different types,
and one needs a cast to become the other.

Characters that are not ASCII are written as they are, in UTF-8, or by their
number: `"\u20ac"` and `"€"` are the same three bytes. With an `L` in front, a
character is one `wchar_t`, another name for `int`, and not some bytes: `L'€'`
is 0x20ac, and `L"€"` an array of two. `std::rinka::text` takes the characters
out of a text one by one.

A pointer gets `const` at any depth without a cast where that is safe:
`char **` becomes `const char *const *`, which is how `execv` takes its
arguments.

```c
import std;

size_t count(const char *text, char c)
{
    size_t n = 0;

    for (; *text; text++)
        n += *text == c;
    return n;
}

int main(void)
{
    printf("%lu\n", count("banana", 'a'));
    return 0;
}
```

### 4.2 Structures, unions and enumerations

`struct`, `union` and `enum` declare a tag, as in C: `struct shape` is the type,
and a `typedef` gives it a name that stands alone.

```c
import std;

enum color { RED, GREEN, BLUE };

typedef struct { double x, y; } Point;

struct shape
{
    enum color color;
    Point center;
    struct shape *next;               /* can refer to itself */
};

int count(const struct shape *s, enum color c)
{
    int n = 0;

    for (; s; s = s->next)
        n += s->color == c;
    return n;
}

void main(void)
{
    struct shape a = { GREEN, { 1, 2 }, NULL };
    struct shape b = { .color = RED, .next = &a };

    printf("%v %v\n", count(&b, GREEN), sizeof(Point));
}
```

- Tags have a name space of their own: `struct stat` is a type beside the
  function `stat`, and `typedef struct node node;` gives both names to one
  type. All other names share one. In a block, a variable can take the name of
  a `typedef` and hides it from there on.
- A tag has to be declared. `struct S;` declares a structure whose members are
  not known here, such as one of a C library. Without it, `struct S *p` is an
  error: C makes a new type of every tag that it does not know, and so of a
  misspelled one.
- A `typedef struct { ... } T;` among the items of a module is known in all of
  the module, like every other item: two such structures can have pointers to
  each other, in any order.
- A bit-field, `unsigned kind : 3;`, can have any integer type up to 64 bits.
  The type is what it is stored in, and decides the layout, as with gcc.
- An object can have a type without a name:
  `const struct { int n; } table[] = ...`.
- `typedef` gives other names to types: `typedef Point Position;`.

A constant of an enumeration that has a name is of that type, and its values
know their names:

```c
import std;

typedef enum { RED, GREEN, BLUE } Color;

bool is_warm(Color c)
{
    switch (c)                        // an error if BLUE were missing
    {
    case RED: return true;
    case GREEN: case BLUE: return false;
    }
    return false;
}

void main(void)
{
    Color c = GREEN;

    printf("%v is %d, %v\n", c, c, is_warm(c));       // GREEN is 1, false
}
```

- A `switch` over such a type has a `case` for every constant, or a `default`.
- A value of another enumeration cannot be assigned, passed or returned as one
  of this type without a cast.
- Nor can an integer, unless it is the constant 0, a constant with the value of
  one of the type's constants, or computed from values of the type:
  `Color c = 1;` is fine and means `GREEN`, `c = 7;` and `c = n;` are errors,
  and `c = (Color)n;` says that it is meant. `c++`, `c += 1` and `c = c + 1`
  go on to the next value.
- Constants that are flags can be combined: `a | b`, `a & b`, `a ^ b` and `~a`
  of one enumeration are of its type.
- With a cast, an object of the type can hold any `int`. `%v` prints a value
  without a name as a number.
- In the other direction it is an integer as in C: it can be compared, computed
  with and assigned to an integer without a cast. `c + 1` is an `int`.

### 4.3 Constants

An integer constant has the first type of these that can hold it: `int`,
`long`, `unsigned long`; hexadecimal and octal ones can be `unsigned` too. An
octal constant begins with `0o`: `0o755`. C's `0755` is an error, as a number
that begins with a 0 is more often meant to be decimal. The suffixes `U`, `L`
and `UL` ask for an unsigned type, 64 bits, or both, and `LL` is `L`. A
floating constant is a `double`, or a `float` with the suffix `f`.

### 4.4 Formats

The formats of `printf` and `scanf` are C's, with C's lengths: `%ld` for a
`long`, `%zu` for a `size_t`, `%hhx` for a byte. The format of `printf`,
`fprintf`, `sprintf`, `snprintf`, `scanf`, `fscanf` and `sscanf` has to be a
string literal, and the compiler checks it: too few arguments, too many, or one
of a wrong type or size are errors, which say what to write.

| Conversion | Argument | Output |
|---|---|---|
| `%d`, `%i` | an integer of up to 32 bits | its value as an `int`, in decimal |
| `%u`, `%x`, `%X`, `%o` | the same | its value as an `unsigned` |
| `%ld`, `%lu`, `%lx` and the others with `l` | an integer of 64 bits | the same, as a `long` or an `unsigned long`. `ll`, `z`, `j` and `t` are other ways to write the `l` |
| `%hd`, `%hhd`, `%hx`, `%hhx` and the others with `h` or `hh` | an integer of up to 32 bits | its lowest 16 or 8 bits |
| `%f`, `%e`, `%g`, `%a`, also in capitals | `float`, `double` | as in C |
| `%c` | any integer | one character |
| `%s` | `char *`, `signed char *` | the text |
| `%ls`, `%lc` | `wchar_t *`, any integer | wide text and one wide character (section 4.1), as UTF-8 |
| `%p` | any pointer | the address |
| `%n` | the address of an integer, with the length of its size | nothing; stores the number of characters so far |
| `%%` | none | `%` |

Flags, width and precision are those of C, where they have a meaning for the
conversion; an integer of any type can stand for a `*`. The sign is left to
the programmer, as in C: `%d` takes an `unsigned`, and `%x` an `int`. The size
is not, as C prints a part of the number or something else:

```
sums.rkc:9:20: error: '%d' prints an 'int', but its argument is 'long': write '%ld'
```

Four conversions are not C's:

| Conversion | Argument | Output |
|---|---|---|
| `%v` | a number, a `bool`, an enumeration, text, a slice of text or a pointer | the value, by its type |
| `%b`, with the lengths of `%x` | an integer | its bits, in binary |
| `%s` | `char[]`, `signed char[]`: a slice (section 4.6) | its bytes; takes no precision, as it has its length |
| `%s` | `bool` | `true` or `false` |

`%v` needs no length. It prints integers like `%d` or `%lu`, each by its size
and sign, `bool` and text like `%s`, the value of an enumeration as its name,
and other pointers like `%p`. A `float` or `double` appears with as many digits
as it takes to read the same value back, and always as a floating number:
`1.0`, `0.1`, `1.0e21`, `1.0e-7`, `inf`, `-inf`, `NaN`. It takes a width and
the flag `-`, but no precision.

```c
import std;

int main(void)
{
    unsigned long big = 18446744073709551615U;
    float third = 1.0f / 3;
    signed char low = -1;

    printf("%v %v %v %v\n", big, third, true, "text");
    printf("%d %hhx %.3f [%6v]\n", low, low, third, 2.5);
    printf("%lu %zu %x\n", big, sizeof big, low);
    return 0;
}
```

This prints

```
18446744073709551615 0.33333334 true text
-1 ff 0.333 [   2.5]
18446744073709551615 8 ffffffff
```

- A comparison is an `int`, as in C, so `%v` prints 1 or 0 for `a < b`. Write
  `(bool)(a < b)` for `true` or `false`.
- `scanf` takes the address of an integer of the size that the conversion
  names: an `int *` or `unsigned *` for `%d`, a `long *` for `%ld`, a
  `short *` for `%hd`; and a `float *` for `%f`, a `double *` for `%lf`. A
  `bool` cannot be read. It has no `%v` and no `%b`.
- Text that `scanf` reads into an array takes a width that fits, with room for
  the 0 that ends it: `"%15s"` or `"%15[a-z]"` for a `char word[16]`. Without a
  width, or with `"%16s"`, it is an error. `%ls`, `%lc` and `%l[a-z]` read into
  a `wchar_t *`.
- `vprintf`, `vfprintf`, `vsprintf` and `vsnprintf` cannot be checked, nor can
  calls through a pointer to a function that takes a `const char *`. Section
  5.6 has how to declare a function whose format is checked. A function of
  your own with `...` that calls one of them is also the way to use a format
  that is made at run time.

### 4.5 Arrays

`len(a)` is the number of elements of the array `a`, a constant of type
`size_t`.
A pointer has no `len`, nor does a parameter that is written like an array: that
is an error, where C's `sizeof a / sizeof a[0]` is just wrong. A slice
(section 4.6) is what passes an array on together with its length.

An index has to be inside of its array. If it is a constant, the compiler
reports it; otherwise the program checks it when it runs. If it is outside, the
program writes where that was to standard error and ends by `abort`:

```
sums.rkc:12: index 10 is outside of the array, which has 10 elements
```

```c
import std;

void main(void)
{
    int squares[10], sum = 0;

    for (int i = 0; i < len(squares); i++)
        squares[i] = i * i;
    for (const int *p = squares; p < &squares[len(squares)]; p++)
        sum += *p;
    printf("%v\n", sum);
}
```

- What is checked is `a[i]` where `a` is an array: a variable, a member, an
  element of another array, or a string. The size of what a pointer points to
  is not known, so `p[i]`, `*(a + i)`, array parameters and flexible array
  members are not checked.
- `&a[len(a)]`, the address of the end, is allowed as in C.
- An array at the end of a structure that is allocated larger than it is has to
  be a flexible array member, `char text[];`, not `char text[1];`.
- The optimizer leaves out checks that cannot fail, like those of the loop
  above, of `a[i - 1]` where `i` is more than 0, and of loops that count down
  from the length. `--no-bounds` leaves out all that are done when the program
  runs. The code of `std` has none.

### 4.6 Slices

`T[]` is the type of a slice: a part of an array, as the address of its first
element and the number of elements. It is what a function takes that works on
an array of any length, and its indexes are checked like an array's.

```c
import std;

long sum(const int[] numbers)
{
    long total = 0;

    for (size_t i = 0; i < len(numbers); i++)
        total += numbers[i];
    return total;
}

const char[] first_word(const char[] text)
{
    size_t n = 0;

    while (n < text.len && text[n] != ' ')
        n++;
    return text[..n];
}

void main(void)
{
    int squares[10];
    int[] some = squares[2..5];       /* the elements 2, 3 and 4 */

    for (int i = 0; i < 10; i++)
        squares[i] = i * i;
    some[0] = 100;                    /* it is squares[2] */
    printf("%v %v %v\n", sum(squares), sum(some), sum((int[]){ 1, 2, 3 }));
    printf("[%v] has %v bytes\n", first_word("slices of text"),
           len(first_word("slices of text")));
}
```

This prints

```
381 125 6
[slices] has 6 bytes
```

- `T[]` stands where `T *` can: `char[] text`, `const char[] text`, a slice of
  pointers `char *[] names`, a pointer to a slice `char[] *p`, a member, a
  result. After a name, `[]` still makes an array: `int table[] = { 1, 2 };`.
- Unlike `*`, it is a part of the type of all names: `const char[] rest, line;`
  declares two slices, and `int[] *p, a;` a pointer to a slice and a slice.
- An array becomes a slice of all its elements by itself, where it is
  assigned, passed, returned or used to initialize. A string literal becomes a
  `const char[]` of its characters, without the zero at its end. A `T[]` becomes
  a `const T[]`. A pointer does not become a slice, as it does not know how
  many elements there are, nor a slice a pointer: these are written
  `p[0..n]` and `s.ptr`.
- `a[from..to]` is the part of an array, a slice or what a pointer points to
  that begins with the element `from` and ends before `to`. Without `from` it
  begins with the first, without `to` it ends with the last: `a[..]` is all of
  an array as a slice. A pointer has no last element, so it needs `to`. The
  array that a string literal is ends with a zero, and `"ab"[..]` has that too,
  so it is three bytes long; without it, `"ab"` is a slice where one is needed.
  The two sides of a `?` are not such places.
- `s[i]` is an element. The index is checked when the program runs, and so are
  the bounds of a part: the program ends as for an array, with
  `sums.rkc:12: index 10 is outside of the slice, which has 10 elements`.
  `--no-bounds` leaves these checks out too.
- `len(s)` or `s.len` is the number of elements, a `size_t`, and `s.ptr` the
  address of the first. A slice is a value of two words; assigning or passing
  it copies these and not the elements. `(T[]){ ptr, n }` cannot make one, as
  that is an array of two elements: write `ptr[0..n]`.
- `%v` and `%s` print a slice of `char` or `signed char` as text.
- A slice does not own its elements. It is good for as long as the array is,
  and one of a local array must not outlive the function.
- `std::rinka::text` has functions for slices of text (library.md).

### 4.7 What the processor stops

A null pointer that is used, another address that is not memory of the program,
a division by zero and a stack that is full end the program by a signal, as in
C. Before that, it says where, and which calls led there:

```
sums.rkc:21: a null pointer is used
    called from sums.rkc:30
    called from sums.rkc:44, 3 times
    called from sums.rkc:52
```

The other faults read like this:

```
sums.rkc:9: a division by zero
sums.rkc:30: the stack is full: does a function call itself without end?
sums.rkc:35: the address 0x4001cf is written to, and it is in the part of the program that cannot be changed: is it a string literal, or a constant?
sums.rkc:14: in what is called here, a null pointer is used
```

The last is a fault in code that has no lines, such as the library's, with the
line of the program that called it. Two more are what is left of writing past
the end of an array: a pointer that holds text or other bytes is
`an address is used that no memory can have`, and a function whose local array
was written past its end says in its last line that `the function cannot
return, as the place that it was called from is overwritten`.

`abort` lists the calls in the same way,
and so does everything that ends in it: an `assert` that fails, and an index
outside of its array.

- A line that calls itself, or is called in a loop of calls, is listed once
  with the number of times. No more than 24 lines are listed.
- A call that the optimizer has replaced by the code of the function is not
  listed: with `-O0` there is none.
- This costs no time while the program runs, and a few bytes for each of its
  lines and functions.
- A program that handles `SIGSEGV`, `SIGBUS` or `SIGFPE` itself gets them as
  always, and `signal(SIGSEGV, SIG_DFL)` leaves the report out.
- Programs linked with `-glibc` or made with `--freestanding` do not have it.
- Only what the processor does can stop it: the optimizer leaves out the
  reading of a value that nothing needs, and such a reading through a null
  pointer goes unnoticed.

## 5. Functions

Functions are declared and defined as in C.

```c
import std;

int area(int width, int height)
{
    return width * height;
}

void report(const char *what, int value)
{
    printf("%s: %v\n", what, value);
}

void main(void)
{
    report("area", area(3, 4));
}
```

- `()` and `(void)` both say that there are no parameters: `long now(void)`,
  `long now()`.
- `export`, `extern`, `static`, `noreturn` and `nodiscard` stand before the
  type of the result: `export extern noreturn void exit(int status);`.
- The result of a `nodiscard` function has to be used: a call as a statement is
  an error, and `(void)f();` says that it is meant. It is for results that are
  the point of the call or tell that it failed. In `std`, the functions that
  return memory or something else to give back are `nodiscard`, such as
  `malloc`, `fopen`, `open` and `fork`, and a few others, such as `toupper`.
- The result can be of any type but an array, among them pointers and
  structures: `struct node *find(const char *name)`.
- Functions are declared outside of functions. In a block, `Thing t();` is an
  error, as an object is meant there more often than a function.
- `main` returns an `int`, the exit status, or nothing, which means 0. It takes
  no parameters, or `(int argc, char **argv)`. A third one, `char **envp`, is
  the environment, which ends with a `NULL`.

### 5.1 Pointers to functions

They are declared as in C, `int (*f)(int)`, called as `f(3)` or `(*f)(3)`,
and can be `NULL`. A `typedef` makes them easier to read.

```c
import std;

typedef int (*Map)(int);

int twice(int n)
{
    return 2 * n;
}
int square(int n)
{
    return n * n;
}

void apply(Map f, int *v, int n)
{
    for (int i = 0; i < n; i++)
        v[i] = f(v[i]);
}

int (*choose(bool small))(int)        /* returns a pointer to a function */
{
    return small ? twice : square;
}

void main(void)
{
    int (*table[2])(int) = { twice, square };
    int v[] = { 1, 2, 3 };

    apply(choose(false), v, 3);
    printf("%v %v\n", v[2], table[0](v[2]));
}
```

### 5.2 Declarations without a body

`int area(int width, int height);` declares a function that the module defines
elsewhere. Nothing needs that, as the order does not matter (section 1.2), but
code that comes from C can keep its declarations. They have to agree with the
definition. A function that is declared and never defined is an error, unless
it is `extern`: then it is one of another language (section 7).

Definitions in the style before C89, with the types of the parameters behind
the list, do not exist.

### 5.3 static

`static` means what it does in C.

- Before a function or an object of a module, it says that no other file uses
  it. That is so for all that is not exported, so the word changes nothing.
- Before an object in a function, it makes one that exists once and keeps its
  value between calls. Its first value is a constant, or zeros.
- A `const` object in a function whose values are all constant is stored in the
  program too, with `static` or without, and not filled in at each call. So a
  pointer to it stays valid after the function returns. The object itself has
  to be `const`: `const char *const names[]`, not `const char *names[]`.

```c
import std;

int next_ticket(void)
{
    static int last;

    return ++last;
}

const char *month_name(int month)
{
    static const char *const names[] = { "January", "February", "March" };

    return month >= 1 && month <= 3 ? names[month - 1] : "later";
}

void main(void)
{
    next_ticket();
    printf("%v %v\n", next_ticket(), month_name(2));
}
```

### 5.4 defer

`defer` and a statement run that statement when control leaves the block, in
whatever way: at its end, or by `return`, `break`, `continue` or `goto`. So what
has to be undone can stand next to what does it.

```c
import std;

int first_line(const char *path)
{
    FILE *f = fopen(path, "r");
    char line[80];

    if (!f)
        return -1;
    defer fclose(f);
    if (!fgets(line, len(line), f))
        return 0;                     // closes f
    printf("%s", line);
    return (int)strlen(line);         // closes f, too
}

void main(void)
{
    defer puts("last");
    defer
    {
        for (int i = 0; i < 3; i++)
            printf("%v ", i);
    }
    printf("%v\n", first_line("/there/is/no/such/file"));
}
```

This prints `-1`, then `0 1 2 last`.

- Several statements run in the reverse order. One counts from where it stands:
  leaving the block before it does not run it.
- `return` finds its value first. What is deferred cannot change it any more.
- The variables in the statement have the values that they have when it runs.
- In a loop, the block ends with each round.
- `defer` stands directly in a block, not as the only statement of an `if` or
  behind a label.
- The deferred statement cannot be a declaration, or leave itself by `return`,
  `goto`, or a `break` or `continue` for something around it.
- Nothing can jump into a block past a `defer`: neither `goto` nor a `case`.
- `exit`, `abort` and `longjmp` do not leave blocks, so nothing deferred runs.

### 5.5 Mistakes that C allows

These are errors in RinkaC, because they are rarely meant. The right column is
how to say that they are.

**Statements and conditions**

| Error | Meant after all |
|---|---|
| `if (x); { ... }`: a `;` as all that belongs to an `if`, `else`, `switch` or loop | `{}` |
| a statement after an `if`, `else` or loop without braces that is indented like the one statement that belongs to it, or stands in its line | braces around both, or the indentation that says what happens |
| `if (a) if (b) x(); else y();`: an `else` after two `if`s without braces | braces |
| `if (x = 3)`: an assignment as a condition | `if ((x = 3))` |
| a `case` that goes on in the next one | `fallthrough;` before that `case` or `default` |
| `defualt:` in a `switch`: a label that no `goto` names | `default:` |
| a function with a result whose end can be reached, or that has a `return;` without a value | a `return` with the value |
| `x == 1 \|\| 2`, `x && 4`: a written number other than 0 and 1 as an operand of `\|\|` or `&&` | the comparison, or `&` |
| `n == 1 \|\| n == 2 \|\| n == 1`, or the condition of an `if` again after its `else`: a condition that is there already | the other one that was meant |
| `n != 1 \|\| n != 2`, `c < '0' && c > '9'`, `if (n >= 50) ... else if (n >= 80)`: comparisons with constants of which one is always true, or that cannot both be | `&&`, `\|\|`, another order |
| `if (next)` for a function, `if (p->name)` for an array: an address that is always there; a string literal is fine, as in `assert(n > 0 && "why")` | `next()`, `p->name[0]` |
| `while (i < n) { sum += a[i]; }`: a loop whose condition reads only local variables, none of which the loop changes, and that has no other way out | the missing `i++`; `for (;;)` if it is meant to go on |
| `for (i = 0; i < n; i--)`: a variable with a sign that the loop moves away from its end, and that nothing else in it changes or leaves | `i++` |
| `x == 3;`, `f;`: an expression whose value is all that it has | `(void)(x == 3);` |
| `x == f();`, `*p++;`: an operator whose result nothing uses, though its operands do something | `x = f();`, `p++;`, or `(void)` |
| `malloc(n);`: a call of a `nodiscard` function whose result is not used | `(void)malloc(n);` |
| `x = 1,` at the end of a line of a statement, or `int n = 0,` before a line that is a statement: a `,` where a `;` is probably meant | the `;`, or the rest on the same line |

**Operators and numbers**

| Error | Meant after all |
|---|---|
| `x & 1 == 0`, `1 << n + 1`, `a \|\| b && c`: a comparison beside `&`, `^` or `\|`, a sum beside a shift, `&&` beside `\|\|` | parentheses |
| `0 < x < 5`, `a == b == c` | `0 < x && x < 5`, or parentheses |
| `!a == b`: a `!` that negates only the left side of a comparison | `!(a == b)`, or `(!a) == b` |
| `!flags & 4`: a `!` that negates only the left side of `&` | `!(flags & 4)`, or `(!flags) & 4` |
| `~(a == b)`, `~done` for a `bool`: a `~` that is never 0; and `done--` | `!done`; `~(int)done` |
| `x =- 1;`: `=-` or `=+` with a space after the sign | `x -= 1;`, or `x = -1;` |
| `2 ^ 8`, `10 ^ 3`: numbers written in decimal, for a power | `(long)1 << 8`, `1e3`; `0x2 ^ 8` |
| `x == x`, `x = x;`: a variable compared with itself, or assigned to itself | parentheses, `x == (x)`, if that is meant |
| `u >= 0`, `c < 256`, `c == EOF` with an unsigned `u` and a `char c`: a comparison with a number that no value of the type makes true, or none makes false | a wider type; for the bits, `u == (unsigned)-1` |
| `x == NAN`, `f == 0.1` with a `float`, `b == 2` with a `bool`: what is never equal | `isnan(x)`, `f == (float)0.1` |
| `n / 0`, `n << 40`: a division by the constant 0, or a shift by a constant that is not less than the number of bits | |
| `char k = 300;`: a constant that does not fit | `(char)300` |
| `int n = strlen(s);`, `int n = 2.5;`: a value that may lose a part where it is converted (section 4) | a cast |
| `long us = 24 * 60 * 60 * 1000000;`: constants of a signed type whose result does not fit into it | `(long)24 * 60`...; `(unsigned)24 * 60`... to wrap around |
| `unsigned long bit = 1 << n;`, `unsigned long v = b0 \| b3 << 24;` with bytes: a shift that is done in 32 bits, where its result may not fit, and made wider only then | `(unsigned long)1 << n`, `(unsigned long)b3 << 24` |
| `double mean = sum / count;`, `0.5 * (n / 2)`: a division of integers, whose result has no fraction, where a floating number is wanted | `(double)sum / count`, or `(double)(sum / count)` |
| `Color c = n;`: an integer as the value of an enumeration (section 4.2) | a cast |

**Memory, arrays and text**

| Error | Meant after all |
|---|---|
| `int n; ... use(n);`: a variable that may be read before it has a value | a value where it is declared |
| `Text t; text_puts(&t, "a");`: a structure of `std` that starts as zeros, such as `Text`, `Arena`, `pthread_mutex_t` and `sem_t`, or a member of that type, given to one of its functions without having been set | `Text t = { 0 };`, or `pthread_mutex_init(&lock, NULL);` |
| `free(p); puts(p);`, `for (p = head; p; p = p->next) free(p);`: a variable that is used after it was given to `free`, `fclose`, `pclose` or `closedir` on every way there | `next = p->next;` before it |
| `defer free(p); return p;`: what a `defer` ends before the caller gets it | |
| `free(&n);`, `free(line)` for an array: what `malloc` has not given | |
| `Item *p = malloc(sizeof(Item *));`: a block of a known size that has no room for what the pointer points to, also of `need`, `grow`, `arena_alloc` or `map_add` | `sizeof *p`; a cast, `(Item *)malloc(8)`, if a part is enough |
| `p = malloc(n); p[n] = 0;`: an element after the end of the block, while nothing has changed `p` or `n` | `malloc(n + 1)` |
| `p = malloc(strlen(s)); strcpy(p, s);`, and the same with `strcat` and more texts: no room for the 0 that ends the text | `malloc(strlen(s) + 1)`, or `strdup` |
| `return` of the address of a local object, or of a slice of a local array | |
| `for (i = 0; i <= 5; i++) a[i] = 0;` with an `int a[5]`: an index that is outside of the array in the last round, if every round uses it and nothing else ends the loop | `i < len(a)` |
| `memset(p, 0, sizeof p)`: the size of a pointer as an argument beside the pointer | `sizeof *p`, or `sizeof(T *)` |
| `sizeof p / sizeof p[0]` with a pointer `p` | an array, or a slice and `len` |
| `sizeof a` of a parameter `int a[]`, which is a pointer | a slice `int[] a` and `len(a)` |
| `a == b` with two arrays: a comparison of their addresses | `memcmp` |
| `s == "abc"`: a comparison with the address of a literal | `strcmp`, or a cast |
| `strchr("KQkq", c) - "KQkq"`: a distance from a literal, which is another object wherever it is written | a name for the text: `const char *const RIGHTS = "KQkq";` |
| `char *p = "abc";`: a pointer through which a string literal could be changed | `const char *`, or an array |
| `{ "one", "two" "three" }`, `{ 1.0, 2.5 -3.5 }`: in a list, two strings side by side, or a `-` with a space only before it: a `,` is probably missing | the `,`, or `("two" "three")`, `2.5 - 3.5` |

**Calls of the library**

| Error | Meant after all |
|---|---|
| `fgets(line, 100, f)` for a `char line[80]`, `memset(a, 0, 32)` for an `int a[4]`, `strcpy(line, "...")` with a longer text: a whole array without room for the bytes that a function of the library is told to write; a function for bytes may go on into the next rows and members, as `memset(grid[0], 0, sizeof grid)` does | the size of the array, as `sizeof(line)` |
| `scanf("%s", word)` for a `char word[16]`: text of any length read into a whole array, or a width that leaves no room for the 0 | the width that fits, `"%15s"` |
| `sprintf(a, "%s,", a)`, `strcpy(a, a)`; and `sprintf` into an array that is too short for any result | another array; `text_printf` |
| `strcmp(s, t) == 1`, `isalpha(c) == true`: a comparison with one number of a result that can be any but 0 | `strcmp(s, t) > 0`, `isalpha(c)` |
| `fopen(name, "rw")`, `open(name, O_CREAT)`, `fseek(f, SEEK_END, 0)`, `strncat(a, s, sizeof a)`, `strftime(..., "%H:%m", t)`, `execl("/bin/ls", "ls")` without a `NULL` at the end: arguments that the function of the library cannot do anything sensible with | what the message says |

- Several labels in a row, `case 1: case 2:`, need no `fallthrough`. It is a
  statement in the block of the `switch`, directly before the next label.
- `main` can end without a `return`, which means 0.
- The compiler finds the end of a function reachable unless there is a `return`,
  a loop without an end, or a call of a `noreturn` function on every way there.
  A `switch` counts only if it has a `default`, also one over an enumeration,
  whose objects can hold other numbers.
- A negative constant fits into an unsigned type if its bits do:
  `unsigned all = -1;`.
- A string that goes on in the next line of a list is one string, as it is
  meant to be, except in an array: there the next line can as well be the next
  element, so parentheses have to say that it is one.
- A `-` behind a conversion, as in `{ 1, (int) -3 }`, is a sign and subtracts
  nothing, so it is left alone.
- `!a == b` and `!a & b` are fine where the right side is a truth as well: a
  `bool`, another `!`, a comparison.
- A comparison that is always true, or never, is an error for a number that
  is written there: `c < 256`. A named constant is left alone in `<`, `<=`,
  `>` and `>=`, as it may be another number tomorrow, but not in `==` and
  `!=`: a `char` equals neither -1 nor `EOF`, whatever their names.
- The compiler follows each local variable through the function: it has a
  value after an assignment on every way to where it is read. That is checked
  for the numbers, pointers and enumerations whose address is not taken;
  arrays, structures and what `&x` hands to other code are left alone, and so
  is a `volatile` variable.
- What a variable points to counts as freed only if it is on every way to where
  the variable is read, and until something is assigned to the variable.
  Comparing it, as in `if (p == NULL)`, is left alone.
- Conditions count as the same if they are written with the same words, call no
  function, assign nothing and read nothing `volatile`. In `<`, `<=`, `>` and
  `>=`, again, only a number that is written there counts, and no named
  constant.
- A local variable that is never used gets a warning: `'n' is never used`; one
  that the function only assigns to gets `'n' is assigned to, but never read`. A
  function or an object of a module that is not exported and that the program
  never names gets the first as well. Constants are left alone, as they often
  come as a set of which not all are needed. A statement that stands behind a
  `return`, `break`, `continue` or `goto` of its block, and has no label or
  `case` in it, gets one too: `this is never reached`. So do a statement before
  the first `case` of a `switch` and a label that no `goto` names.

```c
import std;

int days(int month, bool leap)
{
    switch (month)
    {
    case 2:
        if (leap)
            return 29;
        return 28;
    case 4: case 6: case 9: case 11:
        return 30;
    default:
        return 31;
    }
}

size_t blanks(const char *s)
{
    const char *p;

    for (p = s; *p == ' '; p++) {}
    return p - s;
}

void main(void)
{
    int low = -1;

    if (low < strlen("abc"))          // by value: true
        printf("%v %v\n", days(2, true), blanks("  x"));
}
```

### 5.6 Own formats, and where a call is

A parameter of the type `Format`, followed by `...`, takes a format that the
compiler checks as it does `printf`'s. Within the function it is a
`const char *`, to be passed to `vprintf` and the like: `%v` has become a
conversion that those know.

`here()` is the address of a `Location`, which says where in the source it
stands. A parameter that is declared `const Location *name = here()` is left out
in calls and says where the call is. It is the only default value there is.

```c
import std;

typedef enum { INFO, WARNING } Level;

void log(const Location *at = here(), Level level, Format format, ...)
{
    va_list ap;

    printf("%s:%v: %s: %v: ", at->file, at->line, at->function, level);
    va_start(ap, format);
    vprintf(format, ap);
    va_end(ap);
    printf("\n");
}

void main(void)
{
    double load = 0.75;

    log(INFO, "%v of %v", load, "the disk");
}
```

This prints the name of the file, then `:20: main: INFO: 0.75 of the disk`.

- `Location` has the members `file`, `line` and `function`. All are constants
  of the program, so the address can be kept.
- Through a pointer to the function, the argument has to be written:
  `f(here(), INFO, "...")`.

### 5.7 The order of evaluation

An expression is evaluated from left to right. C leaves the order open, so
that `f(i++, i++)`, `a[i] = i++` or `next() - next()` can mean one thing to one
compiler and another to the next one, or to the same one with other options. In
RinkaC they mean one thing:

- The left operand of an operator is evaluated before the right one.
- In a call, the function comes first, then the arguments in their order.
- In an assignment, the place on the left is found first, then the value on
  the right. `a += b` finds the place of `a` once, reads it, and then evaluates
  `b`.
- The elements of an initializer and of a compound literal are evaluated as
  they are written.
- `i++` and `i--` change `i` at once, not at some later point.
- `&&`, `||`, `?:` and `,` are as in C: the left operand first, and of the
  others only what is needed.

```c
import std;

int count;

int next(void)
{
    return ++count;
}

void main(void)
{
    int a[4] = { 0 }, i = 0;

    a[i] = i++;                       // a[0] = 0, and i is 1
    a[i++] = i;                       // a[1] = 2
    i = i++ * 10 + i;                 // 2 * 10 + 3
    printf("%v %v %v\n", a[0], a[1], i);
    printf("%v %v %v\n", next(), next(), next() - next());
}
```

This prints `0 2 23` and `1 2 -1`.

What threads do at the same time has no order: see section 9.3.

## 6. No preprocessor

A line that starts with `#` is an error. So `#include`, `#define`, `#if`,
`__FILE__` and `__LINE__` do not exist; section 5.6 has what replaces the last
two. Comments are `/* */` and `//`. A
backslash at the end of a line joins it with the next, as in C89; there are no
trigraphs. Names, numbers and signs are ASCII; a string or a comment can hold
any bytes, such as UTF-8. Lines end in `\n` or `\r\n`, and a file may begin
with the byte order mark of UTF-8. In place of macros:

| Instead of | Write |
|---|---|
| `#include "m.h"` | `import m;` |
| `#define N 10` | `const int N = 10;` or an `enum` |
| `#define MAX(a, b)` | a function; small ones are expanded in place within a program |
| `#if` | an `if` on a constant, or another file for the module |
| `#if` ... `#error` | `static_assert` |
| include guards, declarations ahead of use | nothing |

### 6.1 Constants

An object that is declared `const`, has arithmetic or pointer type, is not
`volatile`, and is initialized with a constant expression **is a constant
expression**, at file scope and in blocks. It can be an array size, a `case`
label, the width of a bit-field, the value of an enumeration constant, or part
of an initializer at file scope. It is an object too, and has an address.

A pointer is such a constant also when it holds an address: of a string, an
object of the module or a function. So a table can name what another constant
names:

```c
import std;

const char *const GREETING = "hello";
const char *const WORDS[] = { GREETING, "world" };

void main(void)
{
    printf("%s %s\n", WORDS[0], WORDS[1]);
}
```

```c
import std;

const int ROWS = 4;
const int CELLS = ROWS * 8;
const double HALF = 0.5;
double weights[CELLS] = { HALF, HALF / 2 };

int main(void)
{
    const int LAST = CELLS - 1;

    switch (31)
    {
    case LAST: printf("%lu %g\n", len(weights), weights[1]);
    }
    return 0;
}
```

### 6.2 Operations of std

Some macros of C89's library do what no function can. In RinkaC they are
operations known to the compiler, and items of `std` like all others:

| Operation | Meaning |
|---|---|
| `va_start(ap, last)`, `va_arg(ap, type)`, `va_copy(to, from)`, `va_end(ap)` | variable arguments |
| `offsetof(type, member)` | the offset of a member |
| `len(array)` | the number of its elements (section 4.5) |
| `assert(expression)` | stops the program with a message if the expression is 0; with `--no-assert` it is not evaluated |
| `errno` | the last error, a modifiable `int` |

## 7. Other languages

An item declared `extern` has C's linkage: its name in the object file is the
plain name, and it is the same thing in every module and in C code. All other
items have names that contain their module, which C cannot refer to.

```c
import std;

extern long labs(long n);             /* exists elsewhere: C's labs */

/* C code can call this as `long rinka_twice(long)` */
extern long rinka_twice(long n)
{
    return 2 * n;
}

int main(void)
{
    printf("%ld\n", rinka_twice(labs(-4)));
    return 0;
}
```

- `extern` before a function's body or an initialized object defines it.
- `extern` without them only declares it. If there is an `extern` declaration,
  a definition without the word is `extern` too.
- `main` of the root module is always C's `main`.
- Types, structures, calling conventions and variable arguments are those of the
  System V ABI, the same as gcc's. As C's plain `char` has a sign there, text
  above 127 looks different to each side.

Give C objects and libraries to the compiler with the program:
`rinkac -o x main.rkc other.o -Lsomewhere -lz`. Libraries that need glibc need
`-glibc`, and with it `-l` finds shared libraries too. One that has no
`libNAME.so`, as on a system without the package for developers, is named by its
file: `-l:libSDL2-2.0.so.0`. `rinkac -c main.rkc` makes an object that gcc can
link. If it prints a `float` or `double` with `%v`, gcc needs `libtext.a` from
the directory of RinkaC's library as well.

A short function of the library that only computes with its arguments, as
`isdigit` or `abs`, is expanded where it is called, like a small function of
the program; one of `std::rinka`, as `text_putc`, also if it uses memory, as no
other library has it. With `-glibc`, also beside `-c`, they are calls: of
glibc's, where it has the function.

`memcpy` of a constant number of bytes, up to 64, is no call either, nor is
`memset` of as many to a constant. So `memcpy(&v, p, sizeof v)`, which reads a
number from any place in memory, whatever is there otherwise, is one
instruction, and `memset(&record, 0, sizeof record)` a few. `-O0` leaves all of
this out.

### 7.1 C headers

`rinkabind` turns the headers of a C library into a module:

    rinkabind zlib.h --with zconf.h -o zlib.rkc

```
import std;
import zlib;

module zlib "zlib.rkc";

void main(void)
{
    printf("%s, %v\n", zlibVersion(), Z_BEST_COMPRESSION);
}
```

    rinkac -glibc -o x main.rkc -lz

- The module has the functions and objects of the header, the types that they
  need, also those of other headers, and as constants all macros whose value is
  one: numbers, text, and casts of these.
- What other headers declare is left out, unless they are in a directory of the
  library's own, as with `X11/Xlib.h`, or `--with` names them.
- A comment at the end of the module lists what is missing: macros with
  parameters, functions that the header defines itself, and the few things that
  RinkaC has no type for, such as `long double`.
- Declarations read as in the header: `struct z_stream_s`, its `typedef`
  `z_stream`, `int (*compare)(const void *, const void *)`. A tag, a member
  or a parameter whose name is a word of RinkaC gets a `_` at the end. A
  function, an object or a constant with such a name is listed as missing:
  the library knows the first two by their names.
- gcc's vectors of 16 bytes, among them `__m128`, `__m128d` and `__m128i`, are
  vectors (section 9.4).
- What the header says about the layout is said in RinkaC's way: `packed`,
  `alignas`. A structure that RinkaC cannot describe has a member `bytes` in
  place of its own, and the right size.
- A function that C declares with the attribute `format(printf)` has a `Format`.
- The result is meant to be read, and can be edited. `rinkabind` needs a C
  compiler for its preprocessor: `cc`, or what the variable `CC` names. The
  program that uses the module does not.

### 7.2 C source

`rinkaport` turns C into RinkaC:

    rinkaport -o prog.rkc prog.c          # one file
    rinkaport -o new -I include src/*.c  # a program or a library of several

- One file becomes one, with what its own headers have. Several become a module
  each, in a directory: a header goes to the C file of its name, or is a module
  of its own. Each imports what it uses, and exports what others use. The file
  with `main` is the one to compile; there can be more than one of these.
- Macros whose value is a constant become constants. All others, with parameters
  or without, are expanded where they are used, and the first of them listed at
  the end. Of `#if` only that remains which counts here, or with
  `-D NAME=VALUE`.
- Comments stay, the layout is that of `rinkafmt`, and `import std;` stands for
  the headers of C and POSIX. Another header of the system needs a module from
  `rinkabind`.
- At the end it asks `rinkac`, puts in `fallthrough;` where that is missing,
  gives zero to objects that C may read before they have a value, and prints
  the errors that are left. These are questions that C did not ask: does the
  number always fit, and who changes this text? No cast is added for you.
- `--extern` is for a program that is turned into RinkaC file by file: functions
  and objects keep the names that C code knows, so what
  `rinkac -glibc -c -o a.o a.rkc` makes is linked in place of the object of
  `a.c`.
- Attributes keep their meaning: `cleanup` becomes `defer`, `aligned` is
  `alignas`, `warn_unused_result` is `nodiscard`, and `vector_size(16)` makes a
  vector (section 9.4). If one that matters has to be left out, the tool says
  so.
- `__m128`, `__m128d` and `__m128i` are vectors too. The functions of their
  headers, `_mm_add_ps` and the like, are left for you: most are an operator
  or in `std::rinka::vectors`, and the others are `asm`.
- Of what only gcc has, `({ ... })` becomes statements in front of the one that
  uses it, with an `if` where only one case may do them; `typeof` becomes the
  type; `a ?: b` and names given by `asm("name")` are written out.
- `_Atomic` is no type here: the functions `atomic_load`, `atomic_store` and so
  on are atomic, and they are what C's forms with a memory order become. A
  plain use, as in `n++`, no longer is, so the tool says where the word was.
- `-f` writes over files that exist. `rinkaport -h` lists all options.

Most of a C program stays as it is: its types, its declarations, `static`, its
structures with their tags, and its formats. What changes, for those who do it
by hand:

| C | RinkaC |
|---|---|
| `#include <stdio.h>` and all others | `import std;` |
| `#define` | a constant or a function, see section 6 |
| declarations of functions ahead of use | nothing: they can stay, and say nothing new |
| `017` | `0o17` |
| `while (*p++ == ' ') ;` | `while (*p++ == ' ') {}` |
| a `case` that goes on in the next one | `fallthrough;` at its end |
| `T items[1];` at the end of a structure that is made longer | `T items[];`, and `sizeof` no longer counts the first |
| `long double` | `double` |
| `inline`, `register` | nothing |

Two things mean something else afterwards, without a message, so look for them
while it is still C: `gcc -funsigned-char` shows whether the program works with
the first, and `gcc -Wsign-compare` lists the places of the second.

- `char` has a sign in most C compilers, and none here. `c < 0` is never true
  then, and `(unsigned char)c` is no longer needed.
- `-1 < 1u` compares the values, so it is true. In C it is false.

Also look twice at these:

- `n = x;` that can lose bits needs a cast. Where one is missing, ask whether
  the number always fits.
- A `const` that is missing for a parameter is noticed where a string literal is
  passed.
- An index outside of an array stops the program. This is where the `[1]` above
  shows itself.

It is less than it looks like. After `rinkaport`, zlib 1.3.1 needs a cast in 22
places and `const` in 3 declarations; Lua 5.1.5 needs a shift done in 64 bits, a
function for the one format that it puts together while it runs, two arrays
`[]`, and one line indented as its `if` means it. Both then do the same as when
gcc compiles them. What `rinkaport` cannot translate are `asm` with operands, a
`({ ... })` in the last part of a `for`, functions that run before `main`, and
jumps into a loop. `long double` becomes `double`, and a structure without
members gets one. `checked_add` leaves the object as it is when the result is
too large, where gcc's `__builtin_add_overflow` stores the part that fits;
rinkaport says where it found that.

`#ifdef` can ask for what C has as macros, such as `MAP_STACK` or `SYS_futex`,
if `std` has it too. Of the other names rinkaport lists those that are defined
nowhere, as what depends on them is left out.

## 8. From C99 and C11

These work as they do there, except where it says otherwise:

| Feature | Notes |
|---|---|
| `// comment` | |
| declarations after statements | a label still needs a statement after it |
| `for (int i = 0; ...)` | |
| `{ .x = 1, [3] = 5 }` | designated initializers, also `.a.b[2] = 1` |
| `{ n, f(x) }` for local variables | the values need not be constant |
| `(Point){ 1, 2 }` | compound literals |
| `struct { int a; union { int b; float c; }; }` | anonymous structures and unions, without a name |
| `struct { int n; char data[]; }` | flexible array members |
| a comma after the last enumerator | |
| `bool`, `true`, `false` | keywords; every value but 0 becomes 1. `true` and `false` have type `bool` |
| `long long`, `5LL` | another name for `long` (section 4) |
| `int32_t`, `uint8_t`, `intptr_t`, `SIZE_MAX` | the names of `<stdint.h>`, in `std` |
| `static_assert(constant, "text");` | a keyword; the text can be left out. Allowed among a module's items, in blocks and in structures |
| `noreturn void f(void);` | a keyword. A `return` in the function is an error, and so is an end that can be reached |
| `__func__` | the function's name, without its module |
| `0x1.8p3` | hexadecimal floating constants |
| `"\u20ac"`, `"\U0001f600"` | characters by their number, in text only and not in names |

```c
import std;

typedef struct
{
    const char *name;
    union
    {
        struct { int w, h; };
        double radius;
    };
} Shape;

static_assert(sizeof(int) == 4, "an int has 32 bits");

int area(Shape s)
{
    return s.w * s.h;
}

int main(void)
{
    int total = 0;

    for (int i = 1; i <= 3; i++)
        total += area((Shape){ "box", .w = i, .h = 2 });   // 2 + 4 + 6
    bool even = total % 2 == 0;
    printf("%s: %d %d\n", __func__, total, even);
    return 0;
}
```

- If an initializer gives a value to the same part twice, the later one counts.
  A part of a structure that already has a value as a whole can be replaced
  alone: in `{ .a = f(), .a.x = 1 }` the rest of `a` is what `f` returned.
- A compound literal in a function lives as long as a local variable; at file
  scope, it lives as long as the program.
- Members of an anonymous structure or union are members of the one around it.
- A flexible array member cannot be initialized.

Not part of RinkaC: C89's `auto`, `register` and `gets`, and of later C,
`long double`, variable-length arrays, `inline`, `_Generic`, complex numbers,
and the spellings `_Bool`, `_Static_assert`, `_Noreturn`, `_Alignas` and
`_Atomic`. Section 9 has threads, atomic operations, alignment and `restrict`.

## 9. Close to the machine

### 9.1 Layout

| Written | Meaning |
|---|---|
| `packed struct S { ... };`, `packed union` | no space between the members, and an alignment of 1 |
| `alignas(64) char buffer[4096];` | an object or a member with at least this alignment: a power of 2, or a type |
| `alignof(type)` | the alignment of a type |
| `int *restrict p` | a promise, for a parameter: while the function runs, what it changes through `p` is only accessed through `p` |

```c
import std;

typedef packed struct
{
    char kind;
    unsigned size;
} Header;

typedef struct
{
    alignas(64) long value;            // each in a cache line of its own
} Counter;

void add(float *restrict to, const float *restrict from, size_t n)
{
    for (size_t i = 0; i < n; i++)
        to[i] += from[i];
}

void main(void)
{
    float a[2] = { 1, 2 }, b[2] = { 3, 4 };

    add(a, b, len(a));
    printf("%v %v %v\n", sizeof(Header), sizeof(Counter), a[1]);
}
```

A packed structure has no bit-fields. The address of one of its members may not
be a multiple of the size of the member's type, which this processor allows, but
code in other languages may not expect.

### 9.2 Assembly

`asm` puts instructions into a function. After their text come, in any order,
the registers they use, each by its name:

| Written | Meaning |
|---|---|
| `%rcx = value` | the register holds this value before |
| `object = %rax` | the object gets what the register holds afterwards |
| `%rdx` | the instructions change the register |

```c
import std;

unsigned long product(unsigned long a, unsigned long b, unsigned long *high)
{
    unsigned long low;

    asm("mulq %rcx", %rax = a, %rcx = b, low = %rax, *high = %rdx);
    return low;
}

void main(void)
{
    unsigned long high, low = product(1l << 40, 1l << 30, &high);

    printf("%v %v\n", high, low);
}
```

- The text is in the AT&T syntax. Several instructions are separated by `;` or
  stand in strings of their own, with commas between them.
- An integer or a pointer goes into an integer register, and a `float`, a
  `double` or a vector (section 9.4) into `%xmm0` and its like. A value goes into its register as into
  an object of that size (section 4): an `int` becomes wider for `%rax`, and a
  `long` needs a cast for `%eax`. An object gets the register of its own size:
  `%eax` for an `int`, `%al` for a `char`. `%rsp` and `%rbp` belong to the
  compiler.
- The compiler assumes that the instructions may read and write all of the
  memory, and change the flags. It never leaves them out or moves them past
  each other.
- Labels are numbers, `1:`, with `1b` and `1f` for the one before and after.

### 9.3 Threads

`std::posix::threads` has the threads, mutexes and conditions of POSIX. The
language has what they need:

- **`thread_local int depth;`** outside of functions is an object of which every
  thread has its own, with the initial value, which has to be constant.
  `errno` is one.
- **Atomic operations** work on ordinary integers, `bool`s, enumerations and
  pointers:

| Operation | Result |
|---|---|
| `atomic_load(p)` | the value of `*p` |
| `atomic_store(p, v)` | none |
| `atomic_exchange(p, v)` | the old value |
| `atomic_compare_exchange_strong(p, &expected, v)` | `true` if `*p` was `expected` and is now `v`; if not, `expected` is now the value |
| `atomic_compare_exchange_weak(p, &expected, v)` | the same |
| `atomic_fetch_add(p, n)`, also `_sub`, `_and`, `_or`, `_xor` | the old value |
| `atomic_fence()` | none |

All threads see all atomic operations in one order, C's
`memory_order_seq_cst`. There are no weaker ones.

```c
import std;

int total;
thread_local int own;

void *count(void *times)
{
    for (int i = 0; i < *(const int *)times; i++)
        own++;
    atomic_fetch_add(&total, own);
    return NULL;
}

void main(void)
{
    pthread_t threads[4];
    int times = 1000;

    for (int i = 0; i < len(threads); i++)
        pthread_create(&threads[i], NULL, count, &times);
    for (int i = 0; i < len(threads); i++)
        pthread_join(threads[i], NULL);
    printf("%v %v\n", total, own);              // 4000 0
}
```


### 9.4 Vectors

A vector is 16 bytes of numbers of one type that are a single value. The
processor has registers for them, and instructions that work on all the numbers
of one at once: those of SSE2, which every x86-64 has. `vector` before the type
of the elements makes a vector of what would be an array:

```
typedef vector float Quad[4];
vector unsigned char bytes[16];
```

| Elements | Their type |
|---|---|
| 16 | `signed char`, `char` |
| 8 | `short`, `unsigned short` |
| 4 | `int`, `unsigned`, `float` |
| 2 | `long`, `unsigned long`, `double` |

- A vector is assigned, passed to a function and returned as a whole, like a
  number, and a register holds it. `sizeof` is 16, and so is `alignof`.
- It is initialized like an array: `Quad v = { 1, 2, 3, 4 };`, and `{ 0 }` is
  all zeros. `(Quad){ x, y, z, w }` is a vector of four numbers.
- `v[i]` is one element, and `len(v)` their number. The index is checked as
  that of an array is (section 4.5). Reading `v[2]` costs one to three
  instructions. Assigning to an element, or an index that is not a constant,
  takes the vector through memory: build vectors as a whole where it matters.
- A vector is read and written at any address. `*(Quad *)&a[i]` is the four
  `float`s from `a[i]` on, wherever they are: only the vectors that the
  compiler places itself are at multiples of 16.
- `vector` is a word only here, before the type of the elements. Elsewhere it
  is a name like any other.

The operators work on each element, and give a vector of the same type:

| Operator | Elements | Instructions |
|---|---|---|
| `a + b`, `a - b` | all | 1 |
| `a * b` | `float`, `double`, 16 bits | 1 |
| | 32 bits | 7 |
| `a / b` | `float`, `double` | 1 |
| `-a` | all | 1 |
| `a & b`, `a \| b`, `a ^ b`, `~a` | integers | 1 |
| `a << n`, `a >> n` | integers of 16, 32 and 64 bits, but for `>>` not `long` | 1 |
| `a == b`, `a != b` | all but integers of 64 bits | 1 or 2 |
| `a < b`, `a <= b`, `a > b`, `a >= b` | the same | 1 or 2; 3 or 4 without a sign |

- The two operands are vectors of one type. **A number is taken for each
  element**: `v * 0.5f` halves all four. It is converted to the type of the
  elements as in an assignment.
- `n` in a shift is a number, and all elements are shifted by it.
- **A comparison gives a vector of integers** with a sign, of the size of the
  elements: -1 where it is true, all bits 1, and 0 where it is false. It is no
  condition: `if (a == b)` is an error, and `vector_signs` below says how many
  were true.
- **What SSE2 has no instruction for is an error**, not slower code: integers
  are not divided, bytes are not multiplied or shifted. The one exception is
  the product of 32-bit integers, which is common.
- **A cast between two vector types keeps the bits**: `(Ints)v` is the same 16
  bytes as four `int`s. `vector_convert` converts the numbers. **A cast of a
  number** is the vector that has it in every element: `(Quad)1.0f`. Vectors of
  different types do not mix without a cast.

`std::rinka::vectors` has what the operators cannot say. The compiler puts
their instructions in place of the call:

| Operation | Result | Elements |
|---|---|---|
| `vector_min(a, b)`, `vector_max(a, b)` | the smaller, the larger of each pair | all but integers of 64 bits |
| `vector_sqrt(v)` | the square roots | `float`, `double` |
| `vector_choose(m, a, b)` | the bits of `a` where those of `m` are 1, and of `b` where they are 0; `m` is what a comparison gives | all |
| `vector_signs(v)` | an `int` with the highest bit of each element, that of `v[0]` as bit 0 | all |
| `vector_order(v, 3, 2, 1, 0)` | the elements with these numbers, here backwards | 2 or 4 |
| `vector_convert(v, T)` | the numbers of `v` as a vector of type `T`, towards zero if they become integers | `int`, `float`, `double` |

- A number is taken for each element here too: `vector_max(v, 0.0f)`.
- One instruction each, except: `vector_choose` is 3, `vector_signs` of
  16-bit elements 3, and `vector_min` and `vector_max` of integers other than
  `char` and `short` 4 to 6.
- If a `float` or `double` is not a number, `vector_min` and `vector_max` give
  the second of the pair.
- `vector_convert` between a vector of four and one of two converts the first
  two, and the others are 0.
- `lowest_bit(vector_signs(a == b))` is the number of the first element that is
  equal, and `vector_signs(a == b) == 15` asks whether all four are.

```c
import std;

typedef vector float Quad[4];
typedef vector char Bytes[16];

/* The sum of the products; n is a multiple of 4. */
float dot(const float *a, const float *b, size_t n)
{
    Quad sum = { 0 };

    for (size_t i = 0; i < n; i += 4)
        sum = sum + *(const Quad *)&a[i] * *(const Quad *)&b[i];
    return sum[0] + sum[1] + sum[2] + sum[3];
}

/* Where c is in the 16 bytes at p, or -1. */
int find(const char *p, char c)
{
    return lowest_bit((unsigned)vector_signs(*(const Bytes *)p == c));
}

void main(void)
{
    float a[8] = { 1, 2, 3, 4, 5, 6, 7, 8 }, b[8] = { 8, 7, 6, 5, 4, 3, 2, 1 };
    Quad v = { -1.5f, 4.0f, 0.25f, 9.0f };

    v = vector_sqrt(vector_max(v, 0.0f)) * 2.0f;
    printf("%v %v %v\n", dot(a, b, len(a)), v[3], find("sixteen bytes long", 'b'));    // 120.0 6.0 8
}
```

With other languages and without a system:

- To C, a vector of `float`s is `__m128`, one of `double`s `__m128d`, and one
  of integers `__m128i`: they are passed and returned in the same registers.
  A structure or union with a vector in it is passed in memory. C does that
  too, except for one that is 16 bytes, which it has in registers: a function
  of C that takes or returns one cannot be called.
- gcc's `__attribute__((vector_size(16)))` makes the same type, with the same
  operators. `rinkabind` and `rinkaport` write it as a vector (section 7).
- A vector is not passed for the `...` of a function.
- `asm` takes and gives vectors in the SSE registers (section 9.2). That is
  the way to an instruction that no operator or operation stands for, such as
  those that came after SSE2.
- Vectors work without an operating system, where the SSE registers are in use
  anyway (section 10).

## 10. Without an operating system

`--freestanding` makes a program that nothing needs to be there for: a kernel, a
boot stage, firmware. It begins at the function `_start`, or the one that
`--entry` names, which has to be `extern`. Nothing runs before it, and it must
not return unless something called it. The processor has to be in 64-bit mode,
with a stack.

```
import std;

export extern void _start(void)
{
    volatile unsigned short *screen = (volatile unsigned short *)0xb8000;
    char text[80];
    int n = snprintf(text, sizeof text, "%v bits", 8 * sizeof(void *));

    for (int i = 0; i < n; i++)
        screen[i] = 0x0700 | text[i];
    for (;;)
        asm("hlt");
}
```

    rinkac --freestanding --base 0x100000 -o kernel kernel.rkc

| Option | Meaning |
|---|---|
| `--freestanding` | no operating system |
| `--entry NAME` | the function where the program begins |
| `--base ADDRESS` | where the program is in memory, a multiple of 4096; 0x400000 if not given |
| `--binary` | write the bytes that belong there, instead of an ELF file. The first ones jump to the entry |

- All of the language works, and all of `std` that does not need a system: among
  others `memcpy`, the functions for strings, `snprintf`, `qsort`, `strtod` and
  mathematics. A function that does need one, such as `printf` or `malloc`, is
  an error where it is used.
- The whole of `std` works if the program defines the function through which it
  calls the system, with the numbers and results of Linux. For `printf`, 1 for
  `write` is enough, for `malloc` 9 for `mmap`:

```
export extern long __syscall(long number, long a, long b, long c, long d, long e,
                             long f);
```

- An index outside of its array or slice and a failed `assert` end in the
  instruction `ud2`, for which the program can have a handler. So does `abort`,
  and what ends in it, if the program's system does not end it.
- `errno` is an ordinary object there. A program can define
  `__errno_location` itself, for instance if it has threads. `thread_local`
  objects need the register `fs` to be set up as on Linux; the linker defines
  `__tls_image`, `__tls_image_size`, `__tls_size` and `__tls_align`.
- Code uses the SSE registers, and not only for floating numbers: it also
  copies and clears memory with them. So the program has to turn SSE on before
  any of it runs, and an interrupt handler has to save and restore these
  registers, as with `fxsave`.
- Nothing is kept below the stack pointer, so an interrupt can use the stack of
  the code that it interrupts.
- `--binary` includes the objects that are 0 at the beginning. An ELF loader has
  to clear them.

## 11. Differences from CobaltC's modules

The rules of modules are CobaltC's, with these exceptions: a module is a file,
so there is no `module name { ... }` inside one; `extern` exists, because C has
it; the path of a module's file has to end in `.rkc`; and there are no
attributes for deprecated items. `unittest` blocks are CobaltC's, but each
runs in a process instead of a thread, and there is no `--unittest-std`.
