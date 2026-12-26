# The standard library

`import std;` brings in all of it. The library is the module `std`, a tree of
ordinary modules in `std/`. The first division is by where a thing comes from:

| Module | Contents |
|---|---|
| `std::stdc` | the C standard library, in the editions up to C11 |
| `std::posix` | the interface of the operating system, as POSIX has it |
| `std::rinka` | what is RinkaC's own |

Each is divided by subject. A module passes on what its submodules export, so
`printf`, `std::printf`, `std::stdc::printf` and `std::stdc::io::printf` are the
same function, and a module that wants less can say so:

```c
import std::stdc;
import std::posix::text::strdup;

int main(void)
{
    char *s = strdup("rinka");

    printf("%v\n", strlen(s));
    free(s);
    return 0;
}
```

A module passes on items, not modules: there is no `std::text`, but
`std::stdc::text`, `std::posix::text` and `std::rinka::text`.

## What goes where

**`std::stdc` is C's library, and it is complete.** It has what C89, C99 and C11
have, but for the parts below, and will not grow. A C programmer finds there
what they would reach for, under the same name and with the same behavior; only
the checked formats of `printf` and `scanf` go further. What is newer than C11
does not count as C here: `strdup` is in `std::posix`, though C23 has it too.

**`std::rinka` is where the library grows.** What RinkaC does in its own way has
its own name there, and is built on the types that C does not have: slices,
`Text`, `bool`. Something belongs there if these make it safer or simpler than
what C has. If they do not, C's is the only one: there is no second `sqrt`.

These parts of C's library are left out on purpose:

| Left out | Why, and what there is |
|---|---|
| all of `long double` | the language does not have it |
| `<complex.h>`, `<tgmath.h>` | nor complex numbers, nor functions chosen by a type |
| `<inttypes.h>` | `PRId64` and the like are macros that put a format together. An `int64_t` is a `long` here, so `%ld` prints it, and the compiler says so if another length is written |
| `<wchar.h>`, `<wctype.h>`, `<uchar.h>` | wide characters came before UTF-8. Text is bytes, `std::rinka::text` finds the characters in it, and the five functions of C89 are there |
| locales other than "C" | output does not change with the machine it is made on |
| `<threads.h>` | the threads of POSIX, which it was made after |
| `<fenv.h>` | rounding is to nearest, and errors are in `errno` |
| the atomic operations with a memory order, `atomic_flag` | there is one order; an atomic `bool` does what a flag does |
| `<iso646.h>`, `gets`, `max_align_t` | |

`-glibc` and `rinkabind` (language.md, section 7) reach all of these in the
system's own C library.

`std::posix` has a part of POSIX. Some of that is only in its edition of 2024:
`strlcpy`, `strlcat`, `memmem` and `pipe2`. A few items are not of POSIX but
common on Unix systems, such as `timegm`, `flock`, `getopt_long` and
`SO_REUSEPORT`, or were dropped from it, as `usleep` and `gettimeofday`.

What is in `std::stdc` and `std::posix` has the same name and behavior as there;
any reference for these describes it. These are the differences:

- The types have the sizes of this machine (language.md, section 4), and `char`
  has no sign.
- The compiler checks the formats of `printf` and `scanf`, which have the new
  conversions `%v` and `%b` (language.md, section 4.4).
- What is not in C89 has the values of Linux on x86-64.
- What C's headers define as macros are constants here, or operations of the
  compiler (language.md, section 6.2).
- The functions whose result is memory or something else to give back are
  `nodiscard` (language.md, section 5): `malloc`, `calloc`, `realloc`,
  `aligned_alloc`, `strdup`, `strndup`, `mmap`, `fopen`, `fdopen`, `tmpfile`,
  `popen`, `opendir`, `fdopendir`, `open`, `openat`, `dup`, `socket`,
  `accept`, `accept4` and `fork`. So are those that would be called for
  nothing without it, `toupper` and `tolower`; `read`, `pread`, `recv`,
  `recvfrom`, `fread`, `fgets`, `getline` and `getdelim`, which tell whether
  there was anything; and
  `posix_memalign`, `getentropy` and `tcgetattr`, which tell whether they
  have filled in what they were given.
- `execv`, `execvp` and `execve` take their arguments as `const char *const *`,
  so an array of string literals needs no cast.
- A program that the processor stops says where, with the calls that led
  there, and so does `abort` (language.md, section 4.7).
- `FILE` and `DIR` are known by their names only: a program has pointers to
  them. Members whose names begin with `__`, as those of `jmp_buf`, belong to
  the library.
- The members of `struct lconv` that hold numbers are 127, `SCHAR_MAX`, where C
  has `CHAR_MAX`.

`std` belongs to the library: a program cannot declare a module of that name. A
program can have items with the same names as std's, which then take precedence.

## By subject

| Subject | `std::stdc` | `std::posix` | `std::rinka` |
|---|---|---|---|
| `core` | `NULL`, variable arguments, `assert` |  | places in the source, checked formats, `len` |
| `limits` | ranges of the types, the types of `<stdint.h>` that are at least so large or fast |  | the ranges of `__int128` |
| `types` |  | the integer types of the system, such as `pid_t` |  |
| `errors` | `errno`, its values in C, their texts | the error numbers of the system |  |
| `memory` | the heap, blocks of bytes | mapping files into memory, searching blocks | memory a program cannot go on without, lists that grow, arenas |
| `text` | strings, characters, numbers in text, multibyte characters | strings with a limit, copies on the heap, comparing without case | text that grows, slices of text, numbers that are checked, UTF-8 |
| `io` | streams, formatted input and output | lines of any length, streams on descriptors | whole files, lines as text that grows |
| `files` |  | files by descriptor, pipes, waiting for input |  |
| `fs` | removing, renaming, temporary files | directories, the properties of files, links |  |
| `math` | mathematics, of floating and integer numbers | `M_PI` and `M_E`, random numbers for keys |  |
| `numbers` |  |  | bits, arithmetic that notices an overflow |
| `vectors` |  |  | what the operators do not say about vectors |
| `random` | pseudo-random numbers |  |  |
| `collections` | sorting and searching arrays |  | maps from text to values |
| `date` | the calendar, time zones | the calendar for threads, a time from a date in UTC |  |
| `clocks` |  | precise clocks, sleeping |  |
| `env` | the environment | changing the environment, the options of a command line, the names of the system |  |
| `process` | ending the program, running a command | starting programs and waiting for them |  |
| `signals` | signals | the signals C does not name, handlers that know more, signals that wait |  |
| `terminal` |  | reading single keys, the size of the window |  |
| `jumps` | non-local jumps |  |  |
| `threads` |  | threads, mutexes, conditions, values for each thread |  |
| `atomics` | operations on what threads share |  | a fence |
| `sockets` |  | network connections, looking up addresses |  |
| `calls` |  | calls of Linux by their numbers |  |
| `locale` | the "C" locale |  |  |

## std::stdc

### std::stdc::core

**Types:** `size_t`, `ptrdiff_t`, `wchar_t`, `int8_t`, `int16_t`, `int32_t`,
`int64_t`, `uint8_t`, `uint16_t`, `uint32_t`, `uint64_t`, `intptr_t`,
`uintptr_t`, `intmax_t`, `uintmax_t`, `va_list`

