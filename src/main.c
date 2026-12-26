/* main.c - command line driver */
#include <stdlib.h>
#include <string.h>
#include "cc.h"

/* where std's source is, and its compiled form */
#ifndef STD_DIR
#define STD_DIR "/usr/local/lib/rinkac/std"
#endif
#ifndef LIBRARY_DIR
#define LIBRARY_DIR "/usr/local/lib/rinkac/lib"
#endif
/* only for -glibc */
#ifndef CRT_DIR
#define CRT_DIR "/usr/lib/x86_64-linux-gnu"
#endif
#ifndef DYNAMIC_LINKER
#define DYNAMIC_LINKER "/lib64/ld-linux-x86-64.so.2"
#endif

typedef struct Args {
    const char **v;
    int n;
} Args;

static Args temps;
static int use_glibc;
static int freestanding;
static const char *entry = "_start";
static unsigned long base = 0x400000UL;
static int flat;              /* --binary */
static const char *library_dir = LIBRARY_DIR;
int opt_assert = 1;
int opt_bounds = 1;
int opt_unittest;
int opt_trap;
const char *test_filter;
const char *std_file;

static const char *partial;   /* output file not yet complete */

static void add_arg(Args *a, const char *s)
{
    const char **v;

    if (a->n % 32 == 0) {
        v = xalloc((size_t)(a->n + 32) * sizeof *v);
        if (a->n)
            memcpy(v, a->v, (size_t)a->n * sizeof *v);
        a->v = v;
    }
    a->v[a->n++] = s;
}

static void usage(FILE *f)
{
    fprintf(f, "%s%s%s%s",
"usage: rinkac [options] program.rkc [object.o | code.s | library.a]...\n"
"\n"
"program.rkc is the root module; it names the program's other files.\n"
"\n"
"  -o FILE        write the output to FILE; with -c or -S, - is standard output\n"
"  -c, -S         stop after the object file, or the assembly code\n"
"  --check        only report errors\n"
"  --max-errors N stop after N errors, and not after 20; 0 is all of them\n",
"  --run          compile to a temporary file and run it; what follows\n"
"                 program.rkc are its arguments\n"
"  --unittest     make a program that runs the unittest blocks instead\n"
"  --unittest-filter TEXT\n"
"                 the same, for those with TEXT in their names\n"
"  --files        list the files of the program\n"
"  --no-assert    let assert(e) do nothing\n"
"  --no-bounds    do not check that indexes are inside of their arrays\n",
"  -g             put in what debuggers need: lines, types, variables;\n"
"                 this does not optimize, except with -O\n"
"  -O, -O0        optimize, as it does by itself, or do not\n"
"  -w             no warnings\n"
"  -lNAME, -LDIR  link with libNAME.a, found in DIR\n"
"  -glibc         link with the system's C library, using its linker\n",
"  --freestanding make a program that runs without an operating system\n"
"  --entry NAME   its first function, if that is not _start\n"
"  --base ADDRESS where it is in memory, if not at 0x400000\n"
"  --binary       write only its bytes, without the headers of an ELF file\n"
"  --home DIR     where RinkaC's std and libraries are\n");
}

static void remove_temps(void)
{
    int i;

    for (i = 0; i < temps.n; i++)
        remove(temps.v[i]);
    if (partial && strncmp(partial, "/dev/", 5) != 0)
        remove(partial);
}

static const char *concat(const char *a, const char *b)
{
    char *p;

    p = xalloc(strlen(a) + strlen(b) + 1);
    strcpy(p, a);
    strcat(p, b);
    return p;
}

/* The file name without directories, its suffix replaced. */
static const char *with_suffix(const char *path, const char *suffix)
{
    const char *p;
    char *q, *dot;

    p = strrchr(path, '/');
    p = p ? p + 1 : path;
    q = xalloc(strlen(p) + strlen(suffix) + 1);
    strcpy(q, p);
    dot = strrchr(q, '.');
    if (dot)
        *dot = 0;
    strcat(q, suffix);
    return q;
}

