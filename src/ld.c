/* ld.c - static linker for ELF64 x86-64 executables.
 *
 * Inputs are relocatable objects and archives with a symbol index.  The
 * order of libraries does not matter: an archive member is loaded as soon
 * as something needs it.  There is no dynamic linking.  Thread-local objects
 * have their final offsets from the thread pointer, which comes after them. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include "cc.h"
#include "elf.h"

typedef struct Object Object;

typedef struct InSec {
    const char *name;
    int type;
    unsigned long flags;
    char *data;
    unsigned long size, align;
    char *rela;               /* relocations for this section */
    unsigned long nrela;
    int *seen;                /* see needs_system */
    int out;                  /* output segment, or -1 if dropped */
    unsigned long addr;
    Object *owner;
    int used;                 /* see drop_unused */
    struct InSec *todo;       /* the next one whose references wait */
} InSec;

struct LinkSym {
    Name *name;
    int defined, weak;        /* weak definition, or only weak uses */
    int type;
    InSec *sec;               /* NULL if absolute */
    unsigned long value, size;
    unsigned long common_align;       /* nonzero for a common symbol */
    Object *obj;
    struct Library *lib;      /* where a definition could be loaded from */
    unsigned long member;
    unsigned long got;        /* 1 + index of its table entry */
    unsigned long got_offset; /* the same, for its thread-local offset */
    struct LinkSym *next;
};
typedef struct LinkSym LinkSym;

typedef struct Local {
    const char *name;
    InSec *sec;
    unsigned long value, size;
    int type;
} Local;

struct Object {
    const char *name;
    char *data;
    unsigned long len;
    InSec *sec;
    int nsec;
    LinkSym **sym;            /* global symbols by index, else NULL */
    Local *local;
    int nsym, first_global;
    int is_std;
    Object *next;
};

typedef struct Library {
    const char *name;
    char *data;
    unsigned long len;
    struct Loaded {
        unsigned long member;
        struct Loaded *next;
    } *loaded;
    int is_std;
} Library;

/* TDATA has the initial values of the thread-local objects, and follows DATA
 * in the file; TBSS, for those that begin as 0, is nowhere. */
enum { SEG_RO, SEG_TEXT, SEG_DATA, SEG_BSS, SEG_TDATA, SEG_TBSS, NSEG };
#define PAGE 0x1000UL
#define MAX_SIZE 0x40000000UL      /* of one section or common symbol */

static Object *objects, **objects_end = &objects;
static LinkSym *symbols, **symbols_end = &symbols;
static int nsymbols;
static unsigned long seg_addr[NSEG], seg_size[NSEG], seg_align[NSEG];
static unsigned long lines_at, lines_end;      /* .rinka.lines in SEG_RO */
static char *seg_data[NSEG];
static unsigned long got_addr, got_count;
static unsigned long thread_pointer;  /* where TDATA would have it */

/* Sections for debuggers, .debug_*, which are not in memory.  Those with the
 * same name are joined; their InSec.out is NSEG + the number here. */
#define MAX_DEBUG 24
static struct {
    const char *name;
    unsigned long size, off;
} debug[MAX_DEBUG];
static int ndebug;

/* std's functions call the system through this one, which a program without
 * one can define itself. */
#define SYSTEM "__syscall"
static int is_std, no_system; /* the library that is read now */
static int loading_std;       /* a member of it */

void link_std(int freestanding)
{
    is_std = 1;
    no_system = freestanding;
}

static void load_object(const char *name, char *data, unsigned long len);

static void damaged(const char *name)
{
    die("%s: damaged or unsupported object file", name);
}

static unsigned long get(const char *p, int n)
{
    unsigned long v;

    for (v = 0; n-- > 0;)
        v = v << 8 | (unsigned char)p[n];
    return v;
}

static void put(char *p, unsigned long v, int n)
{
    for (; n > 0; n--) {
        *p++ = (char)(v & 255);
        v >>= 8;
    }
}

static unsigned long round_up(unsigned long v, unsigned long align)
{
    return (v + align - 1) / align * align;
}

/* The part of an object at off, checked to be inside. */
static char *part(const Object *o, unsigned long off, unsigned long size)
{
    if (off > o->len || size > o->len - off)
        damaged(o->name);
    return o->data + off;
}

static const char *text_at(const Object *o, unsigned long off)
{
    char *p;

    p = part(o, off, 1);
    if (!memchr(p, 0, o->len - off))
        damaged(o->name);
    return p;
}

/* ---- archives ---- */

static unsigned long big_endian(const char *p)
{
    int i;
    unsigned long v;

    for (v = 0, i = 0; i < 4; i++)
        v = v << 8 | (unsigned char)p[i];
    return v;
}

static void load_member(Library *lib, unsigned long at)
{
    struct Loaded *l;
    unsigned long size;
    const char *name;
    char *copy, label[24];
    int i;
    Buf b;

    for (l = lib->loaded; l; l = l->next)
        if (l->member == at)
            return;
    l = xalloc(sizeof *l);
    l->member = at;
    l->next = lib->loaded;
    lib->loaded = l;
    if (at > lib->len || lib->len - at < 60)
        damaged(lib->name);
    size = strtoul(lib->data + at + 48, NULL, 10);
    if (size > lib->len - at - 60)
        damaged(lib->name);
    name = lib->data + at;
    for (i = 0; i < 16 && name[i] != '/' && name[i] != ' '; i++)
        label[i] = name[i];
    label[i] = 0;
    memset(&b, 0, sizeof b);
    buf_puts(&b, lib->name);
    buf_puts(&b, i ? "(" : "(member");
    buf_puts(&b, label);
    buf_putc(&b, ')');
    copy = xalloc(size + 1);          /* aligned, unlike the original */
    memcpy(copy, lib->data + at + 60, size);
    loading_std = lib->is_std;
    load_object(b.p, copy, size);
}

