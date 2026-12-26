# Characters and text

Programs read and write text more than anything else: names, commands, files,
messages. This chapter is about the character, the string as C has it, and
the two types that RinkaC adds for text: the slice, for a part of a text, and
`Text`, for one that grows.

## Characters

A `char` is a small whole number, from 0 to 255, and a character is the
number that stands for it. `'A'` is 65, `'a'` is 97, `'0'` is 48: the table is
called ASCII. So characters can be compared and computed with. The digits
follow each other, and `c - '0'` is the value of the digit `c`.

The library has functions that say what kind of character one is, and two
that change its case:

| Function | True for |
|---|---|
| `isalpha(c)`, `isdigit(c)`, `isalnum(c)` | a letter; a digit; one of both |
| `isupper(c)`, `islower(c)` | a capital; a small letter |
| `isspace(c)` | a space, a tab, an end of line |
| `ispunct(c)` | a punctuation mark |
| `toupper(c)`, `tolower(c)` | (the character as a capital, or as a small letter) |

**Program 8.1** — `chars.rkc`

```c
// Characters are numbers.
import std;

int main(void)
{
    const char *text = "Route 66, Exit 9b";
    int letters = 0, value = 0;

    printf("'A' is %d, 'a' is %d, '0' is %d\n", 'A', 'a', '0');
    for (const char *p = text; *p; p++)
    {
        if (isalpha(*p))
            letters++;
        if (isdigit(*p))
            value = value * 10 + (*p - '0');
        printf("%c", toupper(*p));
    }
    printf("\n%v letters, and the digits read as %v\n", letters, value);
    return 0;
}
```

<!-- output: chars -->
```
'A' is 65, 'a' is 97, '0' is 48
ROUTE 66, EXIT 9B
10 letters, and the digits read as 669
```

`%c` prints a number as its character, `%d` a character as its number.

## Strings

A **string** is a row of characters that ends with the character 0, written
`'\0'`. The end is not stored as a length; it is marked in the text itself,
and every function that works on a string walks along until it finds the 0.
The loop above does the same: `*p` is false at the end.

A string in quotation marks is a **string literal**. It lies in a part of the
program that cannot be written to, and its value is a `const char *`. Text
that is to change lives in an array of `char`, which has to have room for the
0:

```c
const char *fixed = "tea";        // a pointer to four bytes that stay as they are
char cup[] = "tea";               // an array of four chars: 't', 'e', 'a', 0
char line[80] = "tea";            // an array of 80, the rest of which is 0
```

> **Slip.** C allows `char *p = "tea";`, and a later `p[0] = 's';` then
> crashes, or does not, depending on the machine. In RinkaC a pointer through
> which a literal could be changed is an error:

**Program 8.2** — `literal.rkc`

```c
import std;

int main(void)
{
    char *drink = "tea";

    drink[0] = 's';
    printf("%s\n", drink);
    return 0;
}
```

<!-- errors: literal -->
```
literal.rkc:5:11: error: initialization discards qualifiers ('const char *' to 'char *')
    char *drink = "tea";
          ^
literal.rkc:5:11: note: a string literal cannot be changed: this takes a 'const char *', or an array that is a copy of it
    char *drink = "tea";
          ^
```

## The string functions

| Function | What it does |
|---|---|
| `strlen(s)` | the number of characters before the 0 |
| `strcpy(to, from)` | copies a string, with its 0 |
| `strcat(to, from)` | adds a string to the end of another |
| `strcmp(a, b)` | compares: negative, 0 or positive, as in a dictionary |
| `strncmp(a, b, n)` | the same, for at most n characters |
| `strchr(s, c)`, `strrchr(s, c)` | where the character c first, or last, is in s, or `NULL` |
| `strstr(s, part)` | where the string `part` first is in s, or `NULL` |

**Program 8.3** — `strings.rkc`

```c
// The classic functions for strings.
import std;

int main(void)
{
    char name[40] = "Ada";
    const char *file = "notes/draft.final.txt";
    const char *dot = strrchr(file, '.');

    strcat(name, " ");
    strcat(name, "Lovelace");
    printf("%s has %v characters\n", name, strlen(name));
    printf("\"apple\" against \"apricot\": %v\n", strcmp("apple", "apricot") < 0 ? "before" : "not before");
    if (strncmp(file, "notes/", 6) == 0)
        printf("%s is in notes\n", file);
    if (dot)
        printf("its ending is %s\n", dot + 1);
    if (!strstr(file, "tmp"))
        printf("it is no temporary file\n");
    return 0;
}
```