**Constants:** `NULL`

**Compiler operations:** `va_start`, `va_arg`, `va_copy`, `va_end`, `offsetof`,
`assert`

### std::stdc::limits

**Types:** `int_least8_t`, `int_least16_t`, `int_least32_t`, `int_least64_t`,
`uint_least8_t`, `uint_least16_t`, `uint_least32_t`, `uint_least64_t`,
`int_fast8_t`, `int_fast16_t`, `int_fast32_t`, `int_fast64_t`, `uint_fast8_t`,
`uint_fast16_t`, `uint_fast32_t`, `uint_fast64_t`

**Constants of `<limits.h>`:** `CHAR_BIT`, `SCHAR_MIN`, `SCHAR_MAX`,
`UCHAR_MAX`, `CHAR_MIN`, `CHAR_MAX`, `SHRT_MIN`, `SHRT_MAX`, `USHRT_MAX`,
`INT_MIN`, `INT_MAX`, `UINT_MAX`, `LONG_MIN`, `LONG_MAX`, `ULONG_MAX`,
`LLONG_MIN`, `LLONG_MAX`, `ULLONG_MAX`

**Constants of `<stdint.h>`:** `INT8_MIN`, `INT8_MAX`, `UINT8_MAX` and the same
for 16, 32 and 64 bits; these for `INT_LEAST8` and `INT_FAST8` and their other
sizes; `INTPTR_MIN`, `INTPTR_MAX`, `UINTPTR_MAX`, `INTMAX_MIN`, `INTMAX_MAX`,
`UINTMAX_MAX`, `PTRDIFF_MIN`, `PTRDIFF_MAX`, `SIZE_MAX`, `SIG_ATOMIC_MIN`,
`SIG_ATOMIC_MAX`, `WCHAR_MIN`, `WCHAR_MAX`, `WINT_MIN`, `WINT_MAX`

**Constants of `<float.h>`:** `FLT_RADIX`, `FLT_ROUNDS`, `FLT_EVAL_METHOD`,
`DECIMAL_DIG`, `FLT_MANT_DIG`, `FLT_DIG`, `FLT_DECIMAL_DIG`, `FLT_MIN_EXP`,
`FLT_MIN_10_EXP`, `FLT_MAX_EXP`, `FLT_MAX_10_EXP`, `FLT_MAX`, `FLT_EPSILON`,
`FLT_MIN`, `FLT_TRUE_MIN`, and those from `FLT_MANT_DIG` on with `DBL_` too

`CHAR_MIN` is 0 and `CHAR_MAX` 255, as `char` has no sign. There are no `LDBL_`
constants, as there is no `long double`, and no macros like `INT64_C`: a
constant has the type that holds it.

### std::stdc::errors

**Constants:** `EDOM`, `ERANGE`, `EILSEQ`

**Functions:** `strerror`, `perror`

**Compiler operations:** `errno`

`strerror` has a text for each number of `std::posix::errors` too.

### std::stdc::memory

**Functions:** `malloc`, `free`, `calloc`, `aligned_alloc`, `realloc`,
`memcpy`, `memmove`, `memset`, `memcmp`, `memchr`

`free` and `realloc` end the program if the block is not one that `malloc`
gave, or if it is freed already, and say which line called them:

```
free: the block is not one that malloc gave, or it is freed already
    called from list.rkc:41
```

That is a look at a word or two, which notices a second `free` as long as
nothing else has got the memory since. It is no promise to notice each one. The
words before and behind the block are looked at as well: if the program has
written there what the heap cannot have put there, they say
`free: the program has written past the end of the block`, or of the block
before this one. An array of a function, a global object and a string literal
lie where the heap never had memory, and are always noticed.

The heap is made for one thread and for many. A thread does not wait for
another when both allocate and free, unless there are more than 32 of them, and
a block may be freed by another thread than the one that asked for it. A
program need not give memory back in a hurry to have little of it:

- Small blocks, below 1 KB, wait to be used again when they are freed, up to
  8 MB in all threads together.
- Blocks of 256 KB and more have memory of their own from the system. A few
  that are freed are kept for the next ones, up to 32 MB, and never more than
  the program has had in use.
- The rest is free memory that later blocks are cut from. When 8 MB of it are
  free at the end of the heap, the system gets them back.

`realloc` makes a block larger where it is, if the memory behind it is free,
and then takes up to an eighth more than asked for; a block that is at most an
eighth too large stays as it is. So text that grows a little at a time does
not make work each time.

### std::stdc::text

**Constants:** `MB_CUR_MAX`, `MB_LEN_MAX`

**Functions:** `strlen`, `strcpy`, `strncpy`, `strcat`, `strncat`, `strcmp`,
`strncmp`, `strcoll`, `strxfrm`, `strchr`, `strrchr`, `strspn`, `strcspn`,
`strpbrk`, `strstr`, `strtok`, `isupper`, `islower`, `isdigit`, `isalpha`,
`isalnum`, `iscntrl`, `isprint`, `isgraph`, `ispunct`, `isspace`, `isblank`,
`isxdigit`, `tolower`, `toupper`, `strtol`, `strtoul`, `atoi`, `atol`,
`strtod`, `atof`, `strtoll`, `strtoull`, `atoll`, `strtof`, `mbtowc`, `mblen`,
`wctomb`, `mbstowcs`, `wcstombs`

The last five convert between UTF-8 and wide characters, as `%ls` and `%lc` do.
C leaves it to the library what a character's bytes are in the "C" locale; here
they are UTF-8, as in the text of a program. With `-glibc` only ASCII can be
converted.

### std::stdc::io

**Types:** `FILE`, `fpos_t`

**Constants:** `_IOFBF`, `_IOLBF`, `_IONBF`, `BUFSIZ`, `EOF`, `FOPEN_MAX`,
`FILENAME_MAX`, `SEEK_SET`, `SEEK_CUR`, `SEEK_END`

**Objects:** `stdin`, `stdout`, `stderr`

**Functions:** `fopen`, `fclose`, `freopen`, `fflush`, `setvbuf`, `setbuf`,
`fputc`, `fwrite`, `fputs`, `puts`, `putc`, `putchar`, `fgetc`, `getc`,
`getchar`, `ungetc`, `fgets`, `fread`, `fseek`, `ftell`, `rewind`, `fgetpos`,
`fsetpos`, `clearerr`, `feof`, `ferror`, `vfprintf`, `vsprintf`, `vsnprintf`,
`vprintf`, `fprintf`, `printf`, `sprintf`, `snprintf`, `fscanf`, `scanf`,
`sscanf`, `vfscanf`, `vscanf`, `vsscanf`

`fopen` takes the `x` of C11 after `w` or `a`: `"wx"` makes the file, and
returns `NULL` with `EEXIST` if there is one already.

### std::stdc::fs

**Constants:** `L_tmpnam`, `TMP_MAX`

**Functions:** `remove`, `rename`, `tmpnam`, `tmpfile`

### std::stdc::math

**Types:** `div_t`, `ldiv_t`, `lldiv_t`

**Constants:** `HUGE_VAL`, `INFINITY`, `NAN`, `FP_NAN`, `FP_INFINITE`,
`FP_ZERO`, `FP_SUBNORMAL`, `FP_NORMAL`, `HUGE_VALF`, `FP_ILOGB0`, `FP_ILOGBNAN`,
`MATH_ERRNO`, `MATH_ERREXCEPT`, `math_errhandling`