/* ---- symbols ---- */

static LinkSym *symbol(const char *s)
{
    Name *n;
    LinkSym *y;

    n = intern_str(s);
    if (n->lsym)
        return n->lsym;
    y = xalloc(sizeof *y);
    y->name = n;
    y->weak = 1;
    *symbols_end = y;
    symbols_end = &y->next;
    nsymbols++;
    n->lsym = y;
    return y;
}

/* Something needs y: load its definition from a library if there is one. */
static void need(LinkSym *y)
{
    Library *lib;

    if (y->defined || !y->lib)
        return;
    lib = y->lib;
    y->lib = NULL;
    load_member(lib, y->member);
}

static void add_symbol(Object *o, int i, const char *e, const char *name)
{
    LinkSym *y;
    int bind, type;
    unsigned long shndx, value, size;

    y = symbol(name);
    o->sym[i] = y;
    bind = (unsigned char)e[4] >> 4;
    type = e[4] & 15;
    shndx = get(e + 6, 2);
    value = get(e + 8, 8);
    size = get(e + 16, 8);
    if (shndx == SHN_UNDEF) {
        if (bind != STB_WEAK && !y->defined)
            y->weak = 0;
        if (!y->obj)
            y->obj = o;
        return;
    }
    if (shndx == SHN_COMMON) {
        if (value & (value - 1) || value > PAGE || size > MAX_SIZE)
            damaged(o->name);
        if (y->defined && !y->common_align)
            return;
        if (!y->defined || y->size < size)
            y->size = size;
        if (y->common_align < value)
            y->common_align = value ? value : 1;
        y->defined = 1;
        y->weak = 0;
        y->type = STT_OBJECT;
        y->obj = o;
        return;
    }
    if (y->defined && !y->common_align) {
        if (bind == STB_WEAK)
            return;
        if (!y->weak) {
            error_at(NULL, "'%s' is defined in both %s and %s", name,
                     y->obj->name, o->name);
            return;
        }
    }
    if (y->common_align && bind == STB_WEAK)
        return;
    y->common_align = 0;
    y->defined = 1;
    y->weak = bind == STB_WEAK;
    y->type = type;
    y->value = value;
    y->size = size;
    y->obj = o;
    y->sec = NULL;
    if (shndx != SHN_ABS) {
        if (shndx >= (unsigned long)o->nsec)
            damaged(o->name);
        y->sec = &o->sec[shndx];
    }
}

/* ---- objects ---- */

static int debug_section(const InSec *s)
{
    int i;

    /* SHF_COMPRESSED */
    if (strncmp(s->name, ".debug_", 7) != 0 || s->flags & 0x800)
        return -1;
    for (i = 0; i < ndebug; i++)
        if (strcmp(debug[i].name, s->name) == 0)
            return NSEG + i;
    if (ndebug == MAX_DEBUG)
        return -1;
    debug[ndebug].name = s->name;
    return NSEG + ndebug++;
}

static int segment_of(const InSec *s)
{
    if (!(s->flags & SHF_ALLOC) && s->type == SHT_PROGBITS)
        return debug_section(s);
    if (!(s->flags & SHF_ALLOC) || s->type == SHT_NULL
        || strcmp(s->name, ".eh_frame") == 0
        || strncmp(s->name, ".note", 5) == 0)
        return -1;
    if (s->flags & SHF_TLS)
        return s->type == SHT_NOBITS ? SEG_TBSS : SEG_TDATA;
    if (s->flags & SHF_EXECINSTR)
        return SEG_TEXT;
    if (!(s->flags & SHF_WRITE))
        return SEG_RO;
    return s->type == SHT_NOBITS ? SEG_BSS : SEG_DATA;
}

