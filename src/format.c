/* format.c - the formats of printf and scanf
 *
 * A format is C's, and is checked when it is compiled: a conversion has to
 * suit the size and the kind of its argument, as %d an int and %ld a long.
 * What C does not have, %v and a slice as text, becomes something that C can
 * print before the call, which is a plain C one: the function may be
 * glibc's. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cc.h"

static Token *at;             /* the format */
static Node **next;           /* the argument that comes next */
static Node *rest;            /* the arguments after it */
static int count;             /* of the arguments used so far */
static Buf spec;              /* the conversion that is parsed now */
static int length_at;         /* where its length is, or would be */
static Buf out;               /* the format for C */
static int conversions;       /* of the format, so far */

/* TEMPORARY, for rewriting the sources: a format without lengths is one of
 * RinkaC, where the argument says how long it is.  Say what C needs. */
static int old_formats(void)
{
    static int known;

    if (!known)
        known = getenv("RINKAC_OLD_FORMATS") ? 1 : -1;
    return known > 0;
}

static void fix(const char *length, int c)
{
    fprintf(stderr, "FIXFMT:%s:%d:%d:%d:%.*s%s%c\n", at->file, at->line,
            at->col, conversions, length_at, spec.p, length, c);
}

/* Add an argument of the conversion; returns NULL if there is none. */
static Node *take(void)
{
    if (!*next) {
        error_at(at, "'%s' has no argument", spec.p);
        return NULL;
    }
    count++;
    rest = (*next)->next;
    return *next;
}

/* Put n in the place of the argument taken last. */
static void replace(Node *n)
{
    n->next = rest;
    *next = n;
    next = &n->next;
}

static void mismatch(const Node *n, const char *want)
{
    error_at(n->tok, "'%s' needs %s, but its argument is '%s'", spec.p, want,
             type_name(n->type));
}

static int is_text(const Type *t)
{
    return t->kind == T_PTR && (t->base->kind == T_UCHAR
                                || t->base->kind == T_SCHAR);
}

static int is_wide_text(const Type *t)
{
    return t->kind == T_PTR && t->base->kind == T_INT && !t->base->en;
}

Node *text_node(const char *s, Token *t)
{
    Sym *y;

    y = new_static(array_of(ty_uchar, (long)strlen(s) + 1), ".Lstr");
    y->is_string = 1;
    y->data = xalloc(sizeof *y->data);
    data_put(y->data, 0L, s, (long)strlen(s) + 1);
    y->defined = 1;
    return decay(new_var(y, t));
}

static Node *bool_text(Node *n)
{
    Node *r;

    r = new_node(N_COND, ptr_to(ty_uchar), n->tok);
    r->a = n;
    r->b = text_node("true", n->tok);
    r->c = text_node("false", n->tok);
    return r;
}

/* The shortest text that reads back as the number n. */
static Node *number_text(Node *n)
{
    Node *call;
    Type *ty;

    ty = n->type;
    call = new_node(N_CALL, ptr_to(ty_uchar), n->tok);
    call->a = decay(parse_in(std_mod, ty->kind == T_FLOAT
                             ? "std::runtime::shortest::f32_text"
                             : "std::runtime::shortest::f64_text", n->tok));
    call->b = decay(new_var(new_temp(array_of(ty_uchar, 32L)), n->tok));
    n->next = NULL;
    call->b->next = n;
    return call;
}

/* The names and values of an enumeration's constants, as enum_text reads
 * them. */
static Sym *name_table(Enum *e)
{
    const EnumConst *c;
    unsigned long v;
    long len;
    int i;
    char value[4];
    Data *d;

    if (e->table)
        return e->table;
    complete_enum(e);
    d = xalloc(sizeof *d);
    len = 0;
    for (c = e->consts; c; c = c->next) {
        v = (unsigned long)c->sym->value;
        for (i = 0; i < 4; i++)
            value[i] = (char)(v >> (i * 8) & 255);
        data_put(d, len, value, 4L);
        data_put(d, len + 4, c->sym->name->s, (long)c->sym->name->len + 1);
        len += 4 + c->sym->name->len + 1;
    }
    e->table = new_static(array_of(ty_uchar, len), ".Lenum");
    e->table->data = d;
    e->table->defined = 1;
    return e->table;
}

