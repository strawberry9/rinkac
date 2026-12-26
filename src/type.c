/* type.c - type representation, compatibility and layout queries */
#include <stdlib.h>
#include <string.h>
#include "cc.h"

#define BASIC(kind) {kind, 0, NULL, 0, NULL, 0, 0, NULL, NULL, NULL}
static Type basic[T_LDOUBLE + 1] = {
    BASIC(T_VOID), BASIC(T_BOOL), BASIC(T_SCHAR), BASIC(T_UCHAR),
    BASIC(T_SHORT), BASIC(T_USHORT), BASIC(T_INT), BASIC(T_UINT),
    BASIC(T_LONG), BASIC(T_ULONG), BASIC(T_I128), BASIC(T_U128),
    BASIC(T_FLOAT), BASIC(T_DOUBLE), BASIC(T_LDOUBLE)
};

Type *ty_basic[T_LDOUBLE + 1] = {
    &basic[T_VOID], &basic[T_BOOL], &basic[T_SCHAR], &basic[T_UCHAR],
    &basic[T_SHORT], &basic[T_USHORT], &basic[T_INT], &basic[T_UINT],
    &basic[T_LONG], &basic[T_ULONG], &basic[T_I128], &basic[T_U128],
    &basic[T_FLOAT], &basic[T_DOUBLE], &basic[T_LDOUBLE]
};
Type *ty_void = &basic[T_VOID];
Type *ty_bool = &basic[T_BOOL];
Type *ty_uchar = &basic[T_UCHAR];
Type *ty_int = &basic[T_INT];
Type *ty_uint = &basic[T_UINT];
Type *ty_long = &basic[T_LONG];
Type *ty_ulong = &basic[T_ULONG];
Type *ty_float = &basic[T_FLOAT];
Type *ty_double = &basic[T_DOUBLE];
Type *ty_ldouble = &basic[T_LDOUBLE];
Type *ty_wchar = &basic[T_INT];
Type *ty_va_list;

Type *new_type(int kind, Type *base)
{
    Type *t;

    t = xalloc(sizeof *t);
    t->kind = kind;
    t->base = base;
    return t;
}

Type *ptr_to(Type *t)
{
    return new_type(T_PTR, t);
}

Type *array_of(Type *t, long len)
{
    Type *a;

    a = new_type(T_ARRAY, t);
    a->len = len;
    return a;
}

Type *vector_of(Type *t, long len)
{
    Type *v;

    v = new_type(T_VECTOR, t);
    v->len = len;
    return v;
}

int is_vector(const Type *t)
{
    return t->kind == T_VECTOR;
}

/* A slice of elements of type t: a part of an array, as the address of its
 * first element and their number.  It is a structure with the members ptr
 * and len, and slices of the same elements are the same structure. */
Type *slice_of(Type *t)
{
    static Record *slices;
    Record *r;
    Member *m;
    Type *s;

    for (r = slices; r; r = r->next)
        if (compatible(r->slice, t))
            return r->type;
    r = xalloc(sizeof *r);
    r->slice = t;
    r->complete = 1;
    r->size = 16;
    r->align = 8;
    m = r->members = xalloc(sizeof *m);
    m->name = intern_str("ptr");
    m->type = ptr_to(t);
    m = m->next = xalloc(sizeof *m);
    m->name = intern_str("len");
    m->type = ty_ulong;
    m->offset = 8;
    s = new_type(T_STRUCT, NULL);
    s->rec = r;
    r->type = s;
    r->next = slices;
    slices = r;
    return s;
}

int is_slice(const Type *t)
{
    return t->kind == T_STRUCT && t->rec->slice;
}

/* Add qualifiers.  Qualifying an array qualifies its elements. */
Type *qualified(Type *t, int quals)
{
    Type *n;

    if ((t->quals | quals) == t->quals && t->kind != T_ARRAY)
        return t;
    if (quals == 0)
        return t;
    n = xalloc(sizeof *n);
    *n = *t;
    if (t->kind == T_ARRAY)
        n->base = qualified(t->base, quals);
    else
        n->quals |= quals;
    return n;
}

Type *unqual(Type *t)
{
    Type *n;

    if (!t->quals)
        return t;
    if (t->en)
        return t->en->type;
    if (t->kind <= T_LDOUBLE)
        return ty_basic[t->kind];
    n = xalloc(sizeof *n);
    *n = *t;
    n->quals = 0;
    return n;
}

