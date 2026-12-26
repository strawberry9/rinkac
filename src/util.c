/* util.c - memory, buffers, interned names, diagnostics */
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include "cc.h"

int error_count;
int error_part;               /* the statement or declaration parsed, or 0 */
int opt_warn = 1;

/* Everything lives until exit, so a bump allocator is all we need. */
void *xalloc(size_t n)
{
    static char *cur;
    static size_t left;
    char *p;

    n = (n + 15) / 16 * 16;
    if (n > 65536) {
        p = calloc(1, n);
        if (!p)
            die("out of memory");
        return p;
    }
    if (n > left) {
        left = (size_t)1 << 20;
        cur = calloc(1, left);
        if (!cur)
            die("out of memory");
    }
    p = cur;
    cur += n;
    left -= n;
    return p;
}

void buf_put(Buf *b, const char *s, size_t n)
{
    if (b->len + n + 1 > b->cap) {
        b->cap = (b->len + n + 1) * 2;
        if (b->cap < 64)
            b->cap = 64;
        b->p = b->p ? realloc(b->p, b->cap) : malloc(b->cap);
        if (!b->p)
            die("out of memory");
    }
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = 0;
}

void buf_putc(Buf *b, int c)
{
    char ch;

    ch = (char)c;
    buf_put(b, &ch, 1);
}

void buf_puts(Buf *b, const char *s)
{
    buf_put(b, s, strlen(s));
}

/* The names, in a table that doubles when it has two for each place.
 * The old table stays where it is, as all that xalloc gives. */
static Name **names;
static size_t name_places, name_count;

static void more_names(void)
{
    Name **old, *p, *next;
    size_t n, i;

    old = names;
    n = name_places;
    name_places = n ? 2 * n : 8192;
    names = xalloc(name_places * sizeof *names);
    for (i = 0; i < n; i++)
        for (p = old[i]; p; p = next) {
            next = p->next;
            p->next = names[p->hash % name_places];
            names[p->hash % name_places] = p;
        }
}

Name *intern(const char *s, size_t n)
{
    unsigned h = 2166136261U;
    size_t i;
    Name *p;

    for (i = 0; i < n; i++)
        h = (h ^ (unsigned char)s[i]) * 16777619U;
    if (name_count >= 2 * name_places)
        more_names();
    for (p = names[h % name_places]; p; p = p->next)
        if (p->hash == h && p->len == (int)n && memcmp(p->s, s, n) == 0)
            return p;
    p = xalloc(sizeof *p);
    p->s = xalloc(n + 1);
    memcpy(p->s, s, n);
    p->len = (int)n;
    p->hash = h;
    p->next = names[h % name_places];
    names[h % name_places] = p;
    name_count++;
    return p;
}

Name *intern_str(const char *s)
{
    return intern(s, strlen(s));
}

/* The text of the files, to show the line of a message. */
typedef struct Source {
    const char *file, *text;
    size_t len;
    struct Source *next;
} Source;

static Source *sources;

void keep_source(const char *file, const char *text, size_t len)
{
    Source *s;

    s = xalloc(sizeof *s);
    s->file = file;
    s->text = text;
    s->len = len;
    s->next = sources;
    sources = s;
}

/* The white space that the line of t begins with, and how long it is. */
static const char *indent_of(const Token *t, int *n)
{
    Source *s;
    const char *p, *end;
    int line;

    *n = 0;
    for (s = sources; s && strcmp(s->file, t->file) != 0; s = s->next)
        ;
    if (!s)
        return NULL;
    p = s->text;
    end = p + s->len;
    for (line = 1; line < t->line && p < end; p++)
        if (*p == '\n')
            line++;
    if (line != t->line)
        return NULL;
    while (p + *n < end && (p[*n] == ' ' || p[*n] == '\t'))
        ++*n;
    return p;
}

/* Whether next, the statement after the one that begins with body and
 * belongs to the if or the loop at guard, looks like a part of it too: it
 * stands in the same line, or it is indented as body is, and that is more
 * than the line of guard. */
int indented_alike(const Token *guard, const Token *body, const Token *next)
{
    const char *g, *b, *x;
    int gn, bn, xn;

    g = indent_of(guard, &gn);
    b = indent_of(body, &bn);
    x = indent_of(next, &xn);
    if (!g || !b || !x || bn != body->col - 1 || gn >= bn
        || memcmp(g, b, (size_t)gn) != 0)
        return 0;
    if (next->line == body->line)
        return 1;
    return xn == bn && xn == next->col - 1 && memcmp(b, x, (size_t)bn) == 0;
}

enum { SHOWN = 100 };         /* bytes of a line that are shown */

/* Is c a byte of a character of UTF-8, but not its first? */
#define INSIDE(c) (((unsigned char)(c) & 0xc0) == 0x80)