/* The name of the constant that n equals, or its number if there is none. */
static Node *constant_text(Node *n, Enum *e)
{
    Node *call, *arg;

    call = new_node(N_CALL, ptr_to(ty_uchar), n->tok);
    call->a = decay(parse_in(std_mod, "std::runtime::names::enum_text", n->tok));
    call->b = arg = decay(new_var(new_temp(array_of(ty_uchar, 12L)), n->tok));
    n->next = NULL;
    arg = arg->next = new_cast(n, ty_int, n->tok);
    arg = arg->next = decay(new_var(name_table(e), n->tok));
    arg->next = new_num((long)e->nconsts, ty_int, n->tok);
    return call;
}

/* The length of a conversion, as C has them: 0 for none, 'H' for hh, 'h',
 * 'l', or 'L'.  ll, j, z and t are an l: they all say 64 bits here. */
static int length(const char **p)
{
    int c;

    c = **p;
    if (!c || !strchr("hljztL", c))
        return 0;
    ++*p;
    if (c == **p && (c == 'h' || c == 'l')) {
        ++*p;
        return c == 'h' ? 'H' : 'l';
    }
    return c == 'h' || c == 'L' ? c : 'l';
}

static void put_length(int len)
{
    if (len == 'H')
        buf_puts(&out, "hh");
    else if (len)
        buf_putc(&out, len);
}

/* The conversion with the length that suits an argument of this size. */
static const char *suited(const Type *t, int c)
{
    static Buf b;

    b.len = 0;
    buf_puts(&b, spec.p);
    b.len = (size_t)length_at;
    if (type_size(t) == 8)
        buf_putc(&b, 'l');
    /* an unsigned long is printed with u, which takes no sign */
    buf_putc(&b, c == 'd' && is_unsigned(t) && type_size(t) == 8
             && !strpbrk(spec.p, "+ ") ? 'u' : c);
    buf_putc(&b, 0);
    return b.p;
}

/* The number that * takes from the arguments. */
static int star(void)
{
    Node *n;

    n = take();
    if (!n)
        return 0;
    if (!is_integer(n->type)) {
        error_at(n->tok, "'*' in a format needs an integer, but its argument "
                 "is '%s'", type_name(n->type));
        return 0;
    }
    replace(new_cast(n, ty_int, n->tok));
    return 1;
}

/* Copy digits or a * to the format; returns 0 after an error. */
static int width(const char **p, int print)
{
    if (print && **p == '*') {
        ++*p;
        buf_putc(&out, '*');
        return star();
    }
    while (**p >= '0' && **p <= '9')
        buf_putc(&out, *(*p)++);
    return 1;
}

static void print_text(Node *n)
{
    buf_putc(&out, 's');
    replace(n);
}

static int is_text_slice(const Type *t)
{
    return is_slice(t) && (t->rec->slice->kind == T_UCHAR
                           || t->rec->slice->kind == T_SCHAR);
}

/* A slice of characters: C prints it as %.*s, and has its length first. */
static void print_slice(Node *n)
{
    Node *len;

    len = slice_arguments(n, n->tok);
    buf_puts(&out, ".*s");
    len->next->next = rest;
    *next = len;
    next = &len->next->next;
}

/* Put the argument of an integer conversion; c is d or u, or a base. */
static void print_integer(Node *n, int c, int len)
{
    Type *t;
    const char *what;
    int uns;

    t = n->type;
    if (is_wide(t)) {
        print_text(wide_text(n, c, n->tok));
        return;
    }
    uns = c != 'd';
    if (old_formats() && !len) {
        if (type_size(t) == 8) {
            len = 'l';
            c = c == 'd' && t->kind == T_ULONG ? 'u' : c;
            fix("l", c);
        } else if (c == 'd' && t->kind == T_UINT) {
            c = 'u';
            fix("", c);
        } else if (uns && t->kind == T_SCHAR) {
            len = 'H';
            fix("hh", c);
        } else if (uns && t->kind == T_SHORT) {
            len = 'h';
            fix("h", c);
        }
        uns = c != 'd';
    }
    if (len == 'l' ? type_size(t) != 8 : type_size(t) > 4) {
        what = len == 'l' ? uns ? "an 'unsigned long'" : "a 'long'"
            : len == 'H' ? uns ? "an 'unsigned char'" : "a 'signed char'"
            : len == 'h' ? uns ? "an 'unsigned short'" : "a 'short'"
            : uns ? "an 'unsigned int'" : "an 'int'";
        error_at(n->tok, "'%s' prints %s, but its argument is '%s': write "
                 "'%s'", spec.p, what, type_name(t), suited(t, c));
        replace(n);
        return;
    }
    put_length(len);
    buf_putc(&out, c);
    if (len == 'H')
        n = new_cast(n, uns ? ty_uchar : ty_basic[T_SCHAR], n->tok);
    else if (len == 'h')
        n = new_cast(n, ty_basic[uns ? T_USHORT : T_SHORT], n->tok);
    replace(new_cast(n, len == 'l' ? t : promoted(n->type), n->tok));
}