**Functions:** `sqrt`, `fabs`, `floor`, `ceil`, `fmod`, `abs`, `labs`, `llabs`,
`div`, `ldiv`, `lldiv`, `frexp`, `modf`, `ldexp`, `sin`, `cos`, `tan`, `atan`,
`atan2`, `asin`, `acos`, `isnan`, `isinf`, `isfinite`, `isnormal`, `fpclassify`,
`signbit`, `isgreater`, `isgreaterequal`, `isless`, `islessequal`,
`islessgreater`, `isunordered`, `exp`, `exp2`, `expm1`, `cosh`, `sinh`, `tanh`,
`asinh`, `acosh`, `atanh`, `log`, `log10`, `log2`, `log1p`, `ilogb`, `logb`,
`pow`, `cbrt`, `hypot`, `scalbn`, `scalbln`, `copysign`, `nan`, `trunc`,
`round`, `rint`, `nearbyint`, `lround`, `lrint`, `llround`, `llrint`, `fmin`,
`fmax`, `fdim`, `remainder`, `remquo`, `nextafter`, `fma`, `erf`, `erfc`,
`tgamma`, `lgamma`

Each of these from `sqrt` to `lgamma` that takes a `double`, but for those from
`isnan` to `isunordered`, has a second version for a `float`, with an `f` at the
end of its name: `sqrtf`, `sinf`, `powf`, `fmaf`.

That is all of C99's `<math.h>` but for the third version, for `long double`.
What C has as macros, from `isnan` to `isunordered`, are functions here, which
work for a `float` too.

The results are the number nearest to the true one, or in rare cases the one
next to that: each function works in the 64 bits of precision that the
processor has for it, and rounds once at the end. One case is outside of that:
below 0, `lgamma` crosses 0 between the whole numbers, and within a thousandth
of such a place its error is small against 1, and not against its result.

### std::stdc::random

**Constants:** `RAND_MAX`

**Functions:** `srand`, `rand`

### std::stdc::collections

**Functions:** `qsort`, `bsearch`

### std::stdc::date

**Types:** `struct timespec`, `clock_t`, `time_t`, `struct tm`

**Constants:** `CLOCKS_PER_SEC`, `TIME_UTC`

**Functions:** `time`, `clock`, `difftime`, `gmtime`, `localtime`, `mktime`,
`asctime`, `ctime`, `strftime`, `timespec_get`

The local zone is what `TZ` says, a rule such as `CET-1CEST,M3.5.0,M10.5.0/3`
or the name of a zone file such as `Europe/Berlin`, or else `/etc/localtime`.
`strftime` has all the conversions of C99, among them `%F` and `%T` for
`2024-12-30` and `15:04:09`, `%z` for `+0100`, and `%G`, `%V` and `%u` for the
year, week and day of ISO 8601. The names of days and months are English. A
format that is a string literal is checked when it is compiled: it is an error
if a conversion does not exist, and also if `%m`, the month, follows the hour or
`%M`, the minute, stands in a date.

### std::stdc::env

**Functions:** `getenv`

### std::stdc::process

**Constants:** `EXIT_SUCCESS`, `EXIT_FAILURE`

**Functions:** `atexit`, `exit`, `system`, `abort`, `_Exit`, `quick_exit`,
`at_quick_exit`

### std::stdc::signals

**Types:** `sig_atomic_t`

**Constants:** `SIGINT`, `SIGILL`, `SIGABRT`, `SIGFPE`, `SIGSEGV`, `SIGTERM`,
`SIG_DFL`, `SIG_IGN`, `SIG_ERR`

**Functions:** `signal`, `raise`

### std::stdc::jumps

**Types:** `jmp_buf`

**Functions:** `setjmp`, `longjmp`

The variables of a function that calls `setjmp` have the values after a
`longjmp` that they had before it, without `volatile`: they stay in memory, and
the function is not optimized. A loop that has to be fast belongs in a function
of its own.

### std::stdc::locale

**Types:** `struct lconv`

**Constants:** `LC_CTYPE`, `LC_NUMERIC`, `LC_TIME`, `LC_COLLATE`,
`LC_MONETARY`, `LC_ALL`

**Functions:** `setlocale`, `localeconv`

### std::stdc::atomics

**Compiler operations:** `atomic_load`, `atomic_store`, `atomic_exchange`,
`atomic_compare_exchange_strong`, `atomic_compare_exchange_weak`,
`atomic_fetch_add`, `atomic_fetch_sub`, `atomic_fetch_and`, `atomic_fetch_or`,
`atomic_fetch_xor`

They are described in language.md, section 9.3. The strong and the weak
exchange are the same on this processor.

## std::posix

### std::posix::types

The names that POSIX has for the integers of the system's interface, with the
sizes they have on x86-64 Linux. Each is another name for one of C's types, so
`%d` prints a `pid_t` and `%ld` an `off_t`.

| Types | They are |
|---|---|
| `pid_t`, `clockid_t` | `int` |
| `mode_t`, `uid_t`, `gid_t`, `id_t`, `socklen_t`, `in_addr_t`, `useconds_t` | `unsigned` |
| `sa_family_t`, `in_port_t` | `unsigned short` |
| `ssize_t`, `off_t`, `blksize_t`, `blkcnt_t`, `suseconds_t` | `long` |
| `dev_t`, `ino_t`, `nlink_t`, `nfds_t`, `rlim_t` | `unsigned long` |

### std::posix::errors

**Constants:** `EPERM`, `ENOENT`, `ESRCH`, `EINTR`, `EIO`, `ENXIO`, `E2BIG`,
`ENOEXEC`, `EBADF`, `ECHILD`, `EAGAIN`, `EWOULDBLOCK`, `ENOMEM`, `EACCES`,
`EFAULT`, `EBUSY`, `EEXIST`, `EXDEV`, `ENODEV`, `ENOTDIR`, `EISDIR`, `EINVAL`,
`ENFILE`, `EMFILE`, `ENOTTY`, `ETXTBSY`, `EFBIG`, `ENOSPC`, `ESPIPE`, `EROFS`,
`EMLINK`, `EPIPE`, `EDEADLK`, `ENAMETOOLONG`, `ENOLCK`, `ENOSYS`, `ENOTEMPTY`,
`ELOOP`, `ENOMSG`, `EIDRM`, `ENOLINK`, `EPROTO`, `EMULTIHOP`, `EBADMSG`,
`EOVERFLOW`, `ENOTSOCK`, `EDESTADDRREQ`, `EMSGSIZE`, `EPROTOTYPE`,
`ENOPROTOOPT`, `EPROTONOSUPPORT`, `ESOCKTNOSUPPORT`, `EOPNOTSUPP`, `ENOTSUP`,
`EPFNOSUPPORT`, `EAFNOSUPPORT`, `EADDRINUSE`, `EADDRNOTAVAIL`, `ENETDOWN`,
`ENETUNREACH`, `ENETRESET`, `ECONNABORTED`, `ECONNRESET`, `ENOBUFS`, `EISCONN`,
`ENOTCONN`, `ETIMEDOUT`, `ECONNREFUSED`, `EHOSTUNREACH`, `EALREADY`,
`EINPROGRESS`, `ESTALE`, `EDQUOT`, `ECANCELED`, `EOWNERDEAD`, `ENOTRECOVERABLE`