/* Print the line of t, and a mark below where t begins. */
static void show_line(const Token *t)
{
    static const Source *last_source;
    static const char *last_start;
    static int last_line;
    Source *s;
    const char *p, *end, *q;
    int line, col, n, from, before;

    for (s = sources; s && strcmp(s->file, t->file) != 0; s = s->next)
        ;
    if (!s || t->col < 1)
        return;
    /* from the line that was shown last, if this one is not before it:
     * many messages do not each read the file from its beginning */
    p = s->text;
    line = 1;
    if (s == last_source && last_line <= t->line) {
        p = last_start;
        line = last_line;
    }
    end = s->text + s->len;
    for (; line < t->line && p < end; p++)
        if (*p == '\n')
            line++;
    if (line != t->line)
        return;
    last_source = s;
    last_line = line;
    last_start = p;
    for (q = p; q < end && *q != '\n' && *q != '\r'; q++)
        ;
    n = (int)(q - p);
    col = t->col - 1;
    if (col > n)
        return;
    /* without what it is indented by, and only the part around t if the
     * line is long */
    for (from = 0; from < col && (p[from] == ' ' || p[from] == '\t'); from++)
        ;
    if (col - from >= SHOWN - 20)
        for (from = col - SHOWN / 2; INSIDE(p[from]); from++)
            ;
    if (n - from > SHOWN)
        for (n = from + SHOWN; INSIDE(p[n]); n--)
            ;
    before = 0;
    for (q = p + from; q < p + col; q++)
        before += !INSIDE(*q);
    fputs("    ", stderr);
    for (q = p + from; q < p + n; q++)
        fputc(*q == '\t' ? ' ' : *q, stderr);
    fprintf(stderr, "\n    %*s^\n", before, "");
}

static void report(const Token *t, const char *kind, const char *fmt,
                   va_list ap)
{
    fflush(stdout);
    if (t && t->file && t->col > 0)
        fprintf(stderr, "%s:%d:%d: ", t->file, t->line, t->col);
    else if (t && t->file)
        fprintf(stderr, "%s:%d: ", t->file, t->line);
    else
        fprintf(stderr, "rinkac: ");
    fprintf(stderr, "%s: ", kind);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    if (t && t->file)
        show_line(t);
}

/* How many letters have to be changed, added, removed or swapped with their
 * neighbor to make b of a; `most` or more count as `most`. */
static int distance(const char *a, const char *b, int most)
{
    enum { LONGEST = 40 };
    int d[3][LONGEST + 1];
    int la, lb, i, j, *two, *one, *row, best, v;

    la = (int)strlen(a);
    lb = (int)strlen(b);
    if (la > LONGEST || lb > LONGEST || la - lb >= most || lb - la >= most)
        return most;
    for (j = 0; j <= lb; j++)
        d[0][j] = j;
    for (i = 1; i <= la; i++) {
        row = d[i % 3];
        one = d[(i + 2) % 3];
        two = d[(i + 1) % 3];
        row[0] = best = i;
        for (j = 1; j <= lb; j++) {
            v = one[j - 1] + (a[i - 1] != b[j - 1]);
            if (one[j] + 1 < v)
                v = one[j] + 1;
            if (row[j - 1] + 1 < v)
                v = row[j - 1] + 1;
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1]
                && two[j - 2] + 1 < v)
                v = two[j - 2] + 1;
            row[j] = v;
            if (v < best)
                best = v;
        }
        if (best >= most)
            return most;
    }
    return d[la % 3][lb] < most ? d[la % 3][lb] : most;
}

const char *nearest_name(const char *s, const char *const *list, int n)
{
    const char *found;
    int i, d, most;

    /* a third of the letters may be wrong, but none of a short name */
    if (strlen(s) < 4)
        return NULL;
    most = (int)strlen(s) / 3 + 1;
    found = NULL;
    for (i = 0; i < n; i++) {
        if (strcmp(list[i], s) == 0)
            continue;
        d = distance(s, list[i], most + 1);
        /* of two that are as near, the first in the alphabet */
        if (d < most || (d == most && found && strcmp(list[i], found) < 0)) {
            most = d;
            found = list[i];
        }
    }
    return found;
}

void each_name(void (*f)(Name *n, void *arg), void *arg)
{
    size_t i;
    Name *p;

    for (i = 0; i < name_places; i++)
        for (p = names[i]; p; p = p->next)
            f(p, arg);
}

/* One mistake is not to be reported many times.  The parser says which
 * statement or declaration it is at.  Of its errors, a message is reported
 * once however often it applies, and none is after an error that left the
 * parser without a value to go on with, as what follows is mostly a
 * consequence.  A name that is not declared is reported once in a
 * function. */
enum { REMEMBERED = 8 };

static int parts, whole, poisoned, shown, quiet;
int opt_errors = 20;
static int said_part, said;
static unsigned long said_key[REMEMBERED];