static void load_object(const char *name, char *data, unsigned long len)
{
    Object *o;
    InSec *s;
    char *h, *e;
    const char *str;
    unsigned long table, names, symtab, strtab, off;
    int i, first;

    o = xalloc(sizeof *o);
    o->name = name;
    o->data = data;
    o->len = len;
    o->is_std = loading_std;
    if (len < 64 || memcmp(data, "\177ELF\2\1", 6) != 0
        || get(data + 16, 2) != ET_REL || get(data + 18, 2) != EM_X86_64)
        die("%s: not an x86-64 object file", name);
    *objects_end = o;
    objects_end = &o->next;
    table = get(data + 40, 8);
    o->nsec = (int)get(data + 60, 2);
    part(o, table, (unsigned long)o->nsec * 64);
    if (get(data + 62, 2) >= (unsigned long)o->nsec)
        damaged(name);
    names = get(data + table + get(data + 62, 2) * 64 + 24, 8);
    o->sec = xalloc((size_t)o->nsec * sizeof *o->sec);
    symtab = strtab = 0;
    for (i = 0; i < o->nsec; i++) {
        s = &o->sec[i];
        h = data + table + (unsigned long)i * 64;
        s->name = text_at(o, names + get(h, 4));
        s->type = (int)get(h + 4, 4);
        s->flags = get(h + 8, 8);
        s->size = get(h + 32, 8);
        s->align = get(h + 48, 8);
        if (s->align == 0)
            s->align = 1;
        if (s->align & (s->align - 1) || s->align > PAGE
            || s->size > MAX_SIZE)
            damaged(name);
        if (s->type != SHT_NOBITS && s->type != SHT_NULL)
            s->data = part(o, get(h + 24, 8), s->size);
        s->out = segment_of(s);
        s->owner = o;
        if (s->type == SHT_SYMTAB) {
            symtab = (unsigned long)i;
            strtab = get(h + 40, 4);
            o->nsym = (int)(s->size / 24);
            o->first_global = (int)get(h + 44, 4);
        }
    }
    for (i = 0; i < o->nsec; i++)
        if (o->sec[i].type == SHT_RELA) {
            h = data + table + (unsigned long)i * 64;
            off = get(h + 44, 4);
            if (off >= (unsigned long)o->nsec)
                damaged(name);
            o->sec[off].rela = o->sec[i].data;
            o->sec[off].nrela = o->sec[i].size / 24;
        }
    if (!symtab)
        return;
    if (strtab >= (unsigned long)o->nsec || o->first_global > o->nsym
        || o->first_global < 0)
        damaged(name);
    off = get(data + table + strtab * 64 + 24, 8);
    o->sym = xalloc((size_t)(o->nsym + 1) * sizeof *o->sym);
    o->local = xalloc((size_t)(o->first_global + 1) * sizeof *o->local);
    for (i = 1; i < o->nsym; i++) {
        e = o->sec[symtab].data + i * 24;
        str = text_at(o, off + get(e, 4));
        if (i >= o->first_global) {
            add_symbol(o, i, e, str);
            continue;
        }
        o->local[i].name = str;
        o->local[i].value = get(e + 8, 8);
        o->local[i].size = get(e + 16, 8);
        o->local[i].type = e[4] & 15;
        table = get(e + 6, 2);
        if (table && table < (unsigned long)o->nsec)
            o->local[i].sec = &o->sec[table];
        table = 0;
    }
    /* only now, when all of o's own definitions are known */
    first = o->first_global > 0 ? o->first_global : 1;
    for (i = first; i < o->nsym; i++)
        if (!o->sym[i]->defined && !o->sym[i]->weak)
            need(o->sym[i]);
}

void link_input(const char *name, char *data, size_t len)
{
    if (len >= 8 && memcmp(data, "!<arch>\n", 8) == 0)
        link_library(name, data, len);
    else {
        loading_std = 0;
        load_object(name, data, len);
    }
}

/* Libraries should come after all plain objects. */
void link_library(const char *name, char *data, size_t len)
{
    Library *lib;
    unsigned long n, i, size;
    const char *s, *end;
    LinkSym *y;

    lib = xalloc(sizeof *lib);
    lib->name = name;
    lib->data = data;
    lib->len = len;
    lib->is_std = is_std;
    if (len < 72 || memcmp(data, "!<arch>\n/ ", 10) != 0)
        die("%s: not an archive with a symbol index", name);
    size = strtoul(data + 56, NULL, 10);
    n = big_endian(data + 68);
    if (size > len - 68 || size < 4 || n > (size - 4) / 4)
        damaged(name);
    s = data + 72 + n * 4;
    end = data + 68 + size;
    for (i = 0; i < n; i++) {
        if (s >= end || !memchr(s, 0, (size_t)(end - s)))
            damaged(name);
        y = symbol(s);
        if (!y->defined && !y->lib
            && !(is_std && no_system && strcmp(s, SYSTEM) == 0)) {
            y->lib = lib;
            y->member = big_endian(data + 72 + i * 4);
            if (y->obj && !y->weak)
                need(y);              /* already asked for */
        }
        s += strlen(s) + 1;
    }
}

/* ---- what needs a system ---- */

/* The symbol of o for the byte at `at` of s; NULL if none has it. */
static int symbol_at(const Object *o, const InSec *s, unsigned long at,
                     unsigned long *start, unsigned long *size)
{
    int i;

    for (i = 1; i < o->nsym; i++) {
        if (i < o->first_global) {
            if (o->local[i].sec != s || o->local[i].type > STT_FUNC)
                continue;
            *start = o->local[i].value;
            *size = o->local[i].size;
        } else {
            if (!o->sym[i] || o->sym[i]->obj != o || o->sym[i]->sec != s)
                continue;
            *start = o->sym[i]->value;
            *size = o->sym[i]->size;
        }
        if (at >= *start && at - *start < *size)
            return 1;
    }
    return 0;
}

/* Do the bytes of s from `from` on refer to SYSTEM, directly or not?  They
 * end at `to`, or if that is 0, where there are no more addresses. */
