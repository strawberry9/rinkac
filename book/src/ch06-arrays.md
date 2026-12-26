# Arrays and slices

A variable holds one value. Programs deal with many: the temperatures of a
month, the letters of a line, the scores of a class. An **array** is a row of
variables of one type that share a name and are told apart by a number.

## Arrays

```c
int scores[5];
```

declares five `int` variables, `scores[0]` to `scores[4]`. The number in the
brackets is the **index**. It starts at 0, so the last element of an array of
five has the index 4.

**Program 6.1** — `array.rkc`

```c
// An array, filled in three ways.
import std;

int main(void)
{
    int squares[6];
    int primes[] = { 2, 3, 5, 7, 11 };
    double weights[4] = { 0.5, 1.5 };
    int total = 0;

    for (int i = 0; i < len(squares); i++)
        squares[i] = i * i;
    for (int i = 0; i < len(primes); i++)
        total += primes[i];
    printf("squares[5] is %v\n", squares[5]);
    printf("%v primes add up to %v\n", len(primes), total);
    printf("weights: %v %v %v %v\n", weights[0], weights[1], weights[2], weights[3]);
    return 0;
}
```

<!-- output: array -->
```
squares[5] is 25
5 primes add up to 28
weights: 0.5 1.5 0.0 0.0
```

- `squares` gets its values in a loop. Like any local variable, an array has
  no values until it is given some.
- `primes` gets them from a list in braces. With empty brackets, the array is
  as long as its list.
- `weights` has a list that is shorter than the array. The rest is filled
  with zeros, so `{ 0 }` is the usual way to clear a whole array.
- `len(a)` is the number of elements of the array `a`. Use it instead of
  writing the number again: if the array changes its size, the loops follow.

> **Coming from C.** C has no `len`, and its programmers write
> `sizeof a / sizeof a[0]`, which is silently wrong as soon as `a` is a
> pointer and no array. `len` of a pointer is an error.

## An index has to be inside

An array of six elements has no element 6. In C, reading it gives whatever
lies behind the array in memory, and writing it destroys that. Whole classes
of security holes come from this one fact.

RinkaC checks. If the index is a constant, the compiler reports it. It also
sees through the most common off-by-one loop:

**Program 6.2** — `offbyone.rkc`

```c
import std;

int main(void)
{
    int marks[5];

    for (int i = 0; i <= 5; i++)
        marks[i] = 0;
    printf("%v\n", marks[0]);
    return 0;
}
```

<!-- errors: offbyone -->
```
offbyone.rkc:8:14: error: in the last round of the loop, this index is 5, and the array has 5 elements
    marks[i] = 0;
         ^
```

Where the compiler cannot know the index, the running program checks it. This
one is asked for day 7, which no week that starts with day 0 has:

**Program 6.3** — `outside.rkc`

```c
// An index that is wrong only when the program runs.
import std;

int main(void)
{
    int visitors[7] = { 120, 95, 101, 88, 143, 260, 231 };
    int day = 0;

    while (scanf("%d", &day) == 1)
        printf("day %v: %v visitors\n", day, visitors[day]);
    return 0;
}
```

<!-- file: outside.in -->
```
7
```

<!-- output: outside -->
```
outside.rkc:10: index 7 is outside of the array, which has 7 elements
Aborted
```

The program stops at once, and says in which line and with which index. That
is a better program than one that prints a number from somewhere, but not yet
a good one: a good program checks what it is given, and tells the user that
there are only days 0 to 6.

The checks cost a little time, and the compiler leaves out those that cannot
fail, as in the loops of Program 6.1. The option `--no-bounds` leaves out all
of them.

## Counting with an array

An index can be computed, and that makes an array a row of counters. The next
program throws two dice many times and counts each sum. The sum itself is the
index of its counter.

**Program 6.4** — `histogram.rkc`

```c
// How often does each sum of two dice come up?
import std;

int main(void)
{
    int count[13] = { 0 };            // the indexes 2 to 12 are used
    const int THROWS = 36000;

    srand(7);
    for (int i = 0; i < THROWS; i++)
    {
        int sum = 1 + rand() % 6 + 1 + rand() % 6;

        count[sum]++;
    }
    for (int sum = 2; sum <= 12; sum++)
    {
        printf("%2d %5d ", sum, count[sum]);
        for (int star = 0; star < count[sum] / 200; star++)
            printf("*");
        printf("\n");
    }
    return 0;
}
```