static int has_suffix(const char *s, const char *suffix)
{
    size_t n, k;

    n = strlen(s);
    k = strlen(suffix);
    return n > k && strcmp(s + n - k, suffix) == 0;
}

/* Append s to a shell command, quoted. */
void shell_quote(Buf *b, const char *s)
{
    buf_puts(b, " '");
    for (; *s; s++)
        if (*s == '\'')
            buf_puts(b, "'\\''");
        else
            buf_putc(b, *s);
    buf_putc(b, '\'');
}

/* Write a whole file; path may be NULL for standard output. */
static void write_buf(const char *path, const Buf *b)
{
    FILE *f;

    f = path ? fopen(path, "wb") : stdout;
    if (!f)
        die("cannot write '%s'", path);
    partial = path;
    if (b->len)
        fwrite(b->p, 1, b->len, f);
    if (ferror(f) | (path ? fclose(f) : fflush(f)))
        die("error writing '%s'", path ? path : "standard output");
    partial = NULL;
}

/* Write what -c or -S made of the file `in`. */
static void write_output(const char *output, const char *in,
                         const char *suffix, const Buf *b)
{
    write_buf(!output ? with_suffix(in, suffix)
              : strcmp(output, "-") == 0 ? NULL : output, b);
}

/* Compile the program whose root is the file `in` to assembly text. */
static void compile(const char *in, Buf *text)
{
    load_program(std_file ? NULL : in);
    if (error_count)
        exit(EXIT_FAILURE);
    gen_begin(text);
    parse_program();
    if (error_count)
        exit(EXIT_FAILURE);
    gen_end(in);
    buf_putc(text, 0);
    text->len--;
}

/* Turn a .rkc or .s file into an object. */
static void make_object(const char *in, Buf *obj)
{
    Buf text;

    memset(&text, 0, sizeof text);
    memset(obj, 0, sizeof *obj);
    if (has_suffix(in, ".rkc")) {
        compile(in, &text);
    } else {
        text.p = read_file(in, &text.len);
        if (!text.p)
            die("cannot read '%s'", in);
    }
    assemble(in, text.p, obj);
    free(text.p);
}

/* ---- linking with our own library ---- */

static void add_library(const char *path)
{
    char *data;
    size_t len;

    data = read_file(path, &len);
    if (!data)
        die("cannot read '%s'", path);
    link_input(path, data, len);
}

/* Find lib<name>.a in the -L directories. */
static void find_library(const char *name, const Args *dirs)
{
    int i;
    size_t len;
    const char *path;
    char *data;

    if (strcmp(name, "m") == 0 || strcmp(name, "c") == 0)
        return;                       /* part of our library */
    for (i = 0; i < dirs->n; i++) {
        path = concat(concat(concat(dirs->v[i], "/lib"), name), ".a");
        data = read_file(path, &len);
        if (data) {
            link_input(path, data, len);
            return;
        }
    }
    die("cannot find lib%s.a", name);
}

/* std needs somewhere for errno.  A thread-local one is not possible before
 * the program has set up threads, if it ever does. */
static void add_errno(void)
{
    static char code[] = ".text\n.weak __errno_location\n"
        ".type __errno_location, @function\n"
        "__errno_location: leaq errno_(%rip), %rax\n ret\n"
        ".bss\n.align 4\nerrno_: .zero 4\n";
    Buf obj;

    memset(&obj, 0, sizeof obj);
    assemble("<errno>", code, &obj);
    link_input("<errno>", obj.p, obj.len);
}