static int needs_system(Object *o, InSec *s, unsigned long from,
                        unsigned long to, int round)
{
    unsigned long k, off, info, at, start, size;
    LinkSym *y;
    Local *l;
    Object *in;
    InSec *sec;

    if (!s->seen)
        s->seen = xalloc((s->nrela + 1) * sizeof *s->seen);
    for (k = 0; k < s->nrela; k++) {
        off = get(s->rela + k * 24, 8);
        if (off < from)
            continue;
        if (to ? off >= to : off > from + 8)
            break;
        if (!to)
            from = off;
        if (s->seen[k] == round)
            continue;
        s->seen[k] = round;
        info = get(s->rela + k * 24 + 8, 8);
        if (info >> 32 >= (unsigned long)o->nsym)
            damaged(o->name);
        y = o->sym[info >> 32];
        if (y) {
            if (strcmp(y->name->s, SYSTEM) == 0)
                return 1;
            if (!y->defined || !y->sec)
                continue;
            in = y->obj;
            sec = y->sec;
            at = y->value;
        } else {
            l = &o->local[info >> 32];
            if (!l->sec)
                continue;
            in = o;
            sec = l->sec;
            at = l->value + get(s->rela + k * 24 + 16, 8);
            info &= 0xffffffffUL;
            if (info == R_X86_64_PC32 || info == R_X86_64_PLT32)
                at += 4;
        }
        if (!symbol_at(in, sec, at, &start, &size)) {
            start = at;
            size = sec->flags & SHF_EXECINSTR ? sec->size - at : 0;
        } else if (sec->flags & SHF_EXECINSTR && start != at) {
            continue;                 /* a table of labels in a function */
        }
        if (needs_system(in, sec, start, size ? start + size : 0, round))
            return 1;
    }
    return 0;
}

/* The program has no SYSTEM: report the functions of std that need it. */
static void check_system(void)
{
    LinkSym *y;
    Object *o;
    int i, round;
    char *name, *p;

    y = symbol(SYSTEM);
    if (y->defined)
        return;
    y->weak = 1;                      /* what is left does not use it */
    round = 0;
    for (o = objects; o; o = o->next)
        for (i = o->first_global; !o->is_std && i < o->nsym; i++) {
            y = o->sym[i];
            if (!y || !y->defined || !y->sec || !y->obj->is_std)
                continue;
            if (!needs_system(y->obj, y->sec, y->value, y->value + y->size,
                              ++round))
                continue;
            name = xalloc(2 * strlen(y->name->s) + 1);
            for (p = name; *y->name->s; y->name->s++)
                if (*y->name->s == '.') {
                    *p++ = ':';
                    *p++ = ':';
                } else {
                    *p++ = *y->name->s;
                }
            error_at(NULL, "%s: '%s' needs an operating system, or a "
                     "function '%s' in its place", o->name, name, SYSTEM);
        }
}

/* ---- what nothing uses ----
 *
 * The compiler gives each function and each object a section of its own that
 * is named after it: .text.NAME, .rodata.NAME, .data.NAME or .bss.NAME.  Such
 * a section is left out if nothing refers to it, going from where the
 * program begins.  Sections with other names stay, with all that they refer
 * to.  The list of a function's lines, .rinka.lines.NAME, goes with the
 * function. */

static int is_lines(const InSec *s)
{
    return strncmp(s->name, ".rinka.lines", 12) == 0
        && (s->name[12] == 0 || s->name[12] == '.');
}

static int is_part(const InSec *s)
{
    return strncmp(s->name, ".text.", 6) == 0
        || strncmp(s->name, ".rodata.", 8) == 0
        || strncmp(s->name, ".data.", 6) == 0
        || strncmp(s->name, ".bss.", 5) == 0;
}

static InSec *waiting;

static void use(InSec *s)
{
    if (!s || s->used)
        return;
    s->used = 1;
    s->todo = waiting;
    waiting = s;
}

/* The section that the relocation r of o's section refers to, or NULL. */
static InSec *target_of(const Object *o, const char *r)
{
    unsigned long info;
    LinkSym *y;

    info = get(r + 8, 8);
    if (info >> 32 >= (unsigned long)o->nsym)
        damaged(o->name);
    y = o->sym[info >> 32];
    if (y)
        return y->defined && !y->common_align ? y->sec : NULL;
    return o->local[info >> 32].sec;
}

static void follow(void)
{
    InSec *s;
    unsigned long k;

    while (waiting) {
        s = waiting;
        waiting = s->todo;
        for (k = 0; k < s->nrela; k++)
            use(target_of(s->owner, s->rela + k * 24));
    }
}

static void drop_unused(const LinkSym *start)
{
    Object *o;
    InSec *s, *t;
    unsigned long k;
    int i;

    /* what a debugger is told is not a use: it is told 0 of what is left
     * out, which it knows to mean that */
    for (o = objects; o; o = o->next)
        for (i = 0; i < o->nsec; i++) {
            s = &o->sec[i];
            if (s->out >= 0 && s->out < NSEG && !is_part(s) && !is_lines(s))
                use(s);
        }
    if (start->defined)
        use(start->sec);
    follow();
    /* the lines of the functions that are there, and the names of their
     * files */
    for (o = objects; o; o = o->next)
        for (i = 0; i < o->nsec; i++) {
            s = &o->sec[i];
            for (k = 0; s->out >= 0 && is_lines(s) && k < s->nrela; k++) {
                t = target_of(o, s->rela + k * 24);
                if (t && t->used && t->flags & SHF_EXECINSTR) {
                    use(s);
                    break;
                }
            }
        }
    follow();
    for (o = objects; o; o = o->next)
        for (i = 0; i < o->nsec; i++)
            if (!o->sec[i].used && o->sec[i].out < NSEG)
                o->sec[i].out = -1;
}