<!-- output: histogram -->
```
 2   971 ****
 3  2015 **********
 4  3056 ***************
 5  4131 ********************
 6  4940 ************************
 7  6036 ******************************
 8  4816 ************************
 9  3996 *******************
10  3049 ***************
11  1975 *********
12  1015 *****
```

Without the array this program would need eleven variables and a `switch`
with eleven cases.

## Slices: arrays as arguments

A function that adds up an array should work for arrays of any length. The
type for that is the **slice**, written `T[]`: `int[]` is a slice of `int`.
A slice is a view of a part of an array. It knows where its first element is
and how many there are, and its indexes are checked like those of an array.

**Program 6.5** — `slices.rkc`

```c
// Functions that take arrays of any length, and parts of arrays.
import std;

long sum(const int[] numbers)
{
    long total = 0;

    for (size_t i = 0; i < len(numbers); i++)
        total += numbers[i];
    return total;
}

void fill(int[] numbers, int value)
{
    for (size_t i = 0; i < len(numbers); i++)
        numbers[i] = value;
}

int main(void)
{
    int days[10] = { 3, 1, 4, 1, 5, 9, 2, 6, 5, 3 };
    int[] middle = days[3..7];        // the elements 3, 4, 5 and 6

    printf("all: %v, middle: %v, first three: %v\n", sum(days), sum(middle), sum(days[..3]));
    fill(middle, 0);
    printf("after fill: %v, and days[4] is %v\n", sum(days), days[4]);
    return 0;
}
```

<!-- output: slices -->
```
all: 39, middle: 17, first three: 8
after fill: 22, and days[4] is 0
```

- An array becomes a slice of all its elements by itself where a slice is
  wanted, as in `sum(days)`.
- `days[3..7]` is the part from element 3 up to, but not including, element 7.
  `days[..3]` begins at the start, `days[7..]` ends at the end.
- A slice does not copy. `middle` *is* a part of `days`, so `fill(middle, 0)`
  changes `days`. An array passed to a function is not copied either: this is
  how a function changes its caller's array.
- `const int[]` promises that the function only reads. Then the compiler
  holds it to that, and the reader of the head knows it without reading the
  body.
- `size_t` is the type of sizes and of `len`: a whole number without a sign,
  as large as the machine can count. It is the natural type for an index.

> **Coming from C.** C passes an array as a pointer to its first element, and
> the length travels separately, if at all: `long sum(const int *a, size_t n)`.
> That still works in RinkaC and is how functions of the C library are
> called. The slice is one thing in place of two, and it is checked.

> **Slip.** A slice is good for as long as the array that it looks at. A
> function must not return a slice of its own local array, since that array
> is gone when the function returns. The compiler reports it.

## Sorting

Putting things in order is among the most frequent jobs of all. **Insertion
sort** works as most people sort a hand of cards: take the next card, and
move it to the left past all cards that are larger.

**Program 6.6** — `sort.rkc`

```c
// Insertion sort, and a median.
import std;

void sort(int[] a)
{
    for (size_t i = 1; i < len(a); i++)
    {
        int card = a[i];
        size_t place = i;

        while (place > 0 && a[place - 1] > card)
        {
            a[place] = a[place - 1];  // make room
            place--;
        }
        a[place] = card;
    }
}

void print(const int[] a)
{
    for (size_t i = 0; i < len(a); i++)
        printf("%v ", a[i]);
    printf("\n");
}

int main(void)
{
    int ages[] = { 34, 7, 61, 19, 45, 7, 28, 52, 13 };

    print(ages);
    sort(ages);
    print(ages);
    printf("the youngest is %v, the oldest %v, the median %v\n", ages[0], ages[len(ages) - 1],
           ages[len(ages) / 2]);
    return 0;
}
```

<!-- output: sort -->
```
34 7 61 19 45 7 28 52 13 
7 7 13 19 28 34 45 52 61 
the youngest is 7, the oldest 61, the median 28
```

For a handful of elements this is as good as any method. For n elements it
needs about n · n / 4 steps, which is too many for a million. The library's
`qsort`, in chapter 7, sorts any array quickly.

## Searching

To find a value in an array that is in no order, there is nothing better than
looking at one element after the other: a **linear search**. In a sorted
array, **binary search** is far quicker. Look at the middle element. If the
value is smaller, it can only be in the left half, otherwise in the right.
Each step halves what is left: a thousand elements need ten steps, a million
twenty.

**Program 6.7** — `search.rkc`

