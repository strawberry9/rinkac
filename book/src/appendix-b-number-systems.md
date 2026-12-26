# Appendix B: Number systems

People count in tens, most likely because they have ten fingers. A computer
counts in twos, because a switch has two positions. This appendix shows how
the same number is written in different systems, and how negative numbers
fit into a fixed number of bits.

## Places

In the decimal system, each place is worth ten times the one to its right:

    507 = 5 × 100 + 0 × 10 + 7 × 1

The number ten is the **base**. In the **binary** system the base is two.
There are two digits, 0 and 1, and each place is worth twice the one to its
right:

    101101 = 1 × 32 + 0 × 16 + 1 × 8 + 1 × 4 + 0 × 2 + 1 × 1 = 45

A binary digit is a **bit**. Binary numbers get long quickly, so programmers
write them in a shorter form. The **hexadecimal** system has the base
sixteen, with the digits 0 to 9 and then a to f for ten to fifteen. Sixteen
is two to the fourth power, so one hexadecimal digit stands for exactly four
bits, and a byte is two digits:

| Decimal | Binary | Hexadecimal | | Decimal | Binary | Hexadecimal |
|---|---|---|---|---|---|---|
| 0 | 0000 | 0 | | 8 | 1000 | 8 |
| 1 | 0001 | 1 | | 9 | 1001 | 9 |
| 2 | 0010 | 2 | | 10 | 1010 | a |
| 3 | 0011 | 3 | | 11 | 1011 | b |
| 4 | 0100 | 4 | | 12 | 1100 | c |
| 5 | 0101 | 5 | | 13 | 1101 | d |
| 6 | 0110 | 6 | | 14 | 1110 | e |
| 7 | 0111 | 7 | | 15 | 1111 | f |

So 1010 1111 in binary is af in hexadecimal, and 175 in decimal. The
**octal** system, with the base eight and three bits to a digit, is seen
less often; the permissions of files on Unix are its last stronghold.

## In a program

| Written | System | Value |
|---|---|---|
| `45` | decimal | 45 |
| `0x2d` | hexadecimal | 45 |
| `0o55` | octal | 45 |

> **Coming from C.** C writes octal numbers with a 0 in front: `055`. Many
> a programmer has lined up a column of numbers with zeros and got other
> numbers than expected. RinkaC writes `0o55`, and a number that begins with
> a 0 and goes on is an error.

There is no way to write a number in binary; hexadecimal is as close as it
needs to be. `printf` prints in all four systems, and `strtol(text, NULL, base)` reads
text as a number of any base from 2 to 36.

**Program B.1** — `bases.rkc`

```c
// Numbers in four systems, and the bits of negative numbers.
import std;

int main(void)
{
    const int numbers[] = { 45, 0x2d, 0o55, 255, 1000 };
    const signed char small[] = { 5, -5, 127, -128, -1 };

    for (int i = 0; i < len(numbers); i++)
        printf("%4d  %12b  %4x  %5o\n", numbers[i], numbers[i], numbers[i], numbers[i]);
    printf("\"ff\" in base 16 is %v, \"zz\" in base 36 is %v\n", strtol("ff", NULL, 16), strtol("zz", NULL, 36));
    for (int i = 0; i < len(small); i++)
        printf("%4d  %08b\n", small[i], (unsigned char)small[i]);
    return 0;
}
```

<!-- output: bases -->
```
  45        101101    2d     55
  45        101101    2d     55
  45        101101    2d     55
 255      11111111    ff    377
1000    1111101000   3e8   1750
"ff" in base 16 is 255, "zz" in base 36 is 1295
   5  00000101
  -5  11111011
 127  01111111
-128  10000000
  -1  11111111
```

To convert a decimal number to binary by hand, divide it by two again and
again and write down the remainders, the last one first: 45 gives 22 rest 1,
11 rest 0, 5 rest 1, 2 rest 1, 1 rest 0, 0 rest 1, so 101101.

## Negative numbers

A byte has 256 patterns of bits. Read without a sign, they are the numbers 0
to 255. To have negative numbers, the upper half of the patterns is given to
them: 1000 0000 to 1111 1111 stand for -128 to -1. This is the **two's
complement**, and the second half of the program's output shows it.

- The highest bit says whether a number is negative.
- -1 is all ones. One more, and every bit carries over into the next and
  the number is 0: the arithmetic needs no special case for the sign, which
  is why all machines do it this way.
- To negate a number, turn every bit over and add one: 5 is 0000 0101,
  turned over it is 1111 1010, and one more is 1111 1011, which is -5.
- There is one negative number more than there are positive ones: -128 has
  no counterpart, and `-x` of the smallest number is that number again.

The same holds for 32 and 64 bits. An `int` goes from -2147483648 to
2147483647, and an `unsigned` from 0 to 4294967295.

## Numbers with a fraction

A `double` is stored as a sign, a binary fraction with 53 bits, and a power
of two to multiply it with: the scientific notation, 6.02 × 10²³, in binary.
Fractions that are sums of halves, quarters, eighths and so on are exact:
0.5, 0.75, 0.375. The others are not. One tenth in binary is 0.000110011...
without end, just as one third is 0.333... in decimal, and it is cut off
after 53 bits. That is why `0.1 + 0.2` is not exactly `0.3`, in every
language on every machine, and why money is counted in whole cents.