### std::posix::memory

**Constants:** `PROT_NONE`, `PROT_READ`, `PROT_WRITE`, `PROT_EXEC`,
`MAP_SHARED`, `MAP_PRIVATE`, `MAP_FIXED`, `MAP_ANONYMOUS`, `MAP_ANON`,
`MAP_NORESERVE`, `MAP_STACK`, `MS_ASYNC`, `MS_INVALIDATE`, `MS_SYNC`,
`MAP_FAILED`

**Functions:** `memmem`, `mmap`, `munmap`, `mprotect`, `msync`, `posix_memalign`

`munmap`, `mprotect` and `msync` belong to `mmap`, which maps files into memory.
`memmem(s, n, t, m)` is where the `m` bytes at `t` first are in the `n` at `s`,
or `NULL`.

`posix_memalign(&p, align, n)` is `aligned_alloc` with an error as its result,
and `free` takes what it gives.

### std::posix::text

**Functions:** `strlcpy`, `strlcat`, `strtok_r`, `strsep`, `strcasecmp`,
`strncasecmp`, `strnlen`, `strchrnul`, `stpcpy`, `strdup`, `strndup`,
`strsignal`

`strlcpy(d, s, n)` and `strlcat(d, s, n)` copy and add as much of `s` as fits
into the `n` bytes of `d`, and always end the text. Their result is the length
that the whole text has, so that `n` or more says that it was cut off. `strsep`
takes fields apart as `strtok_r` does, but finds the empty ones too.

`strchrnul(s, c)` is the first `c` in `s`, or where `s` ends.

### std::posix::io

**Functions:** `getline`, `getdelim`, `flockfile`, `funlockfile`, `fileno`,
`fdopen`, `dprintf`, `vdprintf`, `fseeko`, `ftello`

`getline` and `getdelim` read lines of any length. `fileno` and `fdopen` connect
streams with the descriptors of `std::posix::files`, and `flockfile` keeps a
stream for one thread. `dprintf` prints to a descriptor, and its format is
checked as that of `printf` is.

### std::posix::files

**Types:** `struct pollfd`, `fd_set`, `struct flock`

**Constants:** `STDIN_FILENO`, `STDOUT_FILENO`, `STDERR_FILENO`, `O_RDONLY`,
`O_WRONLY`, `O_RDWR`, `O_CREAT`, `O_EXCL`, `O_NOCTTY`, `O_TRUNC`, `O_APPEND`,
`O_NONBLOCK`, `O_DIRECTORY`, `O_NOFOLLOW`, `O_CLOEXEC`, `O_DSYNC`, `O_SYNC`,
`O_ACCMODE`, `F_DUPFD`, `F_GETFD`, `F_SETFD`, `F_GETFL`, `F_SETFL`,
`F_DUPFD_CLOEXEC`, `FD_CLOEXEC`, `F_GETLK`, `F_SETLK`, `F_SETLKW`, `F_RDLCK`,
`F_WRLCK`, `F_UNLCK`, `LOCK_SH`, `LOCK_EX`, `LOCK_NB`, `LOCK_UN`, `F_OK`,
`X_OK`, `W_OK`, `R_OK`, `POLLIN`, `POLLPRI`, `POLLOUT`, `POLLERR`, `POLLHUP`,
`POLLNVAL`, `FIONREAD`, `FIONBIO`, `FD_SETSIZE`, `PIPE_BUF`

**Functions:** `open`, `openat`, `close`, `read`, `write`, `pread`, `pwrite`,
`lseek`, `ftruncate`, `fsync`, `dup`, `dup2`, `pipe`, `pipe2`, `fcntl`, `flock`,
`ioctl`, `isatty`, `poll`, `ppoll`, `select`, `FD_ZERO`, `FD_SET`, `FD_CLR`,
`FD_ISSET`

Files by descriptor, a small number, without a buffer. `fileno` and `fdopen` of
`std::posix::io` connect them with streams. `select` does less than `poll`: it
knows only descriptors below `FD_SETSIZE`, 1024. With a larger one, `FD_SET`
ends the program, where C writes outside of the set.

`flock` locks a whole file, and `fcntl` with `F_SETLK` a part of one, which a
`struct flock` names.

`openat(dir, path, flags)` opens a path that begins in the directory with the
descriptor `dir`, so that nobody can exchange what is above it meanwhile.
`ppoll` waits for a `timespec`, and lets other signals through than usual while
it does.

### std::posix::fs

**Types:** `struct dirent`, `DIR`, `struct stat`

**Constants:** `DT_UNKNOWN`, `DT_FIFO`, `DT_CHR`, `DT_DIR`, `DT_BLK`, `DT_REG`,
`DT_LNK`, `DT_SOCK`, `S_IFMT`, `S_IFSOCK`, `S_IFLNK`, `S_IFREG`, `S_IFBLK`,
`S_IFDIR`, `S_IFCHR`, `S_IFIFO`, `S_ISUID`, `S_ISGID`, `S_ISVTX`, `S_IRWXU`,
`S_IRUSR`, `S_IWUSR`, `S_IXUSR`, `S_IRWXG`, `S_IRGRP`, `S_IWGRP`, `S_IXGRP`,
`S_IRWXO`, `S_IROTH`, `S_IWOTH`, `S_IXOTH`, `AT_FDCWD`, `AT_SYMLINK_NOFOLLOW`,
`AT_REMOVEDIR`, `UTIME_NOW`, `UTIME_OMIT`, `PATH_MAX`, `NAME_MAX`

**Functions:** `mkstemp`, `mkdtemp`, `mkdir`, `rmdir`, `chdir`, `getcwd`,
`opendir`, `fdopendir`, `dirfd`, `readdir`, `rewinddir`, `closedir`, `S_ISREG`,
`S_ISDIR`, `S_ISLNK`, `S_ISCHR`, `S_ISBLK`, `S_ISFIFO`, `S_ISSOCK`, `stat`,
`fstat`, `lstat`, `access`, `chmod`, `fchmod`, `chown`, `fchown`, `lchown`,
`umask`, `truncate`, `utimensat`, `futimens`, `unlink`, `unlinkat`, `link`,
`symlink`, `readlink`, `realpath`, `mkfifo`

`stat` fills in a `struct stat`. It has the times of a file twice: `st_mtime` is
in seconds, as `time` counts them, and `st_mtim` is a `struct timespec` with
nanoseconds. So are `st_atime` and `st_ctime`.

`openat`, `unlinkat`, `utimensat` and `fdopendir` work from a directory that is
open: `dirfd` is the descriptor of one that `opendir` gave, and `AT_FDCWD` the
current one. `unlinkat` with `AT_REMOVEDIR` removes a directory.

### std::posix::math

**Constants:** `M_PI`, `M_E`

**Functions:** `getentropy`

`getentropy(p, n)` fills up to 256 bytes with random ones from the system. They
are good for keys and passwords, as those of `rand` are not.

### std::posix::clocks

**Types:** `struct timeval`

**Constants:** `CLOCK_REALTIME`, `CLOCK_MONOTONIC`, `CLOCK_PROCESS_CPUTIME_ID`,
`CLOCK_THREAD_CPUTIME_ID`