/* ---- layout ---- */

static void place_sections(void)
{
    Object *o;
    InSec *s;
    LinkSym *y;
    int i, lines;
    unsigned long *size;

    /* the lists of lines are for std::runtime::faults: without it they are
     * left out, and so they are from a program that runs without an
     * operating system, which has nobody to report a fault and may be at
     * an address that their 32 bits cannot hold */
    if (!intern_str("__lines")->lsym || no_system)
        for (o = objects; o; o = o->next)
            for (i = 0; i < o->nsec; i++)
                if (is_lines(&o->sec[i]))
                    o->sec[i].out = -1;
    for (i = 0; i < NSEG; i++)
        seg_align[i] = 64;

    /* the lists of lines come last, so that they are one list */
    for (lines = 0; lines < 2; lines++) {
        if (lines)
            lines_at = seg_size[SEG_RO] = round_up(seg_size[SEG_RO], 4);
        for (o = objects; o; o = o->next)
            for (i = 0; i < o->nsec; i++) {
                s = &o->sec[i];
                if (s->out < 0 || lines != is_lines(s))
                    continue;
                size = s->out < NSEG ? &seg_size[s->out]
                    : &debug[s->out - NSEG].size;
                *size = round_up(*size, s->align);
                s->addr = *size;              /* relative for now */
                *size += s->size;
                if (s->out < NSEG && seg_align[s->out] < s->align)
                    seg_align[s->out] = s->align;
            }
    }
    lines_end = seg_size[SEG_RO];
    for (y = symbols; y; y = y->next)
        if (y->common_align) {
            seg_size[SEG_BSS] = round_up(seg_size[SEG_BSS],
                                         y->common_align);
            y->value = seg_size[SEG_BSS];
            seg_size[SEG_BSS] += y->size;
            if (seg_align[SEG_BSS] < y->common_align)
                seg_align[SEG_BSS] = y->common_align;
        }
}

/* Count the entries of the global offset table. */
static void scan_got(void)
{
    Object *o;
    InSec *s;
    LinkSym *y;
    unsigned long k, info;
    int i;

    for (o = objects; o; o = o->next)
        for (i = 0; i < o->nsec; i++) {
            s = &o->sec[i];
            if (s->out < 0)
                continue;
            for (k = 0; k < s->nrela; k++) {
                info = get(s->rela + k * 24 + 8, 8);
                switch (info & 0xffffffffUL) {
                case R_X86_64_GOTPCREL:
                case R_X86_64_GOTPCRELX:
                case R_X86_64_REX_GOTPCRELX:
                    if (info >> 32 >= (unsigned long)o->nsym)
                        damaged(o->name);
                    y = o->sym[info >> 32];
                    if (!y)
                        die("%s: unsupported relocation", o->name);
                    if (!y->got)
                        y->got = ++got_count;
                    break;
                case R_X86_64_GOTTPOFF:
                    if (info >> 32 >= (unsigned long)o->nsym)
                        damaged(o->name);
                    y = o->sym[info >> 32];
                    if (!y)
                        die("%s: unsupported relocation", o->name);
                    if (!y->got_offset)
                        y->got_offset = ++got_count;
                }
            }
        }
}

static unsigned long address(const LinkSym *y)
{
    if (!y->defined)
        return 0;
    if (y->common_align)
        return seg_addr[SEG_BSS] + y->value;
    return y->value + (y->sec ? y->sec->addr : 0);
}

static void define(const char *name, unsigned long value)
{
    LinkSym *y;

    y = intern_str(name)->lsym;
    if (y && !y->defined) {
        y->defined = 1;
        y->value = value;
    }
}

/* Relocate a section whose contents will be at `to`. */
static void relocate(Object *o, InSec *s, char *to)
{
    unsigned long k, info, off, target, at, v;
    long add;
    const char *r;
    LinkSym *y;
    Local *l;
    int size, ok;
    const char *name;

    for (k = 0; k < s->nrela; k++) {
        r = s->rela + k * 24;
        off = get(r, 8);
        info = get(r + 8, 8);
        add = (long)get(r + 16, 8);
        if (info >> 32 >= (unsigned long)o->nsym)
            damaged(o->name);
        y = o->sym[info >> 32];
        l = y ? NULL : &o->local[info >> 32];
        name = y ? y->name->s : l->name;
        if (y)
            target = address(y);
        else
            target = l->value + (l->sec ? l->sec->addr : 0);
        size = 4;
        ok = 1;
        at = s->addr + off;
        v = target + (unsigned long)add;
        switch (info & 0xffffffffUL) {
        case R_X86_64_NONE:
            continue;
        case R_X86_64_64:
            size = 8;
            break;
        case R_X86_64_PC64:
            v -= at;
            size = 8;
            break;
        case R_X86_64_PC32:
        case R_X86_64_PLT32:
            v -= at;
            ok = (long)v == (int)v;
            break;
        case R_X86_64_32:
            ok = v <= 0xffffffffUL;
            break;
        case R_X86_64_32S:
            ok = (long)v == (int)v;
            break;
        case R_X86_64_GOTPCREL:
        case R_X86_64_GOTPCRELX:
        case R_X86_64_REX_GOTPCRELX:
            v = got_addr + (y->got - 1) * 8 + (unsigned long)add - at;
            break;
        case R_X86_64_GOTTPOFF:
            v = got_addr + (y->got_offset - 1) * 8 + (unsigned long)add - at;
            break;
        case R_X86_64_TPOFF32:
            v -= thread_pointer;
            ok = (long)v == (int)v;
            break;
        case R_X86_64_DTPOFF64:       /* in .debug_info */
            v -= seg_addr[SEG_TDATA];
            size = 8;
            break;
        default:
            die("%s: unsupported relocation type %lu", o->name,
                info & 0xffffffffUL);
        }
        if (!ok)
            error_at(NULL, "%s: reference to '%s' is out of range", o->name,
                     name);
        if (s->type == SHT_NOBITS || off > s->size
            || s->size - off < (unsigned long)size)
            damaged(o->name);
        put(to + off, v, size);
    }
}