static void print_float(Node *n, int c, int len)
{
    if (len == 'L' ? n->type->kind != T_LDOUBLE
        : len && len != 'l')
        error_at(n->tok, "'%s' in a format: a 'double' takes no length",
                 spec.p);
    if (n->type->kind == T_LDOUBLE)
        buf_putc(&out, 'L');
    else
        n = new_cast(n, ty_double, n->tok);
    buf_putc(&out, c);
    replace(n);
}

/* %v: the value as RinkaC writes it, whatever its type. */
static void print_value(Node *n)
{
    Type *t;

    t = n->type;
    if (t->kind == T_BOOL) {
        print_text(bool_text(n));
    } else if (enum_of(t)) {
        print_text(constant_text(n, enum_of(t)));
    } else if (is_integer(t)) {
        /* by its value, whatever its size and sign */
        if (is_wide(t)) {
            print_text(wide_text(n, 'd', n->tok));
        } else {
            if (type_size(t) == 8)
                buf_putc(&out, 'l');
            else if (t->kind == T_UINT)
                t = ty_uint;
            else
                t = ty_int;
            buf_putc(&out, is_unsigned(t) ? 'u' : 'd');
            replace(new_cast(n, t, n->tok));
        }
    } else if (t->kind == T_FLOAT || t->kind == T_DOUBLE) {
        print_text(number_text(n));
    } else if (is_text(t)) {
        print_text(n);
    } else if (is_text_slice(t)) {
        print_slice(n);
    } else if (t->kind == T_PTR) {
        buf_putc(&out, 'p');
        replace(n);
    } else {
        mismatch(n, "a number, a bool, a pointer or text");
        replace(n);
    }
}

/* The length that C needs for the integer or number that n points to; NULL
 * if it cannot be stored there. */
static const char *pointed(const Node *n, int floating)
{
    const Type *t;

    if (n->type->kind != T_PTR || (n->type->base->quals & Q_CONST))
        return NULL;
    t = n->type->base;
    if (floating)
        return t->kind == T_FLOAT ? "" : t->kind == T_DOUBLE ? "l"
            : t->kind == T_LDOUBLE ? "L" : NULL;
    if (!is_integer(t) || t->kind == T_BOOL)
        return NULL;
    switch (type_size(t)) {
    case 1: return "hh";
    case 2: return "h";
    case 4: return "";
    case 8: return "l";
    }
    return NULL;
}

static void store_to(Node *n, int c, int floating, int len)
{
    const char *length, *given;

    length = pointed(n, floating);
    given = len == 'H' ? "hh" : len == 'h' ? "h" : len == 'l' ? "l"
        : len == 'L' ? "L" : "";
    if (!length)
        mismatch(n, floating ? "the address of a 'float' or a 'double'"
                 : "the address of an integer");
    else if (old_formats() && !len && *length)
        fix(length, c);
    else if (strcmp(length, given) != 0)
        error_at(n->tok, "'%s' stores %s, but its argument is '%s': write "
                 "'%.*s%s%c'", spec.p,
                 floating ? len == 'l' ? "a 'double'" : "a 'float'"
                 : len == 'l' ? "a 'long'" : len == 'h' ? "a 'short'"
                 : len == 'H' ? "a 'char'" : "an 'int'",
                 type_name(n->type), length_at, spec.p, length, c);
    buf_puts(&out, length ? length : "");
    buf_putc(&out, c);
    replace(n);
}

/* The flags that a conversion of printf takes, or NULL if there is no such
 * conversion. */
static const char *flags_of(int c)
{
    switch (c) {
    case 'd': case 'i': return "-0+ ";
    case 'u': return "-0";
    case 'x': case 'X': case 'o': case 'b': return "-0#";
    case 'e': case 'E': case 'f': case 'F': case 'g': case 'G': case 'a':
    case 'A': return "-0+ #";
    case 's': case 'v': case 'c': case 'p': return "-";
    case 'n': return "";
    }
    return NULL;
}