/* A number that two messages share if they have the same text. */
static unsigned long message_key(const char *fmt, va_list ap)
{
    unsigned long h;
    const char *p, *q;
    int is_long;

    h = 5381;
    for (p = fmt; *p; p++) {
        if (*p != '%') {
            h = h * 33 + (unsigned char)*p;
            continue;
        }
        for (p++; *p == '.' || *p == '-' || (*p >= '0' && *p <= '9'); p++)
            ;
        is_long = *p == 'l';
        if (is_long)
            p++;
        switch (*p) {
        case 's':
            for (q = va_arg(ap, const char *); q && *q; q++)
                h = h * 33 + (unsigned char)*q;
            break;
        case 'd': case 'u': case 'x': case 'c':
            if (is_long)
                h = h * 33 + va_arg(ap, unsigned long);
            else
                h = h * 33 + (unsigned long)va_arg(ap, int);
            break;
        case '%':
            break;
        default:
            return h;                 /* what follows is not known */
        }
    }
    return h;
}

/* Begin a statement or a declaration; returns the one around it, for
 * end_part. */
int new_part(void)
{
    int outer;

    outer = error_part;
    error_part = ++parts;
    return outer;
}

/* Begin a function or a declaration outside of them, which is a part too;
 * returns the one around it. */
int new_whole(void)
{
    int outer;

    outer = whole;
    whole = error_part;
    return outer;
}

void end_whole(int outer)
{
    whole = outer;
}

/* A parameter or variable of this function has no name, which was reported:
 * the first name that is not declared is the one it should have. */
static int nameless, nameless_in;

void lacks_name(void)
{
    if (nameless_in != whole)
        nameless = 0;
    nameless_in = whole;
    nameless++;
}

/* The name t is not declared.  Has that been reported in this function?
 * Then the statement has no more to say. */
int missing_again(const Token *t)
{
    if (!whole || t->name->missing != whole) {
        if (is_poisoned())            /* the message is not shown */
            return 0;
        t->name->missing = whole;
        if (!whole || nameless_in != whole || nameless == 0)
            return 0;
        nameless--;
    }
    error_count++;
    quiet = 1;
    poisoned = error_part;
    return 1;
}

/* The same for a member that the structure r does not have: it may have the
 * name of something else that is missing.  In other functions as well, if it
 * is the same structure: then that is where the mistake is. */
int member_missing_again(const Token *t, Record *r)
{
    if (!r->lost_members && r->missing != t->name
        && (!whole || t->name->no_member != whole)) {
        if (!is_poisoned()) {
            t->name->no_member = whole;
            r->missing = t->name;
        }
        return 0;
    }
    error_count++;
    quiet = 1;
    poisoned = error_part;
    return 1;
}

/* Nothing more is reported of this statement. */
void poison_part(void)
{
    poisoned = error_part;
}

int is_poisoned(void)
{
    return error_part && poisoned == error_part;
}

static int repeats(const Token *t, unsigned long key)
{
    int i;

    if (!error_part || !t || !t->file)
        return 0;
    if (said_part != error_part) {
        said_part = error_part;
        said = 0;
    }
    for (i = 0; i < said; i++)
        if (said_key[i] == key)
            return 1;
    if (said < REMEMBERED)
        said_key[said++] = key;
    return 0;
}

void error_at(const Token *t, const char *fmt, ...)
{
    va_list ap;
    unsigned long key;

    error_count++;
    va_start(ap, fmt);
    key = message_key(fmt, ap);
    va_end(ap);
    if (error_part && (poisoned == error_part || repeats(t, key))) {
        quiet = 1;
        return;
    }
    quiet = 0;
    va_start(ap, fmt);
    report(t, "error", fmt, ap);
    va_end(ap);
    if (++shown == opt_errors)
        die("too many errors");
}

/* At the end: an error that was counted and never shown would leave the
 * programmer with nothing.  No such case is known; this is for the one that
 * is not. */
void check_shown(void)
{
    if (error_count && !shown)
        fprintf(stderr, "rinkac: error: the program has an error that "
                "rinkac found and did not name; that is a mistake of "
                "rinkac\n");
}

void fatal_at(const Token *t, const char *fmt, ...)
{
    va_list ap;

    /* what a statement with an error cannot go on with needs no words */
    if (error_part && shown
        && (poisoned == error_part || (said_part == error_part && said)))
        exit(EXIT_FAILURE);
    va_start(ap, fmt);
    report(t, "error", fmt, ap);
    va_end(ap);
    exit(EXIT_FAILURE);
}

void warn_at(const Token *t, const char *fmt, ...)
{
    va_list ap;

    /* first the errors: a warning after one is often what follows from
     * it, and comes again when the program compiles */
    quiet = !opt_warn || error_count != 0;
    if (quiet)
        return;
    va_start(ap, fmt);
    report(t, "warning", fmt, ap);
    va_end(ap);
}

/* More about the error or warning before it, if that was reported. */
void note_at(const Token *t, const char *fmt, ...)
{
    va_list ap;

    if (quiet)
        return;
    va_start(ap, fmt);
    report(t, "note", fmt, ap);
    va_end(ap);
}

void die(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    report(NULL, "fatal", fmt, ap);
    va_end(ap);
    exit(EXIT_FAILURE);
}