/* ---- output ---- */

static void append(Buf *b, unsigned long v, int n)
{
    char t[8];

    put(t, v, n);
    buf_put(b, t, (size_t)n);
}

static void out_symbol(Buf *tab, Buf *str, const char *name, int info,
                       int shndx, unsigned long value, unsigned long size)
{
    append(tab, str->len, 4);
    buf_put(str, name, strlen(name) + 1);
    append(tab, (unsigned long)info, 2);
    append(tab, (unsigned long)shndx, 2);
    append(tab, value, 8);
    append(tab, size, 8);
}

static void program_header(char *p, unsigned long type, unsigned long flags,
                           unsigned long off, unsigned long addr,
                           unsigned long filesz, unsigned long memsz)
{
    put(p, type, 4);
    put(p + 4, flags, 4);
    put(p + 8, off, 8);
    put(p + 16, addr, 8);
    put(p + 24, addr, 8);
    put(p + 32, filesz, 8);
    put(p + 40, memsz, 8);
    put(p + 48, type == PT_LOAD ? PAGE : 16, 8);
}

static void pad(Buf *b, unsigned long n)
{
    static const char zeros[64];
    unsigned long k;

    while (b->len < n) {
        k = n - b->len;
        buf_put(b, zeros, k < sizeof zeros ? k : sizeof zeros);
    }
}

static void section_header(Buf *b, unsigned long name, unsigned long type,
                           unsigned long flags, unsigned long addr,
                           unsigned long off, unsigned long size,
                           unsigned long link, unsigned long info,
                           unsigned long align, unsigned long entry)
{
    append(b, name, 4);
    append(b, type, 4);
    append(b, flags, 8);
    append(b, addr, 8);
    append(b, off, 8);
    append(b, size, 8);
    append(b, link, 4);
    append(b, info, 4);
    append(b, align, 8);
    append(b, entry, 8);
}

/* Append the debug sections. */
static void put_debug(Buf *out)
{
    Object *o;
    InSec *s;
    int i, k;

    for (k = 0; k < ndebug; k++) {
        debug[k].off = out->len;
        pad(out, out->len + debug[k].size);
        for (o = objects; o; o = o->next)
            for (i = 0; i < o->nsec; i++) {
                s = &o->sec[i];
                if (s->out != NSEG + k)
                    continue;
                memcpy(out->p + debug[k].off + s->addr, s->data, s->size);
                relocate(o, s, out->p + debug[k].off + s->addr);
            }
    }
}