static void link_own(const Args *inputs, const char *output)
{
    Args dirs;
    Buf obj;
    const char *in;
    int i;

    /* a program with our own start can say where it was stopped */
    opt_places = freestanding ? 0 : 2;
    opt_absolute = !freestanding;
    memset(&dirs, 0, sizeof dirs);
    if (!freestanding)
        add_library(concat(library_dir, "/start.o"));
    for (i = 0; i < inputs->n; i++) {
        in = inputs->v[i];
        if (in[0] == '-' && in[1] == 'L') {
            add_arg(&dirs, in + 2);
        } else if (in[0] == '-' && in[1] == 'l') {
            continue;
        } else if (has_suffix(in, ".rkc") || has_suffix(in, ".s")) {
            make_object(in, &obj);
            link_input(in, obj.p, obj.len);
        } else if (!has_suffix(in, ".a")) {
            add_library(in);
        }
    }
    /* libraries last, whatever their place in the command */
    for (i = 0; i < inputs->n; i++) {
        in = inputs->v[i];
        if (in[0] == '-' && in[1] == 'l')
            find_library(in + 2, &dirs);
        else if (in[0] != '-' && has_suffix(in, ".a"))
            add_library(in);
    }
    if (freestanding)
        add_errno();
    link_std(freestanding);
    add_library(concat(library_dir, "/libstd.a"));
    link_output(output, entry, base, flat);
}

/* ---- linking with glibc, which takes the system's ld ---- */

static const char *temp_object(const char *base, int i, const Buf *obj)
{
    char num[32];
    const char *path;

    sprintf(num, ".tmp%d.o", i);
    path = concat(base, num);
    add_arg(&temps, path);
    write_buf(path, obj);
    return path;
}

static void link_glibc(const Args *inputs, const char *output)
{
    /* libc's atexit refers to this object, which gcc's crtbegin.o would
     * otherwise provide */
    static char start[] = ".bss\n.hidden __dso_handle\n"
        ".globl __dso_handle\n.align 8\n__dso_handle: .zero 8\n"
        ".section .note.GNU-stack,\"\",@progbits\n";
    Buf cmd, obj;
    const char *in;
    int i;

    opt_absolute = 1;                 /* nor does ld make it movable */
    memset(&cmd, 0, sizeof cmd);
    buf_puts(&cmd, "ld -m elf_x86_64 -dynamic-linker " DYNAMIC_LINKER
             " -o");
    shell_quote(&cmd, output);
    buf_puts(&cmd, " " CRT_DIR "/crt1.o " CRT_DIR "/crti.o -L" CRT_DIR);
    memset(&obj, 0, sizeof obj);
    assemble("<start>", start, &obj);
    shell_quote(&cmd, temp_object(output, inputs->n, &obj));
    for (i = 0; i < inputs->n; i++) {
        in = inputs->v[i];
        if (has_suffix(in, ".rkc") || has_suffix(in, ".s")) {
            make_object(in, &obj);
            in = temp_object(output, i, &obj);
        }
        shell_quote(&cmd, in);
    }
    buf_puts(&cmd, " -lm -lc");
    shell_quote(&cmd, concat(library_dir, "/libtext.a"));
    buf_puts(&cmd, " -lc " CRT_DIR "/crtn.o");
    if (system(cmd.p) != 0)
        die("linker failed");
}

/* The argument of an option such as -Idir or -I dir. */
static const char *option_arg(int argc, char **argv, int *i)
{
    if (argv[*i][2])
        return argv[*i] + 2;
    if (*i + 1 >= argc)
        die("option '%s' needs an argument", argv[*i]);
    return argv[++*i];
}

/* A fresh name in /tmp that nobody can foresee. */
static void temp_name(char *name)
{
    unsigned char bytes[12];
    FILE *f;
    size_t i;

    f = fopen("/dev/urandom", "rb");
    if (!f || setvbuf(f, NULL, _IONBF, 0) != 0
        || fread(bytes, 1, sizeof bytes, f) != sizeof bytes)
        die("cannot read '/dev/urandom'");
    fclose(f);
    name += sprintf(name, "/tmp/rinkac-");
    for (i = 0; i < sizeof bytes; i++)
        name += sprintf(name, "%02x", (unsigned)bytes[i]);
}