static void percent(void)
{
    note_at(at, "the format for a '%%' is '%%%%'");
}

/* Report what is wrong with a conversion that ends in c; p follows c. */
static void bad_conversion(int c, const char *p)
{
    (void)p;
    if (c) {
        error_at(at, "there is no conversion '%s'", spec.p);
        percent();
    } else {
        error_at(at, "'%s' at the end of a format", spec.p);
        percent();
    }
}

/* Keep the text from p up to end as the conversion's, for messages. */
static void set_spec(const char *p, const char *end)
{
    spec.len = 0;
    buf_puts(&spec, "%");
    for (; p < end && *p; p++)
        buf_putc(&spec, *p);
}

/* A conversion of printf, after its %.  Returns what follows it, or NULL
 * after an error that makes the rest pointless. */
static const char *print_spec(const char *p)
{
    const char *start, *flags_end, *allowed;
    int c, precise, len, wide;
    Node *n;

    precise = 0;
    for (start = p; *p && strchr("-+ #0", *p); p++)
        buf_putc(&out, *p);
    flags_end = p;
    set_spec(start, p + 1);
    if (!width(&p, 1))
        return NULL;
    if (*p == '.') {
        precise = 1;
        buf_putc(&out, *p++);
        set_spec(start, p + 1);
        if (!width(&p, 1))
            return NULL;
    }
    length_at = (int)(p - start) + 1;
    len = length(&p);
    c = *p;
    wide = len == 'l' && (c == 's' || c == 'c');
    if (wide)
        buf_putc(&out, 'l');
    set_spec(start, p + 1);
    conversions++;
    allowed = flags_of(c);
    if (!allowed) {
        bad_conversion(c, p + 1);
        return NULL;
    }
    for (; start < flags_end; start++)
        if (!strchr(allowed, *start)) {
            error_at(at, "'%s' in a format: '%c' takes no '%c'", spec.p, c,
                     *start);
            if (*start == ' ')
                percent();
            return NULL;
        }
    if (precise && strchr("vcpn", c)) {
        error_at(at, "'%s' in a format: '%c' takes no precision", spec.p, c);
        return NULL;
    }
    if (len && !wide && strchr("vscp", c)) {
        error_at(at, "'%s' in a format: '%c' takes no length", spec.p, c);
        return NULL;
    }
    n = take();
    if (!n)
        return NULL;
    switch (c) {
    case 'v':
        print_value(n);
        break;
    case 'i':
        c = 'd';
        /* fall through */
    case 'd': case 'u': case 'x': case 'X': case 'o': case 'b': case 'c':
        if (!is_integer(n->type)) {
            mismatch(n, "an integer");
            replace(n);
        } else if (c == 'c') {
            buf_putc(&out, c);
            replace(new_cast(n, ty_int, n->tok));
        } else {
            print_integer(n, c, len);
        }
        break;
    case 's':
        if (wide) {
            if (!is_wide_text(n->type))
                mismatch(n, "wide text, an 'int *'");
            print_text(n);
            break;
        }
        if (n->type->kind == T_BOOL) {
            print_text(bool_text(n));
            break;
        }
        if (is_text_slice(n->type)) {
            if (precise) {
                error_at(at, "'%s' in a format: a slice has its length, so "
                         "it takes no precision", spec.p);
                return NULL;
            }
            print_slice(n);
            break;
        }
        if (!is_text(n->type))
            mismatch(n, "text");
        print_text(n);
        break;
    case 'p':
        if (n->type->kind != T_PTR)
            mismatch(n, "a pointer");
        buf_putc(&out, c);
        replace(n);
        break;
    case 'n':
        store_to(n, c, 0, len);
        break;
    default:
        if (is_floating(n->type)) {
            print_float(n, c, len);
        } else {
            mismatch(n, "a 'float' or a 'double'");
            replace(n);
        }
    }
    return p + 1;
}

/* Text that scanf reads into a whole array has to fit there: so it takes a
 * width, and the array has one byte more for the 0 that ends the text. */