<!-- output: strings -->
```
Ada Lovelace has 12 characters
"apple" against "apricot": before
notes/draft.final.txt is in notes
its ending is txt
it is no temporary file
```

`strcpy` and `strcat` write as much as the source has, and trust that the
target has the room. Where the compiler can see both sizes, it checks: a
literal that is longer than the array it is copied into is an error. Where it
cannot, the programmer is responsible. The types later in this chapter take
that worry away.

> **Slip.** `==` between two strings compares their addresses, not their
> characters. Two strings with the same letters are still two objects.

**Program 8.4** — `equal.rkc`

```c
import std;

int main(int argc, char **argv)
{
    if (argc > 1 && argv[1] == "help")
        printf("This program has no manual.\n");
    return 0;
}
```

<!-- errors: equal -->
```
equal.rkc:5:29: error: '==' compares addresses, not text: use 'strcmp'
    if (argc > 1 && argv[1] == "help")
                            ^
```

> **Slip.** `strcmp` returns 0 when the strings are *equal*, which reads the
> wrong way round: `if (strcmp(a, b))` is true when they differ. Always write
> the comparison out: `strcmp(a, b) == 0`.

## Reading lines

`fgets(line, sizeof line, stdin)` reads one line into an array, with its
`'\n'`, and never more than the array holds. It returns `NULL` at the end of
the input.

**Program 8.5** — `longest.rkc`

```c
// The longest line of the input.
import std;

int main(void)
{
    char line[200], longest[200] = "";
    int lines = 0;

    while (fgets(line, sizeof line, stdin))
    {
        line[strcspn(line, "\n")] = '\0';     // cut the end of the line off
        lines++;
        if (strlen(line) > strlen(longest))
            strcpy(longest, line);
    }
    printf("%v lines, the longest has %v characters:\n%s\n", lines, strlen(longest), longest);
    return 0;
}
```

<!-- file: longest.in -->
```
Roses are red,
violets are blue,
a string ends with zero,
a line ends with \n.
```

<!-- output: longest -->
```
4 lines, the longest has 24 characters:
a string ends with zero,
```

`strcspn(line, "\n")` is the number of characters before the first `'\n'`, or
the length of the line if it has none. Storing a 0 there ends the string
before it.

> **Slip.** `scanf("%s", word)` reads a word of any length into an array of a
> fixed one. Reading without a limit into a fixed array is how the first
> worm of the Internet got into its machines. RinkaC wants the width that fits the array, one less than its
> size:

**Program 8.6** — `width.rkc`

```c
import std;

int main(void)
{
    char word[16];

    if (scanf("%s", word) == 1)
        printf("%s\n", word);
    return 0;
}
```

<!-- errors: width -->
```
width.rkc:7:21: error: '%s' reads text of any length, and the array that it goes to has 16 bytes: write the width that fits, '%15s'
    if (scanf("%s", word) == 1)
                    ^
```

## Numbers in text

Text that holds a number has to be converted. C's `atoi("42")` is 42, and
`atoi("forty")` is 0, and so is `atoi("0")`: it cannot tell a mistake from a
zero. RinkaC's `parse_int` says whether all of the text was a number that
fits, and only then stores it.

**Program 8.7** — `numbers.rkc`

```c
// Text that is a number, and text that is not.
import std;

int main(void)
{
    const char *const inputs[] = { "42", "-7", "12abc", "", "99999999999" };

    for (int i = 0; i < len(inputs); i++)
    {
        int n = 0;

        if (parse_int(string_slice(inputs[i]), &n))
            printf("\"%s\" is the number %v\n", inputs[i], n);
        else
            printf("\"%s\" is not an int; atoi would have said %v\n", inputs[i], atoi(inputs[i]));
    }
    return 0;
}
```

<!-- output: numbers -->
```
"42" is the number 42
"-7" is the number -7
"12abc" is not an int; atoi would have said 12
"" is not an int; atoi would have said 0
"99999999999" is not an int; atoi would have said 1215752191
```

There are `parse_long`, `parse_ulong` and `parse_double` as well. In the
other direction, `snprintf` writes into an array what `printf` would print.

## Slices of text

To take a word out of a line, C has to copy it somewhere and put a 0 behind
it, or write a 0 into the line itself. A slice does neither. `const char[]`
is a slice of characters: it points into the text and knows its length, so a
part of a text is simply a slice of it. A string literal becomes a slice by
itself, `string_slice(s)` makes one of a string, and `%v` prints one.