**Functions:** `clock_gettime`, `clock_getres`, `gettimeofday`, `nanosleep`,
`sleep`, `usleep`

`clock_gettime` with `CLOCK_MONOTONIC` measures how long something takes. Its
`timespec` is of `std::stdc::date`, as C11 has it.

### std::posix::date

**Functions:** `timegm`, `gmtime_r`, `localtime_r`, `asctime_r`, `ctime_r`,
`tzset`

`gmtime`, `localtime`, `asctime` and `ctime` of C each have one result, which
the next call changes, also a call of another thread. Those with `_r` at the end
put it where the caller says. `timegm` is `mktime` for a time of UTC: it undoes
`gmtime`, whatever the zone. `tzset` is seldom needed, as every function looks
at `TZ` itself.

### std::posix::env

**Types:** `struct utsname`, `struct option`

**Constants:** `_SC_PAGESIZE`, `_SC_NPROCESSORS_ONLN`, `no_argument`,
`required_argument`, `optional_argument`, `HOST_NAME_MAX`

**Variables:** `optarg`, `optind`, `opterr`, `optopt`

**Functions:** `setenv`, `unsetenv`, `getopt`, `getopt_long`, `sysconf`,
`uname`, `gethostname`

`sysconf(_SC_NPROCESSORS_ONLN)` is the number of processors that the program
may run on, which is the number of threads worth starting, and
`sysconf(_SC_PAGESIZE)` the size of a page of memory. For anything else it
returns -1 with `EINVAL`.

`getopt` reads the options of a command line as POSIX has them: `-v`, `-o file`
or `-ofile`, and several letters after one `-`. It stops at the first argument
that is no option, or after `--`, and `argv[optind]` is the first of the rest.

```c
import std;

int main(int argc, char **argv)
{
    const char *output = "a.out";
    bool verbose = false;
    int c;

    while ((c = getopt(argc, argv, "vo:")) != -1)
        switch (c)
        {
        case 'v':
            verbose = true;
            break;
        case 'o':
            output = optarg;
            break;
        default:
            return 2;           /* getopt has said what is wrong */
        }
    if (verbose)
        printf("%v files to %s\n", argc - optind, output);
    return 0;
}
```

`getopt_long` adds options with names, `--output=file` or `--output file`, from
a list of `struct option`. It too stops at the first argument that is no option.

With `-glibc`, both go on after such an argument and move it to the end, unless
the letters begin with a `+`. The `+` does no harm in `std`.

### std::posix::process

**Types:** `struct rlimit`, `struct rusage`, `cpu_set_t`

**Constants:** `WNOHANG`, `WUNTRACED`, `WCONTINUED`, `RLIM_INFINITY`,
`RLIMIT_CPU`, `RLIMIT_FSIZE`, `RLIMIT_DATA`, `RLIMIT_STACK`, `RLIMIT_CORE`,
`RLIMIT_NPROC`, `RLIMIT_NOFILE`, `RLIMIT_MEMLOCK`, `RLIMIT_AS`, `RUSAGE_SELF`,
`RUSAGE_CHILDREN`, `CPU_SETSIZE`

**Functions:** `_exit`, `getpid`, `getppid`, `getuid`, `geteuid`, `getgid`,
`getegid`, `fork`, `execve`, `execv`, `execvp`, `execl`, `execlp`, `waitpid`,
`wait`, `kill`, `setsid`, `popen`, `pclose`, `WIFEXITED`, `WEXITSTATUS`,
`WIFSIGNALED`, `WTERMSIG`, `WIFSTOPPED`, `WSTOPSIG`, `getrlimit`, `setrlimit`,
`getrusage`, `sched_getaffinity`, `sched_setaffinity`, `sched_getcpu`,
`CPU_ZERO`, `CPU_SET`, `CPU_CLR`, `CPU_ISSET`, `CPU_COUNT`

A program starts another one by `fork`, `execvp` and `waitpid`, or by `system`
and `popen`. `WIFEXITED` and those after it take the status apart that `waitpid`
and `pclose` give. `getrusage` says how much time and memory a process or its
children have used.

`sched_getaffinity(0, sizeof set, &set)` says on which processors the thread may
run, and `CPU_COUNT(&set)` how many they are: so many threads can work at once.

### std::posix::signals

**Types:** `sigset_t`, `struct sigaction`, `siginfo_t`, `union sigval`,
`stack_t`, `ucontext_t`, `mcontext_t`

**Constants:** `SIGHUP`, `SIGQUIT`, `SIGTRAP`, `SIGBUS`, `SIGKILL`, `SIGUSR1`,
`SIGUSR2`, `SIGPIPE`, `SIGALRM`, `SIGCHLD`, `SIGCONT`, `SIGSTOP`, `SIGTSTP`,
`SIGTTIN`, `SIGTTOU`, `SIGURG`, `SIGXCPU`, `SIGXFSZ`, `SIGVTALRM`, `SIGPROF`,
`SIGWINCH`, `SIGIO`, `SIGPOLL`, `SIGSYS`, `SIGRTMIN`, `SIGRTMAX`,
`SA_NOCLDSTOP`, `SA_NOCLDWAIT`, `SA_SIGINFO`, `SA_ONSTACK`, `SA_RESTART`,
`SA_NODEFER`, `SA_RESETHAND`, `SIG_BLOCK`, `SIG_UNBLOCK`, `SIG_SETMASK`,
`SS_ONSTACK`, `SS_DISABLE`, `SIGSTKSZ`, `MINSIGSTKSZ`, `REG_R8`, `REG_R9`,
`REG_R10`, `REG_R11`, `REG_R12`, `REG_R13`, `REG_R14`, `REG_R15`, `REG_RDI`,
`REG_RSI`, `REG_RBP`, `REG_RBX`, `REG_RDX`, `REG_RAX`, `REG_RCX`, `REG_RSP`,
`REG_RIP`, `REG_EFL`, `REG_CSGSFS`, `REG_ERR`, `REG_TRAPNO`, `REG_OLDMASK`,
`REG_CR2`

**Functions:** `sigemptyset`, `sigfillset`, `sigaddset`, `sigdelset`,
`sigismember`, `sigaction`, `sigprocmask`, `sigsuspend`, `sigaltstack`, `pause`,
`alarm`

`signal` and `raise` of `std::stdc::signals` take these signals too, and
`signal` is enough for most handlers. `sigaction` takes a `struct sigaction`.

A handler with `SA_ONSTACK` runs on the stack that `sigaltstack` has named for
the thread. The third argument of one with `SA_SIGINFO` is a `ucontext_t`:
`uc_mcontext.gregs[REG_RIP]` is where the program was.

### std::posix::terminal

**Types:** `struct termios`, `struct winsize`