/* The section table and symbols are for debuggers and objdump. */
static void add_debug_info(Buf *out, const unsigned long *seg_off)
{
    static const char names[] =
        "\0.rodata\0.text\0.data\0.bss\0.symtab\0.strtab\0.shstrtab";
    static const int name_off[] = {1, 9, 15, 21};
    static const int flags[] = {
        SHF_ALLOC, SHF_ALLOC | SHF_EXECINSTR, SHF_ALLOC | SHF_WRITE,
        SHF_ALLOC | SHF_WRITE
    };
    Buf tab, str;
    Object *o;
    Local *l;
    LinkSym *y;
    int i, locals, seg;
    unsigned long tab_off, str_off, name_at, name;

    memset(&tab, 0, sizeof tab);
    memset(&str, 0, sizeof str);
    out_symbol(&tab, &str, "", 0, 0, 0, 0);
    for (o = objects; o; o = o->next)
        for (i = 1; i < o->first_global; i++) {
            l = &o->local[i];
            if (l->sec && l->sec->out >= 0 && *l->name
                && l->sec->out < SEG_TDATA && l->type <= STT_FUNC)
                out_symbol(&tab, &str, l->name, l->type, l->sec->out + 1,
                           l->value + l->sec->addr, l->size);
        }
    locals = (int)(tab.len / 24);
    for (y = symbols; y; y = y->next) {
        if (!y->defined
            || (y->sec && (y->sec->out < 0 || y->sec->out >= SEG_TDATA)))
            continue;
        seg = y->common_align ? SEG_BSS + 1 : y->sec ? y->sec->out + 1
            : SHN_ABS;
        out_symbol(&tab, &str, y->name->s, STB_GLOBAL << 4 | y->type, seg,
                   address(y), y->size);
    }
    put_debug(out);
    pad(out, round_up(out->len, 8));
    tab_off = out->len;
    buf_put(out, tab.p, tab.len);
    str_off = out->len;
    buf_put(out, str.p, str.len);
    name_at = out->len;
    buf_put(out, names, sizeof names);
    for (i = 0; i < ndebug; i++)
        buf_put(out, debug[i].name, strlen(debug[i].name) + 1);
    name = out->len - name_at;
    pad(out, round_up(out->len, 8));
    put(out->p + 40, out->len, 8);
    put(out->p + 58, 64, 2);
    put(out->p + 60, (unsigned long)(8 + ndebug), 2);
    put(out->p + 62, 7, 2);
    section_header(out, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    for (i = 0; i <= SEG_BSS; i++)
        section_header(out, (unsigned long)name_off[i],
                       i == SEG_BSS ? SHT_NOBITS : SHT_PROGBITS,
                       (unsigned long)flags[i], seg_addr[i], seg_off[i],
                       seg_size[i], 0, 0, 16, 0);
    section_header(out, 26, SHT_SYMTAB, 0, 0, tab_off, tab.len, 6,
                   (unsigned long)locals, 8, 24);
    section_header(out, 34, SHT_STRTAB, 0, 0, str_off, str.len, 0, 0, 1, 0);
    section_header(out, 42, SHT_STRTAB, 0, 0, name_at, name, 0, 0, 1, 0);
    name = sizeof names;
    for (i = 0; i < ndebug; i++) {
        section_header(out, name, SHT_PROGBITS, 0, 0, debug[i].off,
                       debug[i].size, 0, 0, 1, 0);
        name += strlen(debug[i].name) + 1;
    }
    free(tab.p);
    free(str.p);
}

/* Is path a directory?  An empty one would be removed like a file.  The
 * path itself is not opened, as that waits where it is a pipe: what is asked
 * for is the directory's name for itself, which only a directory has.  One
 * that may not be searched counts as well, where that can be told. */
static int is_directory(const char *path)
{
    FILE *f;
    Buf b;
    int is;

    memset(&b, 0, sizeof b);
    buf_puts(&b, path);
    buf_puts(&b, "/.");
    buf_putc(&b, 0);
    errno = 0;
    f = fopen((const char *)b.p, "rb");
    is = f != NULL;
#ifdef EACCES
    if (!f && errno == EACCES)
        is = 1;
#endif
    if (f)
        fclose(f);
    free(b.p);
    return is;
}

static void write_file(const char *path, const Buf *b, int executable)
{
    FILE *f;
    int special;
    Buf cmd;

    /* a program that is running cannot be overwritten, only replaced; but
     * not /dev/null.  What is in /dev/shm are files like others. */
    special = strncmp(path, "/dev/", 5) == 0
        && strncmp(path, "/dev/shm/", 9) != 0;
    if (!special && is_directory(path))
        die("cannot write '%s': it is a directory", path);
    if (!special)
        remove(path);
    f = fopen(path, "wb");
    if (!f)
        die("cannot write '%s'", path);
    fwrite(b->p, 1, b->len, f);
    if (ferror(f) | fclose(f)) {
        if (!special)
            remove(path);
        die("error writing '%s'", path);
    }
    if (special || !executable)
        return;
    memset(&cmd, 0, sizeof cmd);
    buf_puts(&cmd, "chmod +x");
    shell_quote(&cmd, path);
    if (system(cmd.p) != 0)
        die("cannot make '%s' executable", path);
}

void link_output(const char *path, const char *entry, unsigned long base,
                 int flat)
{
    Object *o;
    InSec *s;
    LinkSym *y, *start;
    Buf out;
    char *to;
    unsigned long at, headers, off[NSEG], got_off, tls_off;
    int i;

    start = symbol(entry);
    start->weak = 0;
    need(start);
    for (y = symbols; y; y = y->next)
        if (y->defined)
            y->weak = 0;
    drop_unused(start);
    place_sections();
    scan_got();
    got_off = round_up(seg_size[SEG_DATA], 8);
    if (got_count)
        seg_size[SEG_DATA] = got_off + got_count * 8;
    /* so are the values of thread-local objects */
    if (seg_align[SEG_TDATA] < seg_align[SEG_TBSS])
        seg_align[SEG_TDATA] = seg_align[SEG_TBSS];
    tls_off = round_up(seg_size[SEG_DATA], seg_align[SEG_TDATA]);
    if (seg_size[SEG_TDATA])
        seg_size[SEG_DATA] = tls_off + seg_size[SEG_TDATA];
    headers = flat ? 16 : 64 + 5 * 56;
    off[SEG_RO] = round_up(headers, seg_align[SEG_RO]);
    seg_addr[SEG_RO] = base + off[SEG_RO];
    for (i = SEG_TEXT; i <= SEG_DATA; i++) {
        off[i] = round_up(off[i - 1] + seg_size[i - 1], PAGE);
        seg_addr[i] = base + off[i];
    }
    /* .bss follows .data directly in memory */
    at = round_up(seg_addr[SEG_DATA] + seg_size[SEG_DATA],
                  seg_align[SEG_BSS]);
    seg_addr[SEG_BSS] = at;
    off[SEG_BSS] = off[SEG_DATA] + seg_size[SEG_DATA];
    got_addr = seg_addr[SEG_DATA] + got_off;
    seg_addr[SEG_TDATA] = seg_addr[SEG_DATA] + tls_off;
    seg_addr[SEG_TBSS] = round_up(seg_addr[SEG_TDATA] + seg_size[SEG_TDATA],
                                  seg_align[SEG_TBSS]);
    thread_pointer = round_up(seg_addr[SEG_TBSS] + seg_size[SEG_TBSS],
                              seg_align[SEG_TDATA]);
    for (o = objects; o; o = o->next)
        for (i = 0; i < o->nsec; i++)
            if (o->sec[i].out >= 0 && o->sec[i].out < NSEG)
                o->sec[i].addr += seg_addr[o->sec[i].out];
    define("__bss_start", seg_addr[SEG_BSS]);
    define("_GLOBAL_OFFSET_TABLE_", got_addr);
    define("__tls_image", seg_addr[SEG_TDATA]);
    define("__tls_image_size", seg_size[SEG_TDATA]);
    define("__tls_size", thread_pointer - seg_addr[SEG_TDATA]);
    define("__tls_align", seg_align[SEG_TDATA]);
    define("__lines", seg_addr[SEG_RO] + lines_at);
    define("__lines_end", seg_addr[SEG_RO] + lines_end);
    define("_etext", seg_addr[SEG_TEXT] + seg_size[SEG_TEXT]);
    define("_edata", seg_addr[SEG_DATA] + seg_size[SEG_DATA]);
    define("_end", seg_addr[SEG_BSS] + seg_size[SEG_BSS]);
    if (no_system)
        check_system();
    for (y = symbols; y; y = y->next)
        if (!y->defined && !y->weak && y->obj && y != start) {
            /* what begins the program calls it, in a file that the
             * programmer has never seen */
            if (strcmp(y->name->s, "main") == 0 && !no_system)
                error_at(NULL, "there is no function 'main', where the "
                         "program begins");
            else
                error_at(NULL, "undefined reference to '%s' in %s",
                         y->name->s, y->obj->name);
        }
    if (!start->defined)
        error_at(NULL, "there is no function '%s', where the program "
                 "begins", entry);
    if (error_count)
        exit(EXIT_FAILURE);

    memset(&out, 0, sizeof out);
    pad(&out, off[SEG_DATA] + seg_size[SEG_DATA]);
    for (i = 0; i <= SEG_DATA; i++)
        seg_data[i] = out.p + off[i];
    seg_data[SEG_TDATA] = seg_data[SEG_DATA] + tls_off;
    for (o = objects; o; o = o->next)
        for (i = 0; i < o->nsec; i++) {
            s = &o->sec[i];
            if (s->out < 0 || s->out >= NSEG || s->type == SHT_NOBITS)
                continue;
            to = seg_data[s->out] + (s->addr - seg_addr[s->out]);
            memcpy(to, s->data, s->size);
            relocate(o, s, to);
        }
    for (y = symbols; y; y = y->next)
        if (y->got)
            put(seg_data[SEG_DATA] + got_off + (y->got - 1) * 8, address(y),
                8);
    for (y = symbols; y; y = y->next)
        if (y->got_offset)
            put(seg_data[SEG_DATA] + got_off + (y->got_offset - 1) * 8,
                address(y) - thread_pointer, 8);
    if (error_count)
        exit(EXIT_FAILURE);

    if (flat) {
        /* it begins with a jump to the entry and ends with .bss */
        out.p[0] = (char)0xe9;
        put(out.p + 1, address(start) - (base + 5), 4);
        pad(&out, seg_addr[SEG_BSS] + seg_size[SEG_BSS] - base);
        write_file(path, &out, 0);
        free(out.p);
        return;
    }
    memcpy(out.p, "\177ELF\2\1\1", 7);
    put(out.p + 16, ET_EXEC, 2);
    put(out.p + 18, EM_X86_64, 2);
    put(out.p + 20, 1, 4);
    put(out.p + 24, address(start), 8);
    put(out.p + 32, 64, 8);
    put(out.p + 52, 64, 2);
    put(out.p + 54, 56, 2);
    put(out.p + 56, 5, 2);
    at = off[SEG_RO] + seg_size[SEG_RO];
    program_header(out.p + 64, PT_LOAD, 4, 0, base, at, at);
    program_header(out.p + 120, PT_LOAD, 5, off[SEG_TEXT],
                   seg_addr[SEG_TEXT], seg_size[SEG_TEXT],
                   seg_size[SEG_TEXT]);
    program_header(out.p + 176, PT_LOAD, 6, off[SEG_DATA],
                   seg_addr[SEG_DATA], seg_size[SEG_DATA],
                   seg_addr[SEG_BSS] + seg_size[SEG_BSS]
                   - seg_addr[SEG_DATA]);
    program_header(out.p + 232, PT_GNU_STACK, 6, 0, 0, 0, 0);
    program_header(out.p + 288, PT_TLS, 4, off[SEG_DATA] + tls_off,
                   seg_addr[SEG_TDATA], seg_size[SEG_TDATA],
                   thread_pointer - seg_addr[SEG_TDATA]);
    put(out.p + 288 + 48, seg_align[SEG_TDATA], 8);
    add_debug_info(&out, off);
    write_file(path, &out, 1);
    free(out.p);
}