```c
// Linear and binary search, and the steps that they take.
import std;

int steps;

// Where value is in a, or -1.
long linear(const int[] a, int value)
{
    for (size_t i = 0; i < len(a); i++)
    {
        steps++;
        if (a[i] == value)
            return (long)i;
    }
    return -1;
}

// The same, for a sorted array.
long binary(const int[] a, int value)
{
    size_t low = 0, high = len(a);    // the value is in a[low..high], if anywhere

    while (low < high)
    {
        size_t middle = low + (high - low) / 2;

        steps++;
        if (a[middle] == value)
            return (long)middle;
        if (a[middle] < value)
            low = middle + 1;
        else
            high = middle;
    }
    return -1;
}

int main(void)
{
    int even[1000];
    long place;

    for (int i = 0; i < len(even); i++)
        even[i] = 2 * i;
    place = linear(even, 1500);
    printf("linear: 1500 is at %v, found in %v steps\n", place, steps);
    steps = 0;
    place = binary(even, 1500);
    printf("binary: 1500 is at %v, found in %v steps\n", place, steps);
    steps = 0;
    place = binary(even, 1501);
    printf("binary: 1501 is at %v, known after %v steps\n", place, steps);
    return 0;
}
```

<!-- output: search -->
```
linear: 1500 is at 750, found in 751 steps
binary: 1500 is at 750, found in 2 steps
binary: 1501 is at -1, known after 10 steps
```

The result is a `long`, so that -1 can say "not there". An index is a
`size_t`, which has no negative values, and so it becomes a `long` by a cast:
the compiler will not change a number's type where something could get lost
without being told that it is meant.

## Tables

An array can have arrays as its elements. `int table[3][4]` is three rows of
four numbers, and `table[r][c]` is the number in row `r` and column `c`.

**Program 6.8** — `table.rkc`

```c
// Rainfall in millimetres: a row for each year, a column for each quarter.
import std;

int total(const int[] numbers)
{
    int sum = 0;

    for (size_t i = 0; i < len(numbers); i++)
        sum += numbers[i];
    return sum;
}

int main(void)
{
    const int rain[3][4] = {
        { 180, 140, 95, 210 },
        { 200, 110, 60, 190 },
        { 150, 160, 120, 230 }
    };

    for (int year = 0; year < len(rain); year++)
        printf("year %v: %v mm\n", year + 1, total(rain[year]));
    for (int quarter = 0; quarter < len(rain[0]); quarter++)
    {
        int sum = 0;

        for (int year = 0; year < len(rain); year++)
            sum += rain[year][quarter];
        printf("quarter %v: %.1f mm on average\n", quarter + 1, (double)sum / len(rain));
    }
    return 0;
}
```

<!-- output: table -->
```
year 1: 625 mm
year 2: 560 mm
year 3: 660 mm
quarter 1: 176.7 mm on average
quarter 2: 136.7 mm on average
quarter 3: 91.7 mm on average
quarter 4: 210.0 mm on average
```

`rain[year]` is one row, an array of four `int`, and it is passed to `total`
as a slice like any other array. `len(rain)` is the number of rows, and
`len(rain[0])` the number of columns.

## Summary

- An array is a row of variables of one type. Indexes start at 0, and
  `len(a)` is the number of elements.
- An index outside of the array is an error, found by the compiler or by the
  running program, and never a quiet read or write of other memory.
- A slice `T[]` is how a function takes an array of any length. It does not
  copy the elements, and `a[from..to]` is a part.
- Insertion sort orders a small array. Binary search finds a value in a
  sorted one in very few steps.
- An array of arrays is a table.

## Exercises

1. Which elements does `double a[8] = { 1, 2 };` have, and what are their
   values? What is `len(a)`?
2. Write a function that returns the largest element of a `const double[]`,
   and one that returns its index.
3. Write a function `void reverse(int[] a)` that turns the order of the
   elements around, and test it with slices of odd and even length.
4. Write a program that reads up to 100 whole numbers and prints them
   sorted, each one only once.
5. Change Program 6.6 so that it sorts from the largest to the smallest.
6. Write a function that tells whether a slice is sorted. Use it in a
   `unittest` block for `sort`.
7. The sieve of Eratosthenes finds primes without dividing. Take an array
   of `bool` for the numbers up to 1000, all `true`. For each number from 2
   that is still `true`, set all its multiples to `false`. Print what stays.
8. Write a program that fills a 9 × 9 table with the products of its row
   and column numbers, and prints it with the totals of its rows.
9. In Program 6.7, why is the middle computed as `low + (high - low) / 2`
   and not as `(low + high) / 2`?