long type_size(const Type *t)
{
    static const char sizes[] = {
        1, 1, 1, 1, 2, 2, 4, 4, 8, 8, 16, 16, 4, 8, 16, 8
    };

    switch (t->kind) {
    case T_ARRAY: return t->len < 0 ? 0 : t->len * type_size(t->base);
    case T_FUNC: return 1;
    case T_VECTOR: return 16;
    case T_STRUCT:
    case T_UNION:
        complete_record(t->rec);
        return t->rec->size;
    }
    return sizes[t->kind];
}

int type_align(const Type *t)
{
    if (t->kind == T_ARRAY)
        return type_align(t->base);
    if (is_record(t)) {
        complete_record(t->rec);
        return t->rec->complete ? t->rec->align : 1;
    }
    return (int)type_size(t);
}

int is_integer(const Type *t)
{
    return t->kind >= T_BOOL && t->kind <= T_U128;
}

int is_unsigned(const Type *t)
{
    return t->kind == T_BOOL || t->kind == T_UCHAR || t->kind == T_USHORT
        || t->kind == T_UINT || t->kind == T_ULONG || t->kind == T_U128
        || t->kind == T_PTR;
}

int is_floating(const Type *t)
{
    return t->kind >= T_FLOAT && t->kind <= T_LDOUBLE;
}

int is_arith(const Type *t)
{
    return t->kind >= T_BOOL && t->kind <= T_LDOUBLE;
}

int is_scalar(const Type *t)
{
    return t->kind >= T_BOOL && t->kind <= T_PTR;
}

/* The enumeration that t is, if it is one with a name. */
Enum *enum_of(const Type *t)
{
    return t->en && t->en->tag ? t->en : NULL;
}

int is_record(const Type *t)
{
    return t->kind == T_STRUCT || t->kind == T_UNION;
}

int is_wide(const Type *t)
{
    return t->kind == T_I128 || t->kind == T_U128;
}

int is_block(const Type *t)
{
    return is_record(t) || is_wide(t);
}

static int complete(const Type *t, int here)
{
    if (t->kind == T_VOID)
        return 0;
    if (t->kind == T_ARRAY)
        return t->len >= 0 && complete(t->base, here);
    if (is_record(t)) {
        complete_record(t->rec);
        return t->rec->complete && (!here || members_known(t->rec));
    }
    return 1;
}

/* Does the current module know all of t?  Not the members of a structure
 * that another module keeps to itself. */
int is_complete(const Type *t)
{
    return complete(t, 1);
}

/* Is the size of t known, whoever may use it? */
int has_layout(const Type *t)
{
    return complete(t, 0);
}

Type *promoted(Type *t)
{
    if (t->kind >= T_BOOL && t->kind <= T_INT)
        return ty_int;
    return unqual(t);
}

Type *arg_promoted(Type *t)
{
    return t->kind == T_FLOAT ? ty_double : promoted(t);
}

int compatible(Type *a, Type *b)
{
    Param *p, *q;

    if (a == b)
        return 1;
    if (a->kind != b->kind || a->quals != b->quals)
        return 0;
    switch (a->kind) {
    case T_PTR:
        return compatible(a->base, b->base);
    case T_ARRAY:
        return (a->len < 0 || b->len < 0 || a->len == b->len)
            && compatible(a->base, b->base);
    case T_VECTOR:
        return a->base->kind == b->base->kind;
    case T_STRUCT:
    case T_UNION:
        return a->rec == b->rec;
    case T_FUNC:
        if (!compatible(unqual(a->base), unqual(b->base)))
            return 0;
        if (a->variadic != b->variadic)
            return 0;
        for (p = a->params, q = b->params; p && q; p = p->next, q = q->next)
            if (!compatible(unqual(p->type), unqual(q->type)))
                return 0;
        return !p && !q;
    }
    return 1;
}