**Program 8.8** — `words.rkc`

```c
// Taking a line apart without copying or changing it.
import std;

int main(void)
{
    const char[] line = "  speed = 88 ;  colour = deep blue ;  name =  ", part, key;

    while (next_part(&line, ";", &part))
    {
        if (!next_part(&part, "=", &key) || part.ptr == NULL)
            continue;                 // no '=' in this part
        key = slice_trim(key);
        part = slice_trim(part);
        if (len(part) == 0)
            printf("%v has no value\n", key);
        else
            printf("%v is '%v', which has %v characters\n", key, part, len(part));
    }
    return 0;
}
```

<!-- output: words -->
```
speed is '88', which has 2 characters
colour is 'deep blue', which has 9 characters
name has no value
```

| Function | Result |
|---|---|
| `next_part(&rest, separator, &part)` | takes the piece before the next separator off the front of `rest` |
| `next_word(&rest, &word)`, `next_line(&rest, &line)` | the same for words between spaces, and for lines |
| `slice_trim(s)` | `s` without the spaces around it |
| `slice_equal(a, b)`, `slice_compare(a, b)` | whether both are the same text; their order |
| `slice_starts(s, t)`, `slice_ends(s, t)` | whether `s` begins or ends with `t` |
| `slice_find(s, part)` | where `part` is in `s`, or -1 |

A slice has no 0 at its end, so it is not a string: the functions of the last
section do not take one. `new_string(s)` makes a string of a slice, in new
memory that `free` gives back (chapter 12).

## Text that grows

How long should the array be? For text that is put together piece by piece,
any fixed answer is wrong some day. A `Text` is a string that gets as long as
it needs to be.

**Program 8.9** — `grow.rkc`

```c
// A text that is built up piece by piece.
import std;

int main(void)
{
    const char *const parts[] = { "wheels", "a frame", "a saddle", "brakes" };
    Text list = { NULL };

    text_puts(&list, "A bicycle has ");
    for (int i = 0; i < len(parts); i++)
    {
        if (i > 0)
            text_puts(&list, i == len(parts) - 1 ? " and " : ", ");
        text_puts(&list, parts[i]);
    }
    text_printf(&list, ": %v parts in %v characters.", len(parts), list.size);
    printf("%s\n", list.bytes);
    text_free(&list);
    return 0;
}
```

<!-- output: grow -->
```
A bicycle has wheels, a frame, a saddle and brakes: 4 parts in 50 characters.
```

A `Text` starts empty with `{ NULL }`. `text_puts` adds a string,
`text_putc` a character, and `text_printf` whatever `printf` would print.
`list.bytes` is the text as an ordinary string, and `list.size` its length.
`text_free` gives its memory back.

## Characters beyond ASCII

Text is bytes. A letter such as é, or a sign such as €, takes two or three
bytes in UTF-8, the encoding that nearly all text uses today. For most work
that changes nothing: searching, cutting and comparing bytes is right for
UTF-8 too. Where single characters matter, `slice_count_utf8(s)` counts them
and `next_utf8(&rest, &c)` takes them off one by one:
`"Zoë pays 5 €"` has 15 bytes and 12 characters.

## Summary

- A `char` is a number, and the `is...` functions classify it.
- A string ends with a 0. Literals are constant; changing text lives in an
  array with room for the 0.
- `strcmp` compares strings; `==` would compare addresses.
- Read lines with `fgets` and the size of the array.
- `parse_int` converts text to a number and says whether that worked.
- A slice `const char[]` is a part of a text without a copy; a `Text` is a
  text that grows.

## Exercises

1. Write your own `size_t length(const char *s)` and compare it with
   `strlen`.
2. Write a function that tells whether a string is a palindrome, ignoring
   spaces, punctuation and case: "A man, a plan, a canal: Panama".
3. Write a program that reads lines and prints each with its words in
   reverse order.
4. Write a function `void rot13(char *s)` that moves each letter 13 places
   on in the alphabet, wrapping around at z. What does applying it twice do?
5. Write a program that counts how often each letter occurs in its input,
   and prints the letters with their counts, most frequent first.
6. Write a program that reads lines of the form `name: number` and prints
   the sum of the numbers. Lines that do not fit are reported with their line
   number. Use slices and `parse_long`.
7. Write a function that builds, in a `Text`, the number it is given in
   words: 4711 is "four seven one one".
8. Why does `char word[5] = "hello";` deserve a second look?