**Constants:** `NCCS`, `IGNBRK`, `BRKINT`, `IGNPAR`, `PARMRK`, `INPCK`,
`ISTRIP`, `INLCR`, `IGNCR`, `ICRNL`, `IXON`, `IXANY`, `IXOFF`, `OPOST`, `ONLCR`,
`CSIZE`, `CS5`, `CS6`, `CS7`, `CS8`, `CSTOPB`, `CREAD`, `PARENB`, `PARODD`,
`HUPCL`, `CLOCAL`, `ISIG`, `ICANON`, `ECHO`, `ECHOE`, `ECHOK`, `ECHONL`,
`NOFLSH`, `TOSTOP`, `IEXTEN`, `VINTR`, `VQUIT`, `VERASE`, `VKILL`, `VEOF`,
`VTIME`, `VMIN`, `VSTART`, `VSTOP`, `VSUSP`, `VEOL`, `TCSANOW`, `TCSADRAIN`,
`TCSAFLUSH`, `TCIFLUSH`, `TCOFLUSH`, `TCIOFLUSH`, `TIOCGWINSZ`, `TIOCSWINSZ`

**Functions:** `tcgetattr`, `tcsetattr`, `tcflush`, `tcdrain`, `cfmakeraw`

A terminal keeps a line until its end and shows what is typed. These turn that
off for a program that wants every key at once:

```c
import std;

void main(void)
{
    struct termios before, raw;
    char key;

    if (tcgetattr(STDIN_FILENO, &before) < 0)
        return;                 /* it is no terminal */
    raw = before;
    raw.c_lflag &= ~(ICANON | ECHO);
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
    defer tcsetattr(STDIN_FILENO, TCSAFLUSH, &before);

    while (read(STDIN_FILENO, &key, 1) == 1 && key != 'q')
        printf("%d\n", key);
}
```

`ioctl(fd, TIOCGWINSZ, &size)` tells how large it is, in a `struct winsize`.

### std::posix::threads

**Types:** `pthread_t`, `pthread_attr_t`, `pthread_mutex_t`,
`pthread_mutexattr_t`, `pthread_cond_t`, `pthread_condattr_t`, `pthread_once_t`,
`pthread_rwlock_t`, `pthread_rwlockattr_t`, `pthread_key_t`, `sem_t`

**Constants:** `PTHREAD_CREATE_JOINABLE`, `PTHREAD_CREATE_DETACHED`,
`PTHREAD_ONCE_INIT`, `PTHREAD_STACK_MIN`, `PTHREAD_KEYS_MAX`,
`PTHREAD_DESTRUCTOR_ITERATIONS`, `SEM_VALUE_MAX`

**Functions:** `pthread_create`, `pthread_exit`, `pthread_join`,
`pthread_detach`, `pthread_self`, `pthread_equal`, `sched_yield`,
`pthread_attr_init`, `pthread_attr_destroy`, `pthread_attr_setstacksize`,
`pthread_attr_setdetachstate`, `pthread_attr_getstacksize`,
`pthread_attr_getdetachstate`, `pthread_attr_getstack`, `pthread_getattr_np`,
`pthread_mutex_init`, `pthread_mutex_destroy`, `pthread_mutex_lock`,
`pthread_mutex_trylock`, `pthread_mutex_unlock`, `pthread_cond_init`,
`pthread_cond_destroy`, `pthread_cond_wait`, `pthread_cond_timedwait`,
`pthread_cond_signal`, `pthread_cond_broadcast`, `pthread_rwlock_init`,
`pthread_rwlock_destroy`, `pthread_rwlock_rdlock`, `pthread_rwlock_wrlock`,
`pthread_rwlock_tryrdlock`, `pthread_rwlock_trywrlock`,
`pthread_rwlock_timedrdlock`, `pthread_rwlock_timedwrlock`,
`pthread_rwlock_unlock`, `pthread_key_create`, `pthread_key_delete`,
`pthread_getspecific`, `pthread_setspecific`, `pthread_once`, `pthread_kill`,
`pthread_sigmask`, `sem_init`, `sem_destroy`, `sem_wait`, `sem_trywait`,
`sem_timedwait`, `sem_post`, `sem_getvalue`

These functions return 0, or an error of `std::posix::errors`, and do not set
`errno`; but those of semaphores return -1 and do. An object that is 0
throughout is ready for use, so `pthread_mutex_t lock = { 0 };` is an unlocked
mutex, and so is `pthread_mutex_t lock;` outside of functions. Streams, `malloc`
and the rest of `std` can be used by several threads at once, except for
functions that C describes as having a result of their own, such as `strtok` and
`localtime`.

A `pthread_rwlock_t` is for what is read often and written seldom: any number of
threads have it with `pthread_rwlock_rdlock`, or one with
`pthread_rwlock_wrlock`. Who reads does not wait for those who wait to write.

A `pthread_key_t` has a value for each thread, as `thread_local` objects do,
which are simpler and faster. What it adds is a function that is called with the
value when the thread ends. `pthread_getattr_np(thread, &attr)` and
`pthread_attr_getstack(&attr, &low, &size)` say where the stack of a thread is.

### std::posix::sockets

**Types:** `struct sockaddr`, `struct in_addr`, `struct sockaddr_in`,
`struct in6_addr`, `struct sockaddr_in6`, `struct sockaddr_un`,
`struct sockaddr_storage`, `struct addrinfo`

**Constants:** `SOCK_STREAM`, `SOCK_DGRAM`, `SOCK_NONBLOCK`, `SOCK_CLOEXEC`,
`SOL_SOCKET`, `IPPROTO_IP`, `IPPROTO_TCP`, `IPPROTO_UDP`, `IPPROTO_IPV6`,
`SO_REUSEADDR`, `SO_ERROR`, `SO_BROADCAST`, `SO_SNDBUF`, `SO_RCVBUF`,
`SO_KEEPALIVE`, `SO_REUSEPORT`, `SO_RCVTIMEO`, `SO_SNDTIMEO`, `TCP_NODELAY`,
`IPV6_V6ONLY`, `SHUT_RD`, `SHUT_WR`, `SHUT_RDWR`, `MSG_PEEK`, `MSG_DONTWAIT`,
`MSG_WAITALL`, `MSG_NOSIGNAL`, `SOMAXCONN`, `AF_UNSPEC`, `AF_UNIX`, `AF_INET`,
`AF_INET6`, `INADDR_ANY`, `INADDR_LOOPBACK`, `INADDR_BROADCAST`,
`INET_ADDRSTRLEN`, `INET6_ADDRSTRLEN`, `AI_PASSIVE`, `AI_CANONNAME`,
`AI_NUMERICHOST`, `AI_NUMERICSERV`, `EAI_NONAME`, `EAI_AGAIN`, `EAI_FAIL`,
`EAI_FAMILY`, `EAI_SOCKTYPE`, `EAI_SERVICE`, `EAI_MEMORY`, `EAI_SYSTEM`

**Functions:** `socket`, `socketpair`, `bind`, `listen`, `accept`, `accept4`,
`connect`, `shutdown`, `send`, `sendto`, `recv`, `recvfrom`, `setsockopt`,
`getsockopt`, `getsockname`, `getpeername`, `htons`, `ntohs`, `htonl`, `ntohl`,
`inet_pton`, `inet_ntop`, `gai_strerror`, `getaddrinfo`, `freeaddrinfo`

`getaddrinfo` knows numbers, `localhost` and the names in `/etc/hosts`, and asks
the servers in `/etc/resolv.conf` for others.

### std::posix::calls

**Constants:** `SYS_read` to `SYS_lsm_list_modules`

**Functions:** `syscall`

`syscall(SYS_gettid)` calls Linux by a number, with up to 6 more arguments, for
what no function is there. The constants have the names of the calls after
`SYS_`: all of x86-64 as of Linux 6.8.