static void check_text_room(const Node *n, int c, long wide)
{
    const Node *a;
    const char *rest, *unit;
    long room;

    for (a = n; a->kind == N_CAST; a = a->a)
        ;
    if (a->kind != N_ADDR || a->a->type->kind != T_ARRAY
        || a->a->type->len <= 1 || !is_complete(a->a->type))
        return;
    room = type_size(a->a->type);
    unit = "bytes";
    if (is_wide_text(n->type)) {
        room /= 4;
        unit = "elements";
    }
    if (c == 'c') {
        if (wide > room)
            error_at(n->tok, "'%s' reads %ld characters, and the array that "
                     "they go to has %ld %s", spec.p, wide, room, unit);
    } else if (wide == 0) {
        rest = spec.p + 1 + strspn(spec.p + 1, "0123456789");
        error_at(n->tok, "'%s' reads text of any length, and the array that "
                 "it goes to has %ld %s: write the width that fits, "
                 "'%%%ld%s%s'", spec.p, room, unit, room - 1, rest,
                 c == '[' && !strchr(rest, ']') ? "...]" : "");
    } else if (wide >= room) {
        error_at(n->tok, "'%s' reads %ld characters and adds the 0 that "
                 "ends them, and the array that they go to has %ld %s",
                 spec.p, wide, room, unit);
    }
}

/* The same for scanf. */
static const char *scan_spec(const char *p)
{
    const char *start, *end;
    int c, skip, wide_text, len;
    long wide;
    Node *n;

    start = p;
    skip = *p == '*';
    if (skip)
        buf_putc(&out, *p++);
    for (wide = 0, end = p; *end >= '0' && *end <= '9' && wide < 100000000L;
         end++)
        wide = wide * 10 + (*end - '0');
    width(&p, 0);
    length_at = (int)(p - start) + 1;
    len = length(&p);
    c = *p;
    wide_text = len == 'l' && c && strchr("sc[", c) != NULL;
    if (wide_text)
        buf_putc(&out, 'l');
    set_spec(start, p + 1);
    conversions++;
    if (!c || !strchr("diouxXnefgaEFGApsc[", c)
        || (len && !wide_text && strchr("psc[", c))) {
        bad_conversion(c, p + 1);
        return NULL;
    }
    p++;
    end = p;
    if (c == '[') {                   /* a ] that comes first is a member */
        if (*p == '^')
            p++;
        if (*p == ']')
            p++;
        while (*p && *p != ']')
            p++;
        if (!*p) {
            error_at(at, "'[' without ']' in a format");
            return NULL;
        }
        p++;
    }
    n = skip ? NULL : take();
    if (!skip && !n)
        return NULL;
    if (skip) {
        put_length(wide_text ? 0 : len);
        buf_putc(&out, c);
    } else if (strchr("diouxXn", c)) {
        store_to(n, c, 0, len);
    } else if (strchr("efgaEFGA", c)) {
        store_to(n, c == 'F' ? 'f' : c, 1, len);
    } else {
        if (c == 'p' ? n->type->kind != T_PTR || n->type->base->kind != T_PTR
            : !(wide_text ? is_wide_text(n->type) : is_text(n->type))
            || (n->type->base->quals & Q_CONST))
            mismatch(n, c == 'p' ? "the address of a pointer"
                     : wide_text ? "room for wide text, an 'int *'"
                     : "room for text");
        else if (c != 'p')
            check_text_room(n, c, wide);
        buf_putc(&out, c);
        replace(n);
    }
    for (; end < p; end++)
        buf_putc(&out, *end);
    return p;
}

/* Which argument of std's function of this name is its format, counted from
 * 1?  It is negative for scanf's family, and 0 for other functions. */
int format_argument(const char *name)
{
    static const struct { const char *name; int arg; } list[] = {
        {"printf", 1}, {"fprintf", 2}, {"sprintf", 2}, {"snprintf", 3},
        {"dprintf", 2},
        {"scanf", -1}, {"fscanf", -2}, {"sscanf", -2}
    };
    size_t i;

    for (i = 0; i < sizeof list / sizeof list[0]; i++)
        if (strcmp(list[i].name, name) == 0)
            return list[i].arg;
    return 0;
}

/* Check the arguments of a call of such a function.  Those after the format
 * have the types they were written with; this converts them for the call. */