/* a and b must be compatible. */
Type *composite(Type *a, Type *b)
{
    Type *t;
    Param *p, *q, *n, **end;

    if (a == b)
        return a;
    if (a->kind == T_PTR || a->kind == T_ARRAY) {
        t = new_type(a->kind, composite(a->base, b->base));
        t->quals = a->quals;
        t->len = a->len >= 0 ? a->len : b->len;
        return t;
    }
    if (a->kind != T_FUNC)
        return a;
    t = xalloc(sizeof *t);
    *t = *a;
    t->base = composite(a->base, b->base);
    end = &t->params;
    for (p = a->params, q = b->params; p && q; p = p->next, q = q->next) {
        n = xalloc(sizeof *n);
        *n = *p;
        n->type = compatible(p->type, q->type)
            ? composite(p->type, q->type) : p->type;
        *end = n;
        end = &n->next;
    }
    *end = NULL;
    return t;
}

/* ---- names for diagnostics ---- */

/* The declaration of `inner` with the type t, as C writes it: a pointer to
 * a function that takes an int is `void (*inner)(int)`. */
static const char *spelled(Type *t, const char *inner)
{
    static const char *const names[] = {
        "void", "bool", "signed char", "char", "short", "unsigned short",
        "int", "unsigned int", "long", "unsigned long", "__int128",
        "unsigned __int128",
        "float", "double", "__builtin_f80"
    };
    char num[32];
    const char *quals, *name;
    Param *p;
    Buf b, v;

    while (is_record(t) && t->rec->outer)
        t = t->rec->outer;            /* its members are those of this */
    quals = t->quals & Q_CONST ? t->quals & Q_VOLATILE ? "const volatile"
        : "const" : t->quals & Q_VOLATILE ? "volatile" : "";
    memset(&b, 0, sizeof b);
    if (is_slice(t)) {
        buf_puts(&b, "[]");
        if (*quals) {
            buf_putc(&b, ' ');
            buf_puts(&b, quals);
        }
        if (*inner) {
            buf_putc(&b, ' ');
            buf_puts(&b, inner);
        }
        return spelled(t->rec->slice, b.p);
    }
    switch (t->kind) {
    case T_PTR:
        if (t->base->kind == T_FUNC || t->base->kind == T_ARRAY
            || t->base->kind == T_VECTOR)
            buf_putc(&b, '(');
        buf_putc(&b, '*');
        buf_puts(&b, quals);
        if (t->quals & Q_RESTRICT)
            buf_puts(&b, *quals ? " restrict" : "restrict");
        if ((t->quals & (Q_CONST | Q_VOLATILE | Q_RESTRICT)) && *inner)
            buf_putc(&b, ' ');
        buf_puts(&b, inner);
        if (t->base->kind == T_FUNC || t->base->kind == T_ARRAY
            || t->base->kind == T_VECTOR)
            buf_putc(&b, ')');
        return spelled(t->base, b.p);
    case T_ARRAY:
        buf_puts(&b, inner);
        if (t->len >= 0) {
            sprintf(num, "[%ld]", t->len);
            buf_puts(&b, num);
        } else {
            buf_puts(&b, "[]");
        }
        return spelled(t->base, b.p);
    case T_VECTOR:
        buf_puts(&b, inner);
        sprintf(num, "[%ld]", t->len);
        buf_puts(&b, num);
        inner = b.p;
        memset(&b, 0, sizeof b);
        memset(&v, 0, sizeof v);
        buf_puts(&v, "vector ");
        buf_puts(&v, names[t->base->kind]);
        name = v.p;
        break;
    case T_FUNC:
        buf_puts(&b, inner);
        buf_putc(&b, '(');
        for (p = t->params; p; p = p->next) {
            buf_puts(&b, spelled(p->type, ""));
            if (p->next || t->variadic)
                buf_puts(&b, ", ");
        }
        buf_puts(&b, t->variadic ? "...)" : t->params ? ")" : "void)");
        return spelled(t->base, b.p);
    case T_STRUCT:
    case T_UNION:
        name = t->rec->known_as ? item_path(t->rec->known_as)
            : t->rec->item ? item_path(t->rec->item)
            : t->rec->tag ? t->rec->tag->s
            : t->kind == T_STRUCT ? "struct { ... }" : "union { ... }";
        break;
    default:
        name = !enum_of(t) ? names[t->kind]
            : t->en->item ? item_path(t->en->item) : t->en->tag->s;
    }
    if (*quals) {
        buf_puts(&b, quals);
        buf_putc(&b, ' ');
    }
    buf_puts(&b, name);
    if (*inner && strncmp(inner, "[]", 2) != 0)
        buf_putc(&b, ' ');
    buf_puts(&b, inner);
    return b.p;
}

const char *type_name(Type *t)
{
    return spelled(t, "");
}