## std::rinka

### std::rinka::core

**Types:** `Location`, `Format`

**Compiler operations:** `len`, `here`

`len` is described in language.md, section 4.5. `Location` and `here` say where
something is in the source, and `Format` is for functions that print
(language.md, section 5.6).

### std::rinka::limits

**Constants:** `I128_MIN`, `I128_MAX`, `U128_MAX`

The ranges of `__int128` and `unsigned __int128`, which C has no names for.

### std::rinka::atomics

**Compiler operations:** `atomic_fence`

It is C's `atomic_thread_fence`, for the only order of memory there is here.

### std::rinka::memory

**Memory or no return:** `need`, `resize`, `grow`, `no_memory`, `at_no_memory`

`malloc` returns `NULL` when there is no memory, for the program that can do
something about it. Most can only stop, and these stop for them: they write
`out of memory` to standard error and end the program by `abort`.
`at_no_memory(f)` has `f` called first, which may end the program in its own
way.

| Function | Result |
|---|---|
| `void *need(size_t size)` | a new block of `size` bytes, which are zero |
| `void *resize(void *block, size_t size)` | the block with a new size, as `realloc` gives it |
| `void *grow(void *list, size_t n, size_t size)` | a list of `n` elements of `size` bytes with room for one more |
| `void no_memory()` | does what these do without memory |

`grow` is how an array gets as long as it needs to be. The list is `NULL` while
it is empty, grows only by `grow` and by one element at a time, though it may
lose any number in between, and is given back by `free`. Its room doubles, so
adding n elements costs n steps:

```c
import std;

void main(void)
{
    int *squares = NULL;
    size_t n = 0;

    for (int i = 1; i <= 1000; i++)
    {
        squares = grow(squares, n, sizeof squares[0]);
        squares[n++] = i * i;
    }
    printf("%v squares, the last is %v\n", n, squares[n - 1]);
    free(squares);
}
```

**Arenas:** `Arena`, `arena_alloc`, `arena_strdup`, `arena_copy`,
`arena_free`

An arena hands out blocks that are given back all at once: the nodes of a tree,
or what one request needs. A block costs a few instructions, and nothing has to
keep track of it. Without memory, these do not return either.

| Function | Result |
|---|---|
| `void *arena_alloc(Arena *a, size_t size)` | a block of `size` bytes, which are zero, aligned for any type |
| `char *arena_strdup(Arena *a, const char *s)` | a copy of the string in the arena |
| `char[] arena_copy(Arena *a, const char[] s)` | a copy of the bytes in the arena, with a zero behind them, so that its `ptr` is a string |
| `void arena_free(Arena *a)` | gives back all blocks; the arena is empty and can be used again |

An `Arena` of zeros is an empty one, `Arena a = { 0 };`. Its member `used` is
the number of bytes of its blocks.

```c
import std;

typedef struct Node Node;
struct Node
{
    const char *name;
    Node *next;
};

void main(void)
{
    Arena a = { 0 };
    Node *list = NULL;
    char name[16];

    for (int i = 0; i < 3; i++)
    {
        Node *n = arena_alloc(&a, sizeof(Node));

        sprintf(name, "node %v", i);
        n->name = arena_strdup(&a, name);
        n->next = list;
        list = n;
    }
    for (Node *n = list; n; n = n->next)
        printf("%s\n", n->name);
    arena_free(&a);
}
```

### std::rinka::text

**Text that grows:** `Text`, `text_write`, `text_puts`, `text_putc`,
`text_printf`, `text_vprintf`, `text_slice`, `text_cut`, `text_clear`,
`text_free`

A `Text` is a string that gets longer as it is added to. One of zeros is empty,
`Text t = { NULL };`. Its member `bytes` is the text, which ends with a zero
like any string, and `size` its length without that. `bytes` is `NULL` until
something is added, and adding may move it. Without memory, these functions do
not return (see `std::rinka::memory`).

| Function | Adds |
|---|---|
| `text_write(Text *t, const char[] s)` | the bytes of a slice, or of a string literal |
| `text_puts(Text *t, const char *s)` | a string |
| `text_putc(Text *t, char c)` | one byte |
| `text_printf(Text *t, Format format, ...)` | what `printf` would print; the format is checked |
| `text_vprintf(Text *t, const char *format, va_list ap)` | the same, for a function that has a `va_list` |

`const char[] text_slice(const Text *t)` is the text as a slice, which is good
until more is added. `text_cut(&t, size)` keeps only the first `size` bytes, if
there are more: `text_cut(&t, t.size - 1)` takes away the last one, and nothing
from an empty text. `text_clear` makes it empty and keeps its memory for what
comes next, and `text_free` gives the memory back.

```c
import std;

void main(void)
{
    Text t = { NULL };

    for (int i = 1; i <= 5; i++)
        text_printf(&t, "%v%s", i * i, i < 5 ? ", " : "");
    text_puts(&t, " are squares");
    printf("%s (%v bytes)\n", t.bytes, t.size);
    text_free(&t);
}
```

**Slices of text:** `string_slice`, `new_string`, `slice_equal`,
`slice_compare`, `slice_starts`, `slice_ends`, `slice_find`, `slice_find_last`,
`slice_trim`, `next_line`, `next_word`, `next_part`

A string of C ends where its zero is, so a part of it has to be copied or cut
out with a zero. A slice (language.md, section 4.6) knows its length: a part
of a text is a slice that points into it. A string literal and an array become
one by themselves, and `%v` prints one. All of these take `const char[]`:

| Function | Result |
|---|---|
| `string_slice(const char *s)` | the bytes of a string, without its zero |
| `new_string(s)` | the other way: a new string, which `free` gives back |
| `slice_equal(a, b)` | whether both have the same bytes |
| `slice_compare(a, b)` | less than 0, 0 or more, as `strcmp` |
| `slice_starts(s, start)`, `slice_ends(s, end)` | whether `s` begins or ends so |
| `slice_find(s, part)`, `slice_find_last(s, part)` | where `part` first or last is in `s`, or -1 |
| `slice_trim(s)` | `s` without the spaces, tabs and ends of lines around it |

The last three take the next piece off the front of what is left, and are
`false` when there is none:

| Function | A piece |
|---|---|
| `next_line(&rest, &line)` | ends with `\n` or `\r\n`, which is not part of it |
| `next_word(&rest, &word)` | stands between spaces, tabs and ends of lines |
| `next_part(&rest, separator, &part)` | stands between separators, and may be empty |

```c
import std;

void main(void)
{
    const char[] rest = "[server]\nport = 8080\nname=rinka\n", line, key;

    while (next_line(&rest, &line))
        if (!slice_starts(line, "[") && next_part(&line, "=", &key))
            printf("%v is '%v'\n", slice_trim(key), slice_trim(line));
}
```

What is left behind the last separator has no address: `rest.ptr` is `NULL`
then, which tells a line without `=` from one that ends with it.

**Numbers in text:** `parse_int`, `parse_long`, `parse_ulong`, `parse_double`,
`parse_digits`

`atoi` takes what it can read for a number and says nothing about the rest.
`parse_int(s, &n)` is `true` if all of the slice is a number and an `int` can
hold it, and only then changes `n`. The others do the same for their types;
`parse_digits(s, base, &n)` reads an `unsigned long` in a base from 2 to 36.
There are no spaces around the number, and only the types with a sign take one.
`parse_double` reads what `strtod` does, so also `inf`, `nan` and `0x1.8p3`.
They are `nodiscard`, so a program cannot forget to ask.