void check_format(Node **args, int which)
{
    Node *f, *n;
    Sym *s;
    const char *p, *end;
    int i;

    for (i = which < 0 ? -which : which; i > 1 && *args; i--)
        args = &(*args)->next;
    f = *args;
    if (!f)
        return;                       /* too few arguments: reported */
    at = f->tok;
    if (f->kind != N_ADDR || f->a->kind != N_VAR || !f->a->sym->is_string) {
        error_at(f->tok, "a format must be a string literal, so that it can "
                 "be checked");
        if (f->next)
            note_at(f->tok, "a function of your own with '...' can give "
                    "'vsnprintf' a format that is made at run time");
        else
            note_at(f->tok, "print text with \"%%s\"");
        return;
    }
    next = &f->next;
    count = conversions = 0;
    spec.len = out.len = 0;
    s = f->a->sym;
    p = s->data->p;
    end = p + s->data->len - 1;
    while (p && p < end) {
        if (*p == '\0') {
            error_at(at, "a format with a '\\0' in it");
            return;
        }
        buf_putc(&out, *p);
        if (*p++ != '%')
            continue;
        if (*p == '%')
            buf_putc(&out, *p++);
        else
            p = which < 0 ? scan_spec(p) : print_spec(p);
    }
    if (!p)
        return;
    if (*next) {
        n = *next;
        error_at(n->tok, "the format has %d conversion%s, but there are more "
                 "arguments", count, count == 1 ? "" : "s");
        return;
    }
    if ((long)out.len + 1 != s->data->len
        || memcmp(out.p, s->data->p, out.len) != 0) {
        if (!unevaluated && !only_checked)
            s->referenced--;
        buf_putc(&out, 0);
        n = text_node(out.p, f->tok);
        n->type = f->type;
        n->next = f->next;
        *args = n;
    }
}

/* ---- strftime ---- */

/* What strftime of other libraries and languages has, and what to do here */
static const struct {
    int c;
    const char *note;
} not_in_strftime[] = {
    {'k', "the hour is '%H', from 00 to 23"},
    {'l', "the hour is '%I', from 01 to 12"},
    {'P', "'%p' is AM or PM"},
    {'s', "the seconds since 1970 are the 'time_t': print it with 'printf'"},
    {'f', "a 'tm' has nothing smaller than seconds"},
    {'L', "a 'tm' has nothing smaller than seconds"},
    {'N', "a 'tm' has nothing smaller than seconds"},
    {'-', "the day without a zero is '%e', which puts a space there; "
          "'printf' can print the members of the 'tm' in any way"}
};

/* Is one of these pairs the letter c and the one character that follows it,
 * as "H:" in "%H:%M"? */
static int is_one_of(const char *pairs, int c, int separator)
{
    for (; *pairs; pairs += 2)
        if (pairs[0] == c && pairs[1] == separator)
            return 1;
    return 0;
}

/* The format of strftime, if it is a string literal. */
void check_time_format(const Node *f)
{
    const char *p, *end;
    size_t i;
    int c, before;

    if (!f || f->kind != N_ADDR || f->a->kind != N_VAR
        || !f->a->sym->is_string)
        return;
    at = f->tok;
    end = NULL;                       /* where the one before ended, */
    before = 0;                       /* and its letter */
    for (p = f->a->sym->data->p; *p; p++) {
        if (*p != '%')
            continue;
        c = *++p;
        if (!end || p != end + 2)     /* one character and a % between */
            before = 0;
        spec.len = 0;
        buf_putc(&spec, '%');
        buf_putc(&spec, c);
        if ((c == 'E' && p[1] && strchr("cCxXyY", p[1]))
            || (c == 'O' && p[1] && strchr("deHImMSuUVwWy", p[1])))
            c = *++p;
        if (!c) {
            error_at(at, "'%%' at the end of a format");
            percent();
            return;
        }
        if (!strchr("aAbBcCdDeFgGhHIjmMnprRStTuUVwWxXyYzZ%", c)) {
            error_at(at, "'strftime' has no conversion '%s'", spec.p);
            for (i = 0; i < sizeof not_in_strftime
                            / sizeof not_in_strftime[0]; i++)
                if (not_in_strftime[i].c == c)
                    note_at(at, "%s", not_in_strftime[i].note);
            return;
        }
        if (c == 'm' && before && is_one_of("H:I:H.", before, *end))
            error_at(at, "'%%m' is the month, and this comes after the hour: "
                     "the minute is '%%M'");
        if (c == 'M' && before
            && is_one_of("Y-Y/Y.d.d/d-y-y/e.", before, *end))
            error_at(at, "'%%M' is the minute, and this is in a date: the "
                     "month is '%%m'");
        end = p + 1;
        before = c;
    }
}