/* Compile, run and remove a program; returns its exit status. */
static int run(const Args *inputs, int argc, char **argv)
{
    static char name[64];              /* remove_temps needs it later */
    Buf cmd;
    int i, status;

    temp_name(name);
    add_arg(&temps, name);
    if (use_glibc)
        link_glibc(inputs, name);
    else
        link_own(inputs, name);
    memset(&cmd, 0, sizeof cmd);
    shell_quote(&cmd, name);
    for (i = 0; i < argc; i++)
        shell_quote(&cmd, argv[i]);
    fflush(stdout);
    status = system(cmd.p);
    if (status >= 256)
        return status / 256 % 256;
    return status ? 128 + status % 128 : 0;
}

static void check_freestanding(const char *layout)
{
    if (!freestanding && layout)
        die("option '%s' needs '--freestanding'", layout);
    if (freestanding && use_glibc)
        die("a freestanding program has no glibc");
    if (freestanding && opt_unittest)
        die("a freestanding program has no unittests: they print what they "
            "find");
}

int main(int argc, char **argv)
{
    Args inputs;
    Buf buf;
    const char *output, *in, *s, *root;
    int i, mode, n, level_given;
    const char *layout;       /* an option only for --freestanding */
    char *end;

    layout = NULL;
    memset(&inputs, 0, sizeof inputs);
    output = root = NULL;
    std_dir = STD_DIR;
    mode = n = level_given = 0;
    lex_init();
    atexit(remove_temps);
    atexit(check_shown);
    for (i = 1; i < argc; i++) {
        s = argv[i];
        if (s[0] != '-' || !s[1]) {
            if (has_suffix(s, ".c"))
                die("'%s' is a C file: the name of a RinkaC file ends in "
                    "'.rkc'", s);
            add_arg(&inputs, s);
            n++;
            if (has_suffix(s, ".rkc")) {
                if (root)
                    die("'%s' and '%s' are both RinkaC files: name only the "
                        "root module, and let it declare the others with "
                        "'module name \"file.rkc\";'", root, s);
                root = s;
                if (mode == 'r') {
                    check_freestanding(layout);
                    return run(&inputs, argc - i - 1, argv + i + 1);
                }
            }
            continue;
        }
        if (strcmp(s, "-glibc") == 0) {
            use_glibc = 1;
            opt_expand_std = 0;       /* those of glibc are meant */
        } else if (strcmp(s, "--run") == 0) {
            mode = 'r';
        } else if (strcmp(s, "--max-errors") == 0) {
            if (++i >= argc)
                die("option '--max-errors' needs an argument");
            if (!argv[i][0] || strspn(argv[i], "0123456789")
                != strlen(argv[i]) || strlen(argv[i]) > 8)
                die("option '--max-errors' needs a number, and not '%s'",
                    argv[i]);
            opt_errors = atoi(argv[i]);
        } else if (strcmp(s, "--check") == 0) {
            mode = 'k';
        } else if (strcmp(s, "--files") == 0) {
            mode = 'f';
        } else if (strcmp(s, "--no-assert") == 0) {
            opt_assert = 0;
        } else if (strcmp(s, "--unittest") == 0) {
            opt_unittest = 1;
        } else if (strcmp(s, "--unittest-filter") == 0) {
            if (++i >= argc)
                die("option '--unittest-filter' needs an argument");
            opt_unittest = 1;
            test_filter = argv[i];
        } else if (strcmp(s, "--freestanding") == 0) {
            freestanding = opt_trap = 1;
        } else if (strcmp(s, "--entry") == 0 || strcmp(s, "--base") == 0) {
            if (++i >= argc)
                die("option '%s' needs an argument", s);
            if (s[2] == 'e') {
                entry = argv[i];
            } else {
                base = strtoul(argv[i], &end, 0);
                if (*end || !argv[i][0] || base % 4096)
                    die("'%s' is not an address that '--base' can use: it "
                        "must be a multiple of 4096", argv[i]);
            }
            layout = s;
        } else if (strcmp(s, "--binary") == 0) {
            flat = 1;
            layout = s;
        } else if (strcmp(s, "--no-bounds") == 0) {
            opt_bounds = 0;
        } else if (strcmp(s, "--home") == 0) {
            if (++i >= argc)
                die("option '--home' needs an argument");
            library_dir = concat(argv[i], "/lib");
            std_dir = concat(argv[i], "/std");
        } else if (strcmp(s, "--std-object") == 0) {
            if (++i >= argc)
                die("option '--std-object' needs an argument");
            /* FILE is relative to std's directory */
            std_file = root = argv[i];
            add_arg(&inputs, root);
            n++;
            mode = 'c';
        } else if (strcmp(s, "--help") == 0) {
            usage(stdout);
            return 0;
        } else {
            switch (s[1]) {
            case 'S':
            case 'c':
                if (s[2])
                    die("unknown option '%s'", s);
                mode = s[1];
                break;
            case 'o': output = option_arg(argc, argv, &i); break;
            case 'l':
            case 'L':
                add_arg(&inputs, concat(s[1] == 'l' ? "-l" : "-L",
                                        option_arg(argc, argv, &i)));
                break;
            case 'w': opt_warn = 0; break;
            case 'O':
                opt_level = strcmp(s, "-O0") != 0;
                level_given = 1;
                break;
            case 'g':
                if (s[2])
                    die("unknown option '%s'", s);
                opt_debug = 1;
                if (!level_given)
                    opt_level = 0;
                break;
            case 'h': usage(stdout); return 0;
            default: die("unknown option '%s'", s);
            }
        }
    }
    if (n == 0) {
        usage(stderr);
        return EXIT_FAILURE;
    }
    check_only = mode == 'k';         /* the last of the options counts */
    /* `-o prog.rkc prog.rkc`: the source would be gone */
    if (output && has_suffix(output, ".rkc"))
        die("'-o %s' would write over a RinkaC file: '-o' names the file "
            "that is made", output);
    for (i = 0; output && i < inputs.n; i++)
        if (strcmp(inputs.v[i], output) == 0)
            die("'%s' is read, and '-o %s' would write over it", output,
                output);
    check_freestanding(layout);
    if (!mode) {
        if (!output)
            output = "a.out";
        else if (strcmp(output, "-") == 0)
            die("a program needs a file: '-o -' is for '-c' and '-S'");
        if (use_glibc)
            link_glibc(&inputs, output);
        else
            link_own(&inputs, output);
        return 0;
    }
    if (std_file && !use_glibc)
        opt_places = 1;               /* how its functions find their callers */
    if (mode != 'c' && !root)
        die("there is no RinkaC file: its name ends in '.rkc'");
    if (mode == 'r')
        die("option '--run' goes before the RinkaC file");
    if (mode == 'f') {
        load_program(root);
        if (error_count)
            return EXIT_FAILURE;
        print_files(stdout);
        return 0;
    }
    memset(&buf, 0, sizeof buf);
    if (mode == 'k' || mode == 'S') {
        compile(root, &buf);
        if (mode == 'S')
            write_output(output, root, ".s", &buf);
        return 0;
    }
    if (output && n > 1)
        die("-o with -c and several files");
    for (i = 0; i < inputs.n; i++) {
        in = inputs.v[i];
        if (in[0] == '-' && in[1])
            continue;
        if (!has_suffix(in, ".rkc") && !has_suffix(in, ".s"))
            die("'%s' is not a RinkaC or assembly file", in);
        make_object(in, &buf);
        write_output(output, in, ".o", &buf);
        free(buf.p);
    }
    return 0;
}