```c
import std;

int main(int argc, char **argv)
{
    int width = 80;

    if (argc > 1 && !parse_int(string_slice(argv[1]), &width))
    {
        fprintf(stderr, "%s is not a width\n", argv[1]);
        return 1;
    }
    printf("%v\n", width);
    return 0;
}
```

**Characters in text:** `next_utf8`, `slice_is_utf8`, `slice_count_utf8`,
`text_put_utf8`

Text is bytes, and most of what is done with it needs no more: searching,
cutting at a separator and comparing are right for UTF-8 too. A character, where
one is needed, is an `unsigned`, its number in Unicode.

| Function | What it does |
|---|---|
| `next_utf8(&rest, &c)` | takes the next character off the front of `rest`; `false` when that is empty |
| `slice_is_utf8(s)` | whether all of it is UTF-8 |
| `slice_count_utf8(s)` | how many characters it has |
| `text_put_utf8(Text *t, unsigned c)` | adds a character |

What is not UTF-8 stops none of them: it counts as the character U+FFFD, which
stands for what cannot be read.

```c
import std;

/* s with each letter from a to z moved by n places, and the rest as it is */
void moved(Text *t, const char[] s, unsigned n)
{
    unsigned c;

    while (next_utf8(&s, &c))
        text_put_utf8(t, c >= 'a' && c <= 'z' ? 'a' + (c - 'a' + n) % 26 : c);
}

void main(void)
{
    Text t = { NULL };

    moved(&t, "größer als 5 €", 13);
    printf("%v, %v characters\n", text_slice(&t),
           slice_count_utf8(text_slice(&t)));
    text_free(&t);
}
```

### std::rinka::io

**Functions:** `read_line`, `read_all`, `read_file`, `write_file`

These read into a `Text`, so no line and no file is too long for them. They are
`false` if there is no more or if something went wrong. `errno` says what that
was, and for a stream `feof` and `ferror` tell the two apart.

| Function | What it does |
|---|---|
| `read_line(FILE *f, Text *line)` | puts the next line in place of what is in `line`, without its end, `\n` or `\r\n` |
| `read_all(FILE *f, Text *t)` | adds the rest of the stream to `t` |
| `read_file(const char *name, Text *t)` | adds what is in the file to `t` |
| `write_file(const char *name, const char[] s)` | makes the file, or replaces what is in it |

```c
import std;

int main(void)
{
    Text line = { NULL };
    int n = 0;

    while (read_line(stdin, &line))
        printf("%4d  %s\n", ++n, line.bytes);
    text_free(&line);
    return ferror(stdin) != 0;
}
```

### std::rinka::numbers

**Functions:** `count_ones`, `lowest_bit`, `highest_bit`

**Compiler operations:** `checked_add`, `checked_sub`, `checked_mul`

The first three are about the bits of an `unsigned long`, and take any unsigned
type. `count_ones(x)` is how many are 1, and `lowest_bit(x)` and
`highest_bit(x)` are the numbers of the first and the last that is, counted from
0, or -1 if there is none. The compiler puts their few instructions in place of
the call.

Integers wrap around when a result is too large (language.md, section 4).
`checked_add(a, b, &n)`, `checked_sub` and `checked_mul` are `true` if `n` can
hold the exact result, and only then store it. The three may be integers of
different types, also `__int128` and `unsigned __int128`. That the result says
so cannot be ignored: it is an error not to use it.

```c
import std;

/* Room for n things of this size, or NULL. */
void *room_for(size_t n, size_t size)
{
    size_t bytes;

    return checked_mul(n, size, &bytes) ? malloc(bytes) : NULL;
}

void main(void)
{
    unsigned long set = 0x52;

    for (; set; set &= set - 1)
        printf("%v ", lowest_bit(set));         // 1 4 6
    printf("%v\n", room_for(SIZE_MAX / 2, 4) == NULL);
}
```

### std::rinka::vectors

**Compiler operations:** `vector_min`, `vector_max`, `vector_sqrt`,
`vector_choose`, `vector_signs`, `vector_order`, `vector_convert`

A vector is 16 bytes of numbers that are one value, as `vector float v[4]`, and
the operators work on all its elements at once (language.md, section 9.4).
These are the instructions of SSE2 that no operator stands for; the table
there says what each gives, and for which elements. They are not functions
with an address: the compiler puts the instruction in place of the call.

```c
import std;

typedef vector int Ints[4];

/* Each element of v, but no less than low and no more than high. */
Ints limited(Ints v, int low, int high)
{
    return vector_min(vector_max(v, low), high);
}

void main(void)
{
    Ints v = { -7, 3, 12, 40 }, w = limited(v, 0, 10);

    printf("%v %v %v %v, %v changed\n", w[0], w[1], w[2], w[3],
           count_ones((unsigned)vector_signs(v != w)));     // 0 3 10 10, 3 changed
}
```

### std::rinka::collections

**Types:** `Map`, `MapItem`

**Functions:** `map_add`, `map_find`, `map_remove`, `map_first`, `map_next`,
`map_free`

A `Map` has a value for each text, its key. One of zeros is empty,
`Map m = { 0 };`, and its member `count` is the number of keys. The values of a
map all have the same size, and `sizeof` in the call says it, as for `malloc`:

| Function | Result |
|---|---|
| `void *map_add(Map *m, const char[] key, size_t size)` | the value of the key. A key that is not there is added, and all bytes of its value are zero |
| `void *map_find(const Map *m, const char[] key)` | the value of the key, or `NULL` if it is not there |
| `bool map_remove(Map *m, const char[] key)` | whether the key was there; now it is not |
| `MapItem *map_first(const Map *m)` | the item that was added first, or `NULL` |
| `MapItem *map_next(const MapItem *item)` | the one after it, or `NULL` |
| `void map_free(Map *m)` | gives back the memory; the map is empty and can be used again |

```c
import std;

void main(void)
{
    const char[] text = "the cat and the dog and the bird", word;
    Map counts = { 0 };

    while (next_word(&text, &word))
    {
        int *n = map_add(&counts, word, sizeof *n);

        ++*n;
    }
    for (MapItem *i = map_first(&counts); i; i = map_next(i))
    {
        const int *n = i->value;

        printf("%v %v\n", *n, i->key);
    }
    map_free(&counts);
}
```

- The map copies the keys. `key` of a `MapItem` is that copy, a slice with a
  zero behind it, so that its `ptr` is a string. A key can have any bytes. For
  a string that is no literal, `string_slice(s)` is the key.
- A value stays where it is until its key is removed, so a pointer to it can be
  kept. If the values are pointers themselves, what they point to is the
  program's to free.
- With 0 for the size, the map is a set of texts.
- The items come in the order in which they were added. For another one, put
  the pointers to them in an array and sort that. In a loop that removes the
  item it is at, `map_next` has to be asked before.
- `map_add` with another size than before is a mistake, and ends the program.
  Without memory it does not return (see `std::rinka::memory`).
- Threads that share a map need a mutex, unless all of them only call
  `map_find`, `map_first` and `map_next`.
