# Files

What a program keeps in variables is gone when it ends. What is to last goes
into a **file**. This chapter writes and reads files in three ways: as text,
value by value; whole, in one call; and as records of a fixed size that can
be reached in any order.

## Streams

A program does not touch a file directly. It opens a **stream** to it: a
`FILE *` that the library hands out and through which characters flow in or
out. Three streams are open when `main` begins: `stdin`, the standard input,
`stdout`, the standard output, and `stderr`, the standard error. `printf(...)`
is `fprintf(stdout, ...)`.

`fopen(name, mode)` opens a file and returns its stream, or `NULL` if that
did not work. The mode is a string:

| Mode | Opens the file |
|---|---|
| `"r"` | to read; it has to exist |
| `"w"` | to write; it is created, or emptied if it exists |
| `"a"` | to add to its end; it is created if needed |
| `"r+"` | to read and write; it has to exist |
| `"w+"` | to read and write; created or emptied |
| `"wx"` | to write a new file; fails if there is one already |

`fclose(f)` ends the work with a stream. Output is collected in memory and
written in large pieces, and `fclose` writes the last piece: a file that is
not closed may lack its end.

## Writing and reading text

**Program 11.1** — `stock.rkc`

```c
// Writes a small file of text, and reads it back.
import std;

const char *const NAME = "/tmp/rinkac-book-stock.txt";

bool save(void)
{
    const char *const items[] = { "nails", "screws", "hooks" };
    const int counts[] = { 1200, 850, 40 };
    FILE *f = fopen(NAME, "w");

    if (!f)
        return false;
    defer fclose(f);
    for (int i = 0; i < len(items); i++)
        fprintf(f, "%s %d\n", items[i], counts[i]);
    return true;
}

bool load(void)
{
    FILE *f = fopen(NAME, "r");
    char item[20];
    int count = 0, total = 0;

    if (!f)
        return false;
    defer fclose(f);
    while (fscanf(f, "%19s %d", item, &count) == 2)
    {
        printf("%-8s %5d\n", item, count);
        total += count;
    }
    printf("%-8s %5d\n", "total", total);
    return true;
}

int main(void)
{
    if (!save() || !load())
    {
        fprintf(stderr, "%s: %s\n", NAME, strerror(errno));
        return 1;
    }
    remove(NAME);
    return 0;
}
```

<!-- output: stock -->
```
nails     1200
screws     850
hooks       40
total     2090
```

`fprintf` and `fscanf` are `printf` and `scanf` with a stream in front. The
file is plain text, and any editor can show it.

### defer

`defer fclose(f);` says: close the file when this block is left, in whatever
way. It stands right behind the `fopen`, where the reader sees at a glance
that what was opened will be closed. Without it, every `return` between
opening and closing would need its own `fclose`, and one is forgotten sooner
or later. `defer` works for anything that has to be undone: memory to give
back, a lock to release.

`fopen` is marked `nodiscard`: ignoring its result is an error, as a stream
that nobody keeps can be neither used nor closed.

### When it does not work

Files fail for reasons that are outside of the program: the name is wrong,
the disk is full, the user may not read it. A function of the library that
fails stores a number for the reason in `errno`, and `strerror(errno)` is the
text for it.

**Program 11.2** — `nofile.rkc`

```c
// Opening a file that is not there.
import std;

int main(void)
{
    const char *name = "/tmp/rinkac-book/no/such/file.txt";
    FILE *f = fopen(name, "r");

    if (!f)
    {
        printf("cannot open %s: %s\n", name, strerror(errno));
        return 0;
    }
    fclose(f);
    return 0;
}
```

<!-- output: nofile -->
```
cannot open /tmp/rinkac-book/no/such/file.txt: No such file or directory
```

> **Slip.** The mode is easy to get wrong, and C's `fopen` does not complain
> about one that it does not know. RinkaC checks what the library can do
> nothing sensible with:

**Program 11.3** — `mode.rkc`

```c
import std;

int main(void)
{
    FILE *f = fopen("/tmp/rinkac-book-notes.txt", "rw");

    if (f)
        fclose(f);
    return 0;
}
```

<!-- errors: mode -->
```
mode.rkc:5:51: error: this is no mode to open a file in: 'r' reads, 'w' writes a new file, 'a' adds at the end, and a '+' after it does both
    FILE *f = fopen("/tmp/rinkac-book-notes.txt", "rw");
                                                  ^
```

## Characters and lines

| Function | What it does |
|---|---|
| `fgetc(f)`, `fputc(c, f)` | reads, or writes, one character |
| `fgets(line, size, f)` | reads a line into an array |
| `fputs(s, f)` | writes a string |
| `feof(f)`, `ferror(f)` | whether the end was reached; whether something went wrong |

`fgets` needs an array, and so a longest line. RinkaC's own functions read
into a `Text` (chapter 8), which grows:

| Function | What it does |
|---|---|
| `read_line(f, &text)` | puts the next line into `text`, without its end |
| `read_file(name, &text)` | adds the whole file to `text` |
| `write_file(name, slice)` | makes the file with these bytes |

**Program 11.4** — `whole.rkc`

```c
// A file written and read in one call each.
import std;

int main(void)
{
    const char *const NAME = "/tmp/rinkac-book-verse.txt";
    Text file = { NULL };
    const char[] rest, line;
    int number = 0;

    if (!write_file(NAME, "The moving finger writes;\nand, having writ,\nmoves on.\n")
        || !read_file(NAME, &file))
    {
        fprintf(stderr, "%s: %s\n", NAME, strerror(errno));
        return 1;
    }
    rest = text_slice(&file);
    while (next_line(&rest, &line))
        printf("%v: %v (%v characters)\n", ++number, line, len(line));
    text_free(&file);
    remove(NAME);
    return 0;
}
```

<!-- output: whole -->
```
1: The moving finger writes; (25 characters)
2: and, having writ, (17 characters)
3: moves on. (9 characters)
```

Reading a whole file and then working on it in memory is the simplest way to
deal with files that are not enormous, and most are not.

## Records of a fixed size

A text file has to be read from the front: nobody knows where line 5000
begins without reading the 4999 before it. If every record has the same
number of bytes, record n begins at byte n times that size, and a program
can go straight to it. Such a file is not text. It holds the bytes of the
values as they lie in memory.

| Function | What it does |
|---|---|
| `fwrite(&x, size, n, f)` | writes n objects of `size` bytes, from the address |
| `fread(&x, size, n, f)` | reads them; returns how many it got |
| `fseek(f, offset, from)` | moves to a place: `from` is `SEEK_SET`, the start, `SEEK_CUR`, here, or `SEEK_END`, the end |
| `ftell(f)` | the place where the stream is now |

**Program 11.5** — `accounts.rkc`

```c
// A file of records, one of which is changed in place.
import std;

typedef struct
{
    int number;
    char owner[20];
    double balance;
} Account;

const char *const NAME = "/tmp/rinkac-book-accounts.dat";

// Adds an amount to the account at a place in the file.
bool deposit(FILE *f, long place, double amount)
{
    Account a;

    if (fseek(f, place * (long)sizeof a, SEEK_SET) != 0 || fread(&a, sizeof a, 1, f) != 1)
        return false;
    a.balance += amount;
    fseek(f, place * (long)sizeof a, SEEK_SET);
    return fwrite(&a, sizeof a, 1, f) == 1;
}

int main(void)
{
    const Account first[] = { { 101, "Okafor", 250.0 }, { 102, "Lindqvist", 80.5 }, { 103, "Tanaka", 1200.0 } };
    FILE *f = fopen(NAME, "w+");
    Account a;

    if (!f)
        return 1;
    defer fclose(f);
    fwrite(first, sizeof first[0], len(first), f);
    if (!deposit(f, 1, 19.5))
        printf("there is no such account\n");
    if (!deposit(f, 7, 1.0))
        printf("there is no account at place 7\n");
    rewind(f);
    while (fread(&a, sizeof a, 1, f) == 1)
        printf("%d %-10s %8.2f\n", a.number, a.owner, a.balance);
    printf("the file has %v bytes, %v for each record\n", ftell(f), sizeof a);
    remove(NAME);
    return 0;
}
```

<!-- output: accounts -->
```
there is no account at place 7
101 Okafor       250.00
102 Lindqvist    100.00
103 Tanaka      1200.00
the file has 96 bytes, 32 for each record
```

Between reading and writing on the same stream, a program has to call
`fseek` or `rewind`; that is why `deposit` seeks twice.

Such files are compact and fast, and they have a price. They can be read only
by a program that knows the exact layout of the structure, on a machine that
stores numbers in the same way. Files that people or other programs will
read are better kept as text.

## Summary

- A stream connects a program with a file. `fopen` opens one, and may fail;
  `fclose` finishes it.
- `defer fclose(f);` right after opening makes sure of the closing.
- `fprintf` and `fscanf` write and read text; `read_file`, `write_file` and
  `read_line` deal with whole files and with lines of any length.
- `fwrite`, `fread` and `fseek` work on records of a fixed size, in any
  order.
- When something fails, `strerror(errno)` says why.

## Exercises

1. Write a program that copies one file to another, character by character,
   and then in one call each for reading and writing. Take the names from
   the user.
2. Write a program that prints a file with line numbers.
3. Write a program that counts the lines, words and characters of a file.
4. Write a program that reads names and telephone numbers from a text file
   and prints them sorted by name.
5. Add a function `withdraw` to Program 11.5 that refuses to take out more
   than there is.
6. Extend Program 11.5 to a small bank: read commands such as
   `deposit 102 50` from the input and apply them to the file.
7. What happens to Program 11.1 if `defer fclose(f);` is left out of `save`?
   Try it, and explain the result.
