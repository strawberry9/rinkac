/* expr.c - expressions: parsing, type checking and constant folding.
 *
 * Trees leave this file fully typed, with every conversion explicit, so
 * the code generator never applies language rules.  Constant operands are
 * folded as nodes are built; an integer constant expression is simply one
 * that came out as N_NUM. */
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <limits.h>
#include <string.h>
#include "cc.h"

Token *tok;
Func *cur_func;
int unevaluated;
int only_checked;

static int after_and;         /* does the operand follow a &? */
static int top_op;            /* the operator of the last operand, or 0 if it
                               * has none or is in parentheses */
static Token *bare_assign;    /* the `=` of the last expression, unless it is
                               * in parentheses */
static int effects;           /* counts what does more than find a value */

static Node *unary(void);
static Node *cast_expr(void);
static int element_fits(Type *have, Type *want);
static int is_lvalue(const Node *n);
static Node *as_place(Node *n, Token *t);
static Node *postfix_ops(Node *n);
static Node *member(Node *n, Token *op);
static Node *address_of(Node *n, Token *t);
static Node *new_member(Node *rec, Member *m, Token *t);

/* How deep the expression is that is being parsed.  What walks the tree
 * later calls itself for every level, and the stack has an end. */
int mismatches;

#define MAX_NESTING 2000
static int nesting;

static void deeper(const Token *t)
{
    if (++nesting > MAX_NESTING)
        fatal_at(t, "this expression is nested too deeply: the limit is %d "
                 "levels", MAX_NESTING);
}

/* ---- node construction ---- */

Node *new_node(int kind, Type *type, Token *t)
{
    Node *n;

    n = xalloc(sizeof *n);
    n->kind = kind;
    n->type = type;
    n->tok = t;
    return n;
}

/* Reduce v to the range of integer (or pointer) type t. */
long wrap(long v, const Type *t)
{
    switch (t->kind) {
    case T_BOOL: return v != 0;
    case T_SCHAR: return (signed char)v;
    case T_UCHAR: return (unsigned char)v;
    case T_SHORT: return (short)v;
    case T_USHORT: return (unsigned short)v;
    case T_INT: return (int)v;
    case T_UINT: return (long)(unsigned)v;
    }
    return v;
}

Node *new_num(long v, Type *type, Token *t)
{
    Node *n;

    n = new_node(N_NUM, type, t);
    n->num = wrap(v, type);
    return n;
}

Node *new_fnum(long double v, Type *type, Token *t)
{
    Node *n;
    volatile float f;
    volatile double d;

    n = new_node(N_FNUM, type, t);
    if (type->kind == T_FLOAT) {
        f = (float)v;
        n->fnum = f;
    } else if (type->kind == T_DOUBLE) {
        d = (double)v;
        n->fnum = d;
    } else {
        n->fnum = v;
    }
    return n;
}

Node *new_var(Sym *s, Token *t)
{
    Node *n;

    if (s->room && !unevaluated) {
        /* the first place in there that is aligned enough */
        n = new_node(N_ADDR, ty_long, t);
        n->a = new_var(s->room, t);
        n = new_binary(N_ADD, n, new_num(s->align - 1L, ty_long, t), t);
        n = new_binary(N_AND, n, new_num(-(long)s->align, ty_long, t), t);
        return new_deref(new_cast(n, ptr_to(s->type), t), t);
    }

    n = new_node(N_VAR, s->type, t);
    n->sym = s;
    if (!unevaluated && !only_checked) {
        s->referenced++;
        n->num = 1;
    }
    return n;
}

/* The value of a const object that is known; the object itself may then be
 * unused. */
static Node *known_value(Node *n)
{
    Node *r, *c;

    if (n->sym->constant->kind == N_PAIR) {
        r = wide_again(n->sym->constant, n->tok);
    } else {
        r = xalloc(sizeof *r);
        *r = *n->sym->constant;
        r->type = unqual(r->type);
        r->tok = n->tok;
        r->next = NULL;
        if (r->kind != N_NUM && r->kind != N_FNUM) {
            /* an address: as the object's type says what is there, and
             * whether that can be written to */
            c = r;
            r = new_node(N_CAST, unqual(n->sym->type), n->tok);
            r->a = c;
        }
    }
    if (n->num) {
        n->num = 0;
        n->sym->referenced--;
    }
    return r;
}

/* What stands for an expression that is wrong.  The error is reported, and
 * what the statement would say of this value is not worth reporting. */
static Node *bad(Token *t)
{
    poison_part();
    return new_num(0, ty_int, t);
}

static int is_const(const Node *n)
{
    return n->kind == N_NUM || n->kind == N_FNUM;
}

static int is_null(const Node *n)
{
    return n->kind == N_NUM && n->num == 0
        && (is_integer(n->type)
            || (n->type->kind == T_PTR && n->type->base->kind == T_VOID
                && !n->type->base->quals));
}

/* Address of an lvalue as symbol + offset; sym is NULL for absolutes. */
static int const_lval(Node *n, Sym **sym, long *off)
{
    switch (n->kind) {
    case N_VAR:
        if (n->sym->is_local || n->sym->is_tls)
            return 0;
        *sym = n->sym;
        *off = 0;
        return 1;
    case N_DEREF:
        return const_addr(n->a, sym, off);
    case N_MEMBER:
        if (!const_lval(n->a, sym, off))
            return 0;
        *off += n->mem->offset;
        return 1;
    }
    return 0;
}

int const_addr(Node *n, Sym **sym, long *off)
{
    switch (n->kind) {
    case N_NUM:
        *sym = NULL;
        *off = n->num;
        return 1;
    case N_ADDR:
        return const_lval(n->a, sym, off);
    case N_CAST:
        return !is_floating(n->a->type) && type_size(n->type) == 8
            && type_size(n->a->type) == 8 && const_addr(n->a, sym, off);
    case N_ADD:
        if (type_size(n->type) != 8)
            return 0;
        if (n->b->kind == N_NUM && const_addr(n->a, sym, off)) {
            *off += n->b->num;
            return 1;
        }
        if (n->a->kind == N_NUM && const_addr(n->b, sym, off)) {
            *off += n->a->num;
            return 1;
        }
        return 0;
    case N_SUB:
        if (type_size(n->type) == 8 && n->b->kind == N_NUM
            && const_addr(n->a, sym, off)) {
            *off -= n->b->num;
            return 1;
        }
    }
    return 0;
}

/* The address of n as a pointer of type `type`. */
static Node *new_addr(Node *n, Type *type, Token *t)
{
    Node *r;
    Sym *s;
    long off;

    if (const_lval(n, &s, &off) && !s)
        return new_num(off, type, t);
    r = new_node(N_ADDR, type, t);
    r->a = n;
    return r;
}

Node *decay(Node *n)
{
    Node *r;

    if (n->kind == N_VAR && n->sym->constant)
        return known_value(n);
    if (n->type->kind == T_ARRAY) {
        /* the array of a value that was given an object for it */
        if (n->kind == N_COMMA && is_lvalue(n->b))
            return new_comma(n->a, decay(n->b));
        if (!is_lvalue(n))
            error_at(n->tok, "use of an array that is not an lvalue");
        return new_addr(n, ptr_to(n->type->base), n->tok);
    }
    if (n->type->kind == T_FUNC)
        return new_addr(n, ptr_to(n->type), n->tok);
    if (is_record(n->type) && !is_complete(n->type)) {
        error_at(n->tok, "use of incomplete type '%s'", type_name(n->type));
        note_hidden(n->type, n->tok);
        return bad(n->tok);
    }
    if (n->type->quals) {
        r = xalloc(sizeof *r);
        *r = *n;
        r->type = unqual(n->type);
        return r;
    }
    return n;
}

static Node *force_cast(Node *n, Type *type, Token *t)
{
    Node *r;

    if (type->kind != T_VOID && (is_wide(type) || is_wide(n->type)))
        return wide_cast(n, type, t);
    r = new_node(N_CAST, type, t);
    r->a = n;
    return r;
}

/* Any value but 0 becomes 1. */
static Node *to_bool(Node *n, Token *t)
{
    Sym *s;
    long off;

    if (n->type->kind == T_BOOL)
        return n;
    if (n->kind == N_NUM)
        return new_num(n->num, ty_bool, t);
    if (n->kind == N_FNUM)
        return new_num(n->fnum != 0, ty_bool, t);
    if (n->type->kind == T_PTR && const_addr(n, &s, &off) && s)
        return new_num(1L, ty_bool, t);
    if (n->kind != N_NOT && !(n->kind >= N_LT && n->kind <= N_NE)
        && n->kind != N_ANDAND && n->kind != N_OROR)
        n = new_binary(N_NE, n, new_num(0L, ty_int, t), t);
    return force_cast(n, ty_bool, t);
}

/* Convert the value n; never fails, constraints are checked by callers. */
Node *new_cast(Node *n, Type *type, Token *t)
{
    Node *r;
    long double f;

    type = unqual(type);
    if (type->kind == T_VOID)
        return force_cast(n, type, t);
    if (type->kind == T_BOOL)
        return to_bool(n, t);
    if (is_wide(type) || is_wide(n->type))
        return unqual(n->type)->kind == type->kind ? n
            : wide_cast(n, type, t);
    if (n->kind == N_NUM) {
        if (!is_floating(type))
            r = new_num(n->num, type, t);
        else if (n->type->kind == T_ULONG)
            r = new_fnum((long double)(unsigned long)n->num, type, t);
        else
            r = new_fnum((long double)n->num, type, t);
        r->overflow = n->overflow;
        return r;
    }
    if (n->kind == N_FNUM) {
        f = n->fnum;
        if (is_floating(type)) {
            r = new_fnum(f, type, t);
            r->overflow = n->overflow;
            return r;
        }
        if (f > -9223372036854775809.0L && f < 9223372036854775808.0L)
            return new_num((long)f, type, t);
        if (type->kind == T_ULONG && f > 0 && f < 18446744073709551616.0L)
            return new_num((long)(unsigned long)f, type, t);
    }
    if (type == n->type)
        return n;
    if (type->kind == n->type->kind && type->kind <= T_PTR) {
        r = xalloc(sizeof *r);
        *r = *n;
        r->type = type;
        return r;
    }
    if (is_record(type))
        return n;
    return force_cast(n, type, t);
}

/* n as a condition: whether a wide integer is 0 has to be computed. */
/* The address of an array or a function is never 0.  A string literal is let
 * through: it is a message in assert(n > 0 && "why"). */
static int check_address(const Node *n, const Token *t, const char *result)
{
    if (n->kind != N_ADDR || unevaluated)
        return 0;
    if (n->a->type->kind == T_FUNC)
        error_at(t, "this is %s: it is the address of a function, which is "
                 "called by '()' after its name", result);
    else if (n->a->type->kind == T_ARRAY
             && !(n->a->kind == N_VAR && n->a->sym->is_string))
        error_at(t, "this is %s: it is the address of an array, which is "
                 "always there", result);
    else
        return 0;
    return 1;
}

Node *truth(Node *n, Token *t)
{
    check_address(n, n->tok, "always true");
    return is_wide(n->type) ? to_bool(n, t) : n;
}

static Node *promote(Node *n)
{
    n = decay(n);
    if (n->kind == N_MEMBER && n->mem->is_bits && n->mem->bit_width <= 32)
        return new_cast(n, n->mem->bit_width == 32 && is_unsigned(n->type)
                        ? ty_uint : ty_int, n->tok);
    if (is_integer(n->type))
        return new_cast(n, promoted(n->type), n->tok);
    return n;
}

static Type *usual_type(Type *a, Type *b)
{
    int k;

    /* after promotion the rank order is the enumeration order */
    k = a->kind > b->kind ? a->kind : b->kind;
    return ty_basic[k];
}

/* `double half = 1 / 2;` is 0, and `sum / count` has lost its fraction before
 * it becomes a floating number: an integer division whose result is
 * converted without a cast has rarely been meant as one. */
static void check_division(const Node *n, Type *to)
{
    if (!is_floating(to) || !is_integer(n->type) || unevaluated)
        return;
    /* the token tells a written division from that of p - q */
    if ((n->kind == N_DIV && n->tok->id == P_SLASH)
        || (n->kind == N_NUM && n->inexact))
        error_at(n->tok, "this divides integers, so there is no fraction in "
                 "what becomes a '%s': write '(%s)' before an operand, or "
                 "before the division if that is meant", type_name(to),
                 type_name(to));
}

static void check_widening(const Node *n, Type *to);

static void usual_conv(Node **a, Node **b)
{
    Type *t;

    *a = promote(*a);
    *b = promote(*b);
    t = usual_type((*a)->type, (*b)->type);
    check_division(*a, t);
    check_division(*b, t);
    check_widening(*a, t);
    check_widening(*b, t);
    *a = new_cast(*a, t, (*a)->tok);
    *b = new_cast(*b, t, (*b)->tok);
}

/* ---- folding ---- */

int may_wrap;

static Node *fold_int(int kind, Node *a, Node *b, Type *type, Token *t)
{
    unsigned long x, y;
    long p, q, r;
    int uns, over;
    Node *n;

    p = a->num;
    q = b->num;
    x = (unsigned long)p;
    y = (unsigned long)q;
    r = 0;
    uns = is_unsigned(a->type);
    over = 0;
    switch (kind) {
    case N_ADD:
        r = (long)(x + y);
        over = ((p ^ r) & (q ^ r)) < 0;
        break;
    case N_SUB:
        r = (long)(x - y);
        over = ((p ^ q) & (p ^ r)) < 0;
        break;
    case N_MUL:
        r = (long)(x * y);
        over = !uns && p != 0
            && ((p == -1 && q == r && q < 0) || (p != -1 && r / p != q));
        break;
    case N_DIV:
    case N_MOD:
        if (uns)
            r = (long)(kind == N_DIV ? x / y : x % y);
        else if (q == -1) {
            r = kind == N_DIV ? (long)-x : 0;
            over = p < 0 && wrap(r, type) == p;
        } else
            r = kind == N_DIV ? p / q : p % q;
        break;
    case N_SHL:
    case N_SHR:
        if (kind == N_SHL)
            r = (long)(x << q);
        else
            r = uns ? (long)(x >> q) : p >> q;
        break;
    case N_AND: r = p & q; break;
    case N_OR: r = p | q; break;
    case N_XOR: r = p ^ q; break;
    case N_LT: r = uns ? x < y : p < q; break;
    case N_LE: r = uns ? x <= y : p <= q; break;
    case N_EQ: r = p == q; break;
    case N_NE: r = p != q; break;
    }
    n = new_num(r, type, t);
    if (kind <= N_SUB && !uns)
        n->overflow = over || (kind != N_DIV && kind != N_MOD
                               && n->num != r);
    if (uns)
        n->overflow = 0;
    if (n->overflow && !unevaluated && !may_wrap) {
        error_at(t, "the result does not fit into '%s': write %s before an "
                 "operand if it is to wrap around", type_name(type),
                 type_size(type) == 8 ? "'(unsigned long)'"
                 : "'(long)' before an operand, or '(unsigned)'");
        n->overflow = 0;
    }
    n->overflow |= a->overflow | b->overflow;
    n->inexact = kind == N_DIV && (uns ? x % y != 0 : q != -1 && p % q != 0);
    return n;
}

static Node *fold_float(int kind, Node *a, Node *b, Type *type, Token *t)
{
    long double x, y;
    volatile double p, q, r;

    x = a->fnum;
    y = b->fnum;
    switch (kind) {
    case N_LT: return new_num(x < y, type, t);
    case N_LE: return new_num(x <= y, type, t);
    case N_EQ: return new_num(x == y, type, t);
    case N_NE: return new_num(x != y, type, t);
    }
    if (type->kind == T_LDOUBLE) {
        switch (kind) {
        case N_ADD: return new_fnum(x + y, type, t);
        case N_SUB: return new_fnum(x - y, type, t);
        case N_MUL: return new_fnum(x * y, type, t);
        }
        return new_fnum(x / y, type, t);
    }
    /* compute in double to avoid rounding twice */
    p = (double)x;
    q = (double)y;
    switch (kind) {
    case N_ADD: r = p + q; break;
    case N_SUB: r = p - q; break;
    case N_MUL: r = p * q; break;
    default: r = p / q; break;
    }
    return new_fnum((long double)r, type, t);
}

static Node *make_binary(int kind, Node *a, Node *b, Type *type, Token *t)
{
    Node *n;

    if (is_wide(a->type))
        return wide_binary(kind, a, b, t);
    if (a->kind == N_NUM && b->kind == N_NUM)
        return fold_int(kind, a, b, type, t);
    if (a->kind == N_FNUM && b->kind == N_FNUM)
        return fold_float(kind, a, b, type, t);
    n = new_node(kind, type, t);
    n->a = a;
    n->b = b;
    return n;
}

/* ---- operators ---- */

static const char *op_text(const Token *t)
{
    return t->name->s;
}

/* A slice of bytes, or a pointer to them? */
static int of_text(const Type *t)
{
    t = is_slice(t) ? t->rec->slice : t->kind == T_PTR ? t->base : ty_void;
    return t->kind == T_UCHAR;
}

static Node *bad_operands(Node *a, Node *b, Token *t)
{
    error_at(t, "invalid operands to '%s' ('%s' and '%s')", op_text(t),
             type_name(a->type), type_name(b->type));
    if (*op_text(t) == '+' && of_text(a->type) && of_text(b->type))
        note_at(t, "text is not joined by a '+': two literals side by side "
                "are one, and text of any length can be added to a 'Text'");
    return bad(t);
}

/* ptr + i, or ptr - i when negate is set */
static Node *ptr_add(Node *p, Node *i, int negate, Token *t)
{
    long size;
    Node *n;

    if (p->type->base->kind == T_FUNC || !is_complete(p->type->base)) {
        error_at(t, "arithmetic on a pointer to '%s'",
                 type_name(p->type->base));
        return bad(t);
    }
    size = type_size(p->type->base);
    i = new_cast(promote(i), ty_long, t);
    i = make_binary(N_MUL, i, new_num(size, ty_long, t), ty_long, t);
    if (negate && i->kind == N_NUM) {
        i = new_num((long)-(unsigned long)i->num, ty_long, t);
        negate = 0;
    }
    i->overflow = 0;
    if (!negate && i->kind == N_NUM && p->kind == N_ADD
        && p->b->kind == N_NUM) {
        i = new_num(i->num + p->b->num, ty_long, t);
        n = new_node(N_ADD, p->type, t);
        n->a = p->a;
        n->b = i;
        return n;
    }
    n = make_binary(negate ? N_SUB : N_ADD, p, i, p->type, t);
    n->overflow = 0;
    return n;
}

static Type *merge_quals(Type *a, Type *b)
{
    return qualified(a, b->quals);
}

/* Convert two pointers (or a pointer and null) to a common type.  Returns
 * NULL if the types do not go together. */
static Type *common_ptr(Node *a, Node *b, int merge)
{
    Type *p, *q;

    if (a->type->kind == T_PTR && is_null(b))
        return a->type;
    if (b->type->kind == T_PTR && is_null(a))
        return b->type;
    if (a->type->kind != T_PTR || b->type->kind != T_PTR)
        return NULL;
    p = a->type->base;
    q = b->type->base;
    if (p->kind != q->kind && (p->kind == T_VOID || q->kind == T_VOID)) {
        if (p->kind == T_FUNC || q->kind == T_FUNC)
            return NULL;
        return ptr_to(p->kind == T_VOID ? merge_quals(p, q)
                      : merge_quals(q, p));
    }
    if (!compatible(unqual(p), unqual(q)))
        return NULL;
    if (!merge)
        return a->type;
    return ptr_to(merge_quals(qualified(composite(unqual(p), unqual(q)),
                                        p->quals), q));
}

/* n, or an object that has its value, set by *pre before. */
static Node *only_once(Node *n, Node **pre, Token *t)
{
    Sym *s;
    Node *set;

    if (n->kind == N_NUM)
        return n;
    s = new_temp(n->type);
    set = new_store(new_var(s, t), n, t);
    *pre = *pre ? new_comma(*pre, set) : set;
    return new_var(s, t);
}

/* Compare integers by their values.  C converts a negative number to a large
 * one if the other operand is unsigned. */
static Node *compare(int kind, Node *a, Node *b, Token *t)
{
    Node *s, *u, *pre, *n, *zero;
    Type *ty;
    int left;

    a = promote(a);
    b = promote(b);
    left = !is_unsigned(a->type);     /* the one with a sign is a */
    s = left ? a : b;
    u = left ? b : a;
    if (left == !is_unsigned(b->type)
        || type_size(s->type) > type_size(u->type)
        || (s->kind == N_NUM && s->num >= 0)
        || (is_wide_const(s) && s->c->num >= 0)) {
        usual_conv(&a, &b);
        return make_binary(kind, a, b, ty_int, t);
    }
    if (type_size(u->type) < 8 || (u->kind == N_NUM && u->num >= 0)) {
        a = new_cast(a, ty_long, t);
        b = new_cast(b, ty_long, t);
        return make_binary(kind, a, b, ty_int, t);
    }
    pre = NULL;
    a = only_once(a, &pre, t);
    b = only_once(b, &pre, t);
    s = left ? a : b;
    ty = is_wide(u->type) ? ty_basic[T_U128] : ty_ulong;
    zero = new_cast(new_num(0L, ty_int, t), s->type, t);
    n = make_binary(kind, new_cast(a, ty, t), new_cast(b, ty, t), ty_int, t);
    if (kind == N_NE || (left && kind != N_EQ))
        n = new_binary(N_OROR, make_binary(N_LT, s, zero, ty_int, t), n, t);
    else
        n = new_binary(N_ANDAND, make_binary(N_LE, zero, s, ty_int, t), n, t);
    return pre ? new_comma(pre, n) : n;
}

static int is_literal_text(const Node *n)
{
    return n->kind == N_ADDR && n->tok->kind == TK_STR;
}

static Node *binary_of(int kind, Node *a, Node *b, Token *t)
{
    Type *ty;
    long size;
    int ap, bp;

    a = decay(a);
    b = decay(b);
    if (is_vector(a->type) || is_vector(b->type))
        return vector_binary(kind, a, b, t);
    ap = a->type->kind == T_PTR;
    bp = b->type->kind == T_PTR;
    switch (kind) {
    case N_ANDAND:
    case N_OROR:
        if (!is_scalar(a->type) || !is_scalar(b->type))
            return bad_operands(a, b, t);
        a = truth(a, t);
        b = truth(b, t);
        if (is_const(a)) {
            int v;

            v = a->kind == N_NUM ? a->num != 0 : a->fnum != 0;
            if (v == (kind == N_OROR))
                return new_num(v, ty_int, t);
            if (is_const(b))
                return new_num(b->kind == N_NUM ? b->num != 0
                               : b->fnum != 0, ty_int, t);
        }
        break;
    case N_ADD:
        if (ap && is_integer(b->type))
            return ptr_add(a, b, 0, t);
        if (bp && is_integer(a->type)) {
            Sym *s;

            if (a->kind == N_NUM || !cur_func || unevaluated)
                return ptr_add(b, a, 0, t);
            /* the integer is on the left, and is evaluated first */
            a = promote(a);
            s = new_temp(a->type);
            return new_comma(new_store(new_var(s, t), a, t),
                             ptr_add(b, new_var(s, t), 0, t));
        }
        goto arith;
    case N_SUB:
        if (ap && is_integer(b->type))
            return ptr_add(a, b, 1, t);
        if (ap && bp) {
            if (!compatible(unqual(a->type->base), unqual(b->type->base)))
                return bad_operands(a, b, t);
            if (is_literal_text(a) || is_literal_text(b))
                error_at(t, "'-' with a literal is no distance, as the "
                         "literal is another object wherever it is written: "
                         "give the text a name");
            size = type_size(a->type->base);
            if (!is_complete(a->type->base) || size == 0
                || a->type->base->kind == T_FUNC) {
                error_at(t, "arithmetic on a pointer to '%s'",
                         type_name(a->type->base));
                return bad(t);
            }
            a = make_binary(N_SUB, a, b, ty_long, t);
            return size == 1 ? a
                : make_binary(N_DIV, a, new_num(size, ty_long, t),
                              ty_long, t);
        }
        goto arith;
    case N_MUL:
    case N_DIV:
    arith:
        if (!is_arith(a->type) || !is_arith(b->type))
            return bad_operands(a, b, t);
        usual_conv(&a, &b);
        if (kind == N_DIV && b->kind == N_NUM && b->num == 0) {
            error_at(t, "division by zero");
            return bad(t);
        }
        return make_binary(kind, a, b, a->type, t);
    case N_MOD:
    case N_AND:
    case N_OR:
    case N_XOR:
        if (!is_integer(a->type) || !is_integer(b->type))
            return bad_operands(a, b, t);
        usual_conv(&a, &b);
        if (kind == N_MOD && b->kind == N_NUM && b->num == 0) {
            error_at(t, "division by zero");
            return bad(t);
        }
        return make_binary(kind, a, b, a->type, t);
    case N_SHL:
    case N_SHR:
        if (!is_integer(a->type) || !is_integer(b->type))
            return bad_operands(a, b, t);
        a = promote(a);
        b = promote(b);
        if (is_wide(b->type))
            b = new_cast(b, ty_ulong, t);
        size = type_size(a->type) * 8;
        if (b->kind == N_NUM && (b->num < 0 || b->num >= size)) {
            error_at(t, "'%s' has %ld bits and cannot be shifted by %ld",
                     type_name(a->type), size, b->num);
            return bad(t);
        }
        return make_binary(kind, a, b, a->type, t);
    case N_LT:
    case N_LE:
    case N_EQ:
    case N_NE:
        if (is_integer(a->type) && is_integer(b->type))
            return compare(kind, a, b, t);
        if (is_arith(a->type) && is_arith(b->type)) {
            usual_conv(&a, &b);
            return make_binary(kind, a, b, ty_int, t);
        }
        if ((is_slice(a->type) || is_slice(b->type)) && of_text(a->type)
            && of_text(b->type)) {
            error_at(t, "'%s' does not compare text: use '%s'", op_text(t),
                     kind == N_EQ || kind == N_NE ? "slice_equal"
                     : "slice_compare");
            return bad(t);
        }
        if ((kind == N_EQ || kind == N_NE) && (is_null(a) || is_null(b)))
            check_address(is_null(a) ? b : a, t, kind == N_EQ
                          ? "never true" : "always true");
        if (is_literal_text(a) || is_literal_text(b))
            error_at(t, "'%s' compares addresses, not text: use 'strcmp'",
                     op_text(t));
        if (kind == N_LT || kind == N_LE)
            ty = ap && bp && a->type->base->kind != T_FUNC
                && compatible(unqual(a->type->base), unqual(b->type->base))
                ? a->type : NULL;
        else
            ty = common_ptr(a, b, 0);
        if (!ty)
            return bad_operands(a, b, t);
        a = new_cast(a, ty, t);
        b = new_cast(b, ty, t);
        break;
    }
    return make_binary(kind, a, b, ty_int, t);
}

/* a | b, a & b and a ^ b of one enumeration are of it too, so that its
 * constants can be flags. */
Node *new_binary(int kind, Node *a, Node *b, Token *t)
{
    Enum *e;
    Node *n;

    e = kind == N_AND || kind == N_OR || kind == N_XOR ? enum_of(a->type)
        : NULL;
    if (e && b->type->en != e)
        e = NULL;
    n = binary_of(kind, a, b, t);
    return e && n->type->kind == T_INT ? new_cast(n, e->type, t) : n;
}

/* Report a constant that an object of type `to` cannot hold.  A negative one
 * can stand for the bits of an unsigned number. */
static void check_fit(const Node *n, Type *to, Token *t)
{
    int bits, large;

    if (is_wide_const(n) && !wide_fits(n, to))
        error_at(t, "this number does not fit into '%s': write a cast if its "
                 "low bits are meant", type_name(to));
    if (n->kind != N_NUM || !is_integer(n->type) || to->kind == T_BOOL
        || is_wide(to))
        return;
    large = is_unsigned(n->type) && n->num < 0;       /* 2^63 or more */
    bits = (int)type_size(to) * 8;
    if (n->num < 0 && !large && is_unsigned(to)
        && n->num >= -1L - (long)(~0UL >> (65 - bits)))
        return;
    if (wrap(n->num, to) == n->num && (!large || is_unsigned(to)))
        return;
    if (large)
        error_at(t, "%lu does not fit into '%s': write a cast if its low "
                 "bits are meant", (unsigned long)n->num, type_name(to));
    else
        error_at(t, "%ld does not fit into '%s': write a cast if its low "
                 "bits are meant", n->num, type_name(to));
}

/* ---- conversions that lose a part of the value ---- */

typedef struct Range {
    long lo, hi;
} Range;

/* The values of the integer type t, if it has less than 64 bits; a bit-field
 * of `width` bits if that is not 0. */
static int type_range(const Type *t, int width, Range *r)
{
    int bits;

    if (!is_integer(t) || is_wide(t))
        return 0;
    bits = width ? width : (int)type_size(t) * 8;
    if (t->kind == T_BOOL)
        bits = 1;
    if (bits >= 64)
        return 0;
    r->lo = is_unsigned(t) ? 0 : -(1L << (bits - 1));
    r->hi = is_unsigned(t) ? (1L << bits) - 1 : (1L << (bits - 1)) - 1;
    return 1;
}

static int within(const Range *r, const Range *all)
{
    return r->lo >= all->lo && r->hi <= all->hi;
}

/* a op b for + - *, unless that is too large for a long */
static int range_op(int kind, long a, long b, long *v)
{
    unsigned long ua, ub;

    if (kind == N_SUB) {
        if (b == -b && b)
            return 0;
        b = -b;
    }
    if (kind != N_MUL) {
        if ((b > 0 && a > 0x7fffffffffffffffL - b)
            || (b < 0 && a < -0x7fffffffffffffffL - 1 - b))
            return 0;
        *v = a + b;
        return 1;
    }
    ua = a < 0 ? 0UL - (unsigned long)a : (unsigned long)a;
    ub = b < 0 ? 0UL - (unsigned long)b : (unsigned long)b;
    if (ua && ub > 0x7fffffffffffffffUL / ua)
        return 0;
    *v = a * b;
    return 1;
}

/* All bits 1 up to the highest one of v, which is not negative. */
static long bits_below(long v)
{
    long m;

    for (m = 0; m < v; m = 2 * m + 1)
        ;
    return m;
}

/* The values that the integer n can have: 1 if they are known to be fewer
 * than those of 64 bits. */
static int range_of(const Node *n, Range *r)
{
    Range a, b, all;
    Type *t;
    int ka, kb, k, has_all;
    long v[4], m;

    t = unqual(n->type);
    if (!is_integer(t) || is_wide(t))
        return 0;
    has_all = type_range(t, 0, &all);
    ka = kb = 0;
    switch (n->kind) {
    case N_NUM:
        if (is_unsigned(t) && n->num < 0)
            return 0;
        r->lo = r->hi = n->num;
        return 1;
    case N_LT: case N_LE: case N_EQ: case N_NE: case N_NOT: case N_ANDAND:
    case N_OROR:
        r->lo = 0;
        r->hi = 1;
        return 1;
    case N_MEMBER:
        if (n->mem->is_bits && type_range(t, n->mem->bit_width, r))
            return 1;
        break;
    case N_CAST:
        if (range_of(n->a, r) && (!has_all || within(r, &all)))
            return 1;
        break;
    case N_COMMA:
        return range_of(n->b, r);
    case N_COND:
        if (range_of(n->b, &a) && range_of(n->c, &b)) {
            r->lo = a.lo < b.lo ? a.lo : b.lo;
            r->hi = a.hi > b.hi ? a.hi : b.hi;
            return 1;
        }
        break;
    case N_NEG: case N_BITNOT:
        if (range_of(n->a, &a) && a.lo > -0x7fffffffffffffffL) {
            r->lo = n->kind == N_NEG ? -a.hi : ~a.hi;
            r->hi = n->kind == N_NEG ? -a.lo : ~a.lo;
            if (!has_all || within(r, &all))
                return 1;
        }
        break;
    case N_AND: case N_OR: case N_XOR: case N_SHL: case N_SHR: case N_ADD:
    case N_SUB: case N_MUL: case N_DIV: case N_MOD:
        ka = range_of(n->a, &a);
        kb = range_of(n->b, &b);
        break;
    }
    switch (n->kind) {
    case N_AND:
        /* no more than an operand that is not negative */
        if ((ka && a.lo >= 0) || (kb && b.lo >= 0)) {
            r->lo = 0;
            r->hi = !(kb && b.lo >= 0) || (ka && a.lo >= 0 && a.hi < b.hi)
                ? a.hi : b.hi;
            return 1;
        }
        break;
    case N_OR: case N_XOR:
        if (ka && kb) {
            m = a.hi > b.hi ? a.hi : b.hi;
            if (-1 - a.lo > m)
                m = -1 - a.lo;
            if (-1 - b.lo > m)
                m = -1 - b.lo;
            m = bits_below(m);
            r->lo = a.lo < 0 || b.lo < 0 ? -1 - m : 0;
            r->hi = m;
            return 1;
        }
        break;
    case N_SHR:
        if (ka) {
            k = kb && b.lo == b.hi && b.lo >= 0 && b.lo < 64 ? (int)b.lo : -1;
            r->lo = a.lo >= 0 ? 0 : a.lo;
            r->hi = a.hi < 0 ? 0 : a.hi;
            if (k >= 0) {
                r->lo = a.lo < 0 ? -((-1 - a.lo) >> k) - 1 : a.lo >> k;
                r->hi = a.hi < 0 ? -((-1 - a.hi) >> k) - 1 : a.hi >> k;
            }
            return 1;
        }
        break;
    case N_SHL:
        if (ka && kb && b.lo == b.hi && b.lo >= 0 && b.lo < 63
            && range_op(N_MUL, a.lo, 1L << b.lo, &r->lo)
            && range_op(N_MUL, a.hi, 1L << b.lo, &r->hi)
            && (!has_all || within(r, &all)))
            return 1;
        break;
    case N_ADD: case N_SUB: case N_MUL:
        if (!ka || !kb)
            break;
        if (n->kind == N_SUB) {
            m = b.lo;
            b.lo = b.hi;
            b.hi = m;
        }
        if (!range_op(n->kind, a.lo, b.lo, &v[0])
            || !range_op(n->kind, a.hi, b.hi, &v[1])
            || !range_op(n->kind, a.lo, b.hi, &v[2])
            || !range_op(n->kind, a.hi, b.lo, &v[3]))
            break;
        r->lo = r->hi = v[0];
        for (k = 1; k < (n->kind == N_MUL ? 4 : 2); k++) {
            if (v[k] < r->lo)
                r->lo = v[k];
            if (v[k] > r->hi)
                r->hi = v[k];
        }
        if (!has_all || within(r, &all))
            return 1;
        break;
    case N_DIV:
        /* no further from 0 than what is divided */
        if (ka && a.lo > -0x7fffffffffffffffL) {
            m = -a.lo > a.hi ? -a.lo : a.hi;
            r->lo = a.lo >= 0 && (is_unsigned(t) || (kb && b.lo >= 0))
                ? 0 : -m;
            r->hi = m;
            if (a.lo >= 0 && kb && b.lo > 0)
                r->hi = a.hi / b.lo;
            if (!has_all || within(r, &all))
                return 1;
        }
        break;
    case N_MOD:
        /* nearer to 0 than both, with the sign of what is divided */
        m = -1;
        if (kb && b.lo > -0x7fffffffffffffffL)
            m = (-b.lo > b.hi ? -b.lo : b.hi) - 1;
        if (ka && a.lo > -0x7fffffffffffffffL
            && (m < 0 || (-a.lo > a.hi ? -a.lo : a.hi) < m))
            m = -a.lo > a.hi ? -a.lo : a.hi;
        if (m >= 0) {
            r->lo = (ka && a.lo >= 0) || is_unsigned(t) ? 0 : -m;
            r->hi = ka && a.hi <= 0 && !is_unsigned(t) ? 0 : m;
            return 1;
        }
        break;
    }
    if (has_all)
        *r = all;
    return has_all;
}

/* `unsigned long bit = 1 << n;` and `unsigned long v = byte << 24;` shift
 * in 32 bits, and what does not fit there is lost, or becomes a sign, before
 * the result is made wider.  That is reported where the left operand is
 * known to be smaller than its type, so that the shift is what makes it too
 * large; a product, and a shift of what may be any int, is too often of
 * small numbers. */
static void check_widening(const Node *n, Type *to)
{
    Range a, b, all, r;
    long most;

    if (unevaluated || !is_integer(to) || type_size(to) != 8
        || !is_integer(n->type) || type_size(n->type) > 4)
        return;
    if (n->kind == N_OR || n->kind == N_XOR || n->kind == N_ADD) {
        check_widening(n->a, to);     /* b0 | b1 << 8 | b2 << 16 | b3 << 24 */
        check_widening(n->b, to);
        return;
    }
    if (n->kind != N_SHL || !type_range(unqual(n->type), 0, &all)
        || !range_of(n->a, &a) || within(&all, &a))
        return;
    most = 62;                        /* a count that may be anything */
    if (range_of(n->b, &b) && b.lo >= 0 && b.hi < 32)
        most = b.hi;
    if (range_op(N_MUL, a.lo, 1L << most, &r.lo)
        && range_op(N_MUL, a.hi, 1L << most, &r.hi) && within(&r, &all))
        return;
    error_at(n->tok, "this '<<' is done in 32 bits, where its result may "
             "not fit, and is made wider only then: write '(%s)' before the "
             "left operand", type_name(to));
}

/* Can the integer n be stored in `bits` bits without losing any?  Returns
 * NULL if so, and the part of n that says otherwise if not.  A value that is
 * known to be small enough can; so can arithmetic on such values, as its
 * low bits are those of the same arithmetic in fewer bits. */
static const Node *too_wide(const Node *n, int bits)
{
    Range r;
    const Node *p;
    Type *t;

    t = unqual(n->type);
    if (is_wide(t))
        return is_wide_const(n) ? NULL : n;
    if (!is_integer(t))
        return n;
    if (range_of(n, &r) && r.lo >= -(1L << (bits - 1))
        && r.hi <= (long)(~0UL >> (64 - bits)))
        return NULL;
    switch (n->kind) {
    case N_ADD: case N_SUB: case N_MUL: case N_AND: case N_OR: case N_XOR:
        if (!is_integer(n->a->type) || !is_integer(n->b->type))
            break;                    /* a distance between two pointers */
        p = too_wide(n->a, bits);
        return p ? p : too_wide(n->b, bits);
    case N_SHL: case N_NEG: case N_BITNOT:
        return too_wide(n->a, bits);
    case N_COND:
        p = too_wide(n->b, bits);
        return p ? p : too_wide(n->c, bits);
    case N_COMMA:
        return too_wide(n->b, bits);
    case N_CAST:
        /* the low bits are still those of what was converted */
        if (is_integer(n->a->type) && !is_wide(n->a->type)
            && type_size(t) * 8 >= bits)
            return too_wide(n->a, bits);
        break;
    }
    return n;
}

/* The same for a double that becomes a float: values that are floats, and
 * arithmetic on them, which has the double only because a constant is one. */
static const Node *too_precise(const Node *n)
{
    const Node *p;

    if (n->kind == N_FNUM || unqual(n->type)->kind != T_DOUBLE)
        return NULL;
    switch (n->kind) {
    case N_ADD: case N_SUB: case N_MUL: case N_DIV:
        p = too_precise(n->a);
        return p ? p : too_precise(n->b);
    case N_NEG:
        return too_precise(n->a);
    case N_COND:
        p = too_precise(n->b);
        return p ? p : too_precise(n->c);
    case N_COMMA:
        return too_precise(n->b);
    case N_CAST:
        return is_arith(n->a->type) ? too_precise(n->a) : n;
    }
    return n;
}

/* Is n a value of the enumeration e?  Its constants and objects are, and
 * sums of these and numbers; a number alone has to be 0 or the value of a
 * constant.  Returns the part of n that says otherwise, or NULL. */
static const Node *not_of(const Node *n, const Enum *e, int alone)
{
    const Node *p;
    EnumConst *c;

    if (n->type->en == e)
        return NULL;
    switch (n->kind) {
    /* promoted, these have the type int */
    case N_VAR:
        if (n->sym->type->en == e)
            return NULL;
        break;
    case N_MEMBER:
        if (n->mem->type->en == e)
            return NULL;
        break;
    case N_DEREF:
        if (n->a->type->kind == T_PTR && n->a->type->base->en == e)
            return NULL;
        break;
    case N_CALL:
        if (n->a->type->kind == T_PTR && n->a->type->base->kind == T_FUNC
            && n->a->type->base->base->en == e)
            return NULL;
        break;
    case N_NUM:
        if (!alone || n->num == 0)
            return NULL;
        for (c = e->consts; c; c = c->next)
            if (c->sym->value == n->num)
                return NULL;
        break;
    case N_ADD: case N_SUB:
        if (!is_integer(n->a->type) || !is_integer(n->b->type))
            break;
        p = not_of(n->a, e, 0);
        return p ? p : not_of(n->b, e, 0);
    case N_COND:
        p = not_of(n->b, e, alone);
        return p ? p : not_of(n->c, e, alone);
    case N_COMMA:
        return not_of(n->b, e, alone);
    case N_CAST:
        if (is_integer(n->a->type) && n->type->kind == T_INT)
            return not_of(n->a, e, alone);
        break;
    }
    return n;
}

/* Returns whether it reported n. */
static int check_enum(const Node *n, Type *to, Token *t)
{
    const Node *p;

    p = is_integer(n->type) ? not_of(n, to->en, 1) : NULL;
    if (!p)
        return 0;
    if (p->kind == N_NUM)
        error_at(p->tok ? p->tok : t, "%ld is not a value of '%s': write a "
                 "cast if that is meant", p->num, type_name(unqual(to)));
    else
        error_at(p->tok ? p->tok : t, "'%s' is not always a value of '%s': "
                 "write a cast if that is meant", type_name(unqual(p->type)),
                 type_name(unqual(to)));
    return 1;
}

/* Report a conversion of n to the arithmetic type `to`, done without a
 * cast, that can lose a part of the value. */
static void check_lossy(const Node *n, Type *to, Token *t)
{
    const Node *p;
    Type *from;
    int bits;

    from = unqual(n->type);
    to = unqual(to);
    check_division(n, to);
    check_widening(n, to);
    if (to->kind == T_BOOL || from->kind == T_LDOUBLE
        || to->kind == T_LDOUBLE || n->kind == N_NUM || is_wide_const(n))
        return;
    p = NULL;
    if (is_integer(to) && is_floating(from)) {
        if (n->kind == N_FNUM && n->fnum == (long double)(long)n->fnum)
            return;
        error_at(t, "a floating number loses its fraction as '%s': write a "
                 "cast if that is meant", type_name(to));
        return;
    }
    if (is_integer(to) && !is_wide(to)) {
        bits = (int)type_size(to) * 8;
        if (bits < 64 || is_wide(from))
            p = too_wide(n, bits);
    } else if (to->kind == T_FLOAT && from->kind == T_DOUBLE) {
        p = too_precise(n);
    }
    if (p)
        error_at(p->tok ? p->tok : t, "'%s' does not always fit into '%s': "
                 "write a cast if that is meant", type_name(unqual(p->type)),
                 type_name(to));
}

/* Do p and q, which two pointers point to, differ only in qualifiers that
 * p has more of, further in?  That is safe if all of p before them is const:
 * a 'char **' can become a 'const char *const *'. */
static int more_quals(Type *p, Type *q)
{
    int all_const;

    all_const = (p->quals & Q_CONST) != 0;
    while (p->kind == T_PTR && q->kind == T_PTR) {
        p = p->base;
        q = q->base;
        if ((q->quals & ~p->quals) || (q->quals != p->quals && !all_const))
            return 0;
        all_const &= (p->quals & Q_CONST) != 0;
        if (compatible(unqual(p), unqual(q)))
            return 1;
    }
    return 0;
}

/* The same type, whatever is const in it? */
static int nearly_same(Type *a, Type *b)
{
    while (a->kind == T_PTR && b->kind == T_PTR) {
        a = a->base;
        b = b->base;
    }
    return compatible(unqual(a), unqual(b));
}

/* `char` where `char *` is needed, or the other way around: a `*` or a `&` too
 * few or too many, in the expression or where its variable is declared.
 * 1 if the value has a `*` too many, 2 if it has one too few, or 0. */
static int differs_by_star(Type *from, Type *to)
{
    if (from->kind == T_PTR
        && (nearly_same(from->base, to)
            || (from->base->kind == T_VOID && is_arith(to))))
        return 1;
    return to->kind == T_PTR
        && (nearly_same(to->base, from)
            || (to->base->kind == T_VOID && is_arith(from))) ? 2 : 0;
}

/* The variable that n is, or that it is reached from with `*`, `&` and
 * `[]`. */
static Sym *variable_of(const Node *n)
{
    for (;;)
        switch (n->kind) {
        case N_VAR:
            return n->sym->kind == S_VAR ? n->sym : NULL;
        case N_DEREF: case N_ADDR: case N_ADD:
            n = n->a;
            break;
        default:
            return NULL;
        }
}

/* The variable that n is reached from has a `*` too many (1) or too few (2),
 * here or where it is declared: said once.  Has it been? */
static int blamed(const Node *n, int way)
{
    Sym *v;
    Param *p;

    v = variable_of(n);
    if (v && v->starred == way) {
        poison_part();
        return 1;
    }
    if (!v || v->starred || is_poisoned())
        return 0;
    v->starred = way;
    /* a parameter that does not fit in its own function is not blamed on
     * those that call it, who see it the other way */
    if (v->is_param && cur_func)
        for (p = cur_func->sym->type->params; p; p = p->next)
            if (p->name == v->name && !p->starred)
                p->starred = way;
    return 0;
}

/* A choice of two string literals, or of more? */
static int of_literals(const Node *n)
{
    while (n->kind == N_CAST)
        n = n->a;
    if (n->kind == N_COND)
        return of_literals(n->b) && of_literals(n->c);
    return n->kind == N_ADDR && n->a->kind == N_VAR && n->a->sym->is_string;
}

/* n stands where a slice is needed.  How is that written? */
static void note_slice(const Node *n, const Token *t)
{
    if (is_null(n))
        note_at(t, "a slice of no elements is 's[..0]', of any slice or "
                "array s");
    else if (n->kind == N_COND || of_literals(n))
        note_at(t, "a string literal becomes a slice where it is assigned or "
                "passed, and not in a choice: write that with an 'if'");
    else if (n->kind == N_ADDR && n->a->type->kind == T_ARRAY)
        note_at(t, "with '[..]' behind it, an array is a slice of all its "
                "elements");
}

/* While an argument is converted: has its parameter a `*` too few or too
 * many where its function uses it? */
static int *star_count;
static int *literal_said;     /* of the parameter that an argument is for */
static int for_std;           /* and that function is one of std */

/* Convert n as if by assignment to an object of type `to`. */
Node *assign_conv(Node *n, Type *to, Token *t, const char *what)
{
    Type *from, *p, *q;
    Node *r;
    int again, way, literal;

    n = decay(n);
    from = n->type;
    if (is_arith(to) && is_arith(from)) {
        if (enum_of(to) && enum_of(from) && to->en != from->en)
            error_at(t, "a value of '%s' is not one of '%s': write a cast if "
                     "that is meant",
                     type_name(unqual(from)), type_name(unqual(to)));
        else if (enum_of(to) && !enum_of(from) && check_enum(n, to, t))
            return new_cast(n, to, t);
        else if (is_integer(to) && !enum_of(to))
            check_fit(n, unqual(to), t);
        check_lossy(n, to, t);
        return new_cast(n, to, t);
    }
    if (to->kind == T_BOOL && from->kind == T_PTR) {
        check_address(n, n->tok, "always true");
        return new_cast(n, to, t);
    }
    if ((is_record(to) || is_vector(to)) && compatible(unqual(to), from))
        return n;
    if (is_slice(to)) {
        r = slice_conv(n, to, t);
        if (r)
            return r;
        if (n->kind == N_ADDR && n->a->type->kind == T_ARRAY
            && n->type->base == n->a->type->base)
            from = n->a->type;        /* for the message */
    }
    if (to->kind == T_PTR) {
        if (is_null(n))
            return new_cast(n, to, t);
        if (from->kind == T_PTR) {
            p = to->base;
            q = from->base;
            if (q->kind == T_VOID && p->kind != T_VOID && !unevaluated)
                check_block(n, p);
            if (((p->kind == T_VOID && q->kind != T_FUNC)
                 || (q->kind == T_VOID && p->kind != T_FUNC)
                 || compatible(unqual(p), unqual(q)) || more_quals(p, q))) {
                if (q->quals & ~p->quals) {
                    literal = n->kind == N_ADDR && n->a->kind == N_VAR
                        && n->a->sym->is_string;
                    if (literal && literal_said && *literal_said) {
                        /* said where it was first called with one: it is
                         * the parameter that lacks its `const` */
                        poison_part();
                        return new_cast(n, to, t);
                    }
                    if (literal && literal_said && !is_poisoned())
                        *literal_said = 1;
                    error_at(t, "%s discards qualifiers ('%s' to '%s')",
                             what, type_name(from), type_name(to));
                    if (literal && literal_said)
                        note_at(t, "a string literal cannot be changed: "
                                "the parameter takes one if it is declared "
                                "as a 'const char *'");
                    else if (literal && for_std)
                        note_at(t, "a string literal cannot be changed: "
                                "pass an array that is a copy of it");
                    else if (literal)
                        note_at(t, "a string literal cannot be changed: "
                                "this takes a 'const char *', or an array "
                                "that is a copy of it");
                }
                return new_cast(n, to, t);
            }
        }
    }
    way = differs_by_star(from, to);
    if (way) {
        /* of the value of a variable, and not of what is passed to a
         * function on the way */
        if (strcmp(what, "initialization") == 0)
            mismatches++;
        /* the second time and the same way for a variable, its
         * declaration is the mistake, and that was said */
        again = blamed(n, way);
        if (star_count && *star_count == 3 - way)
            again = 1;
        if (again) {
            poison_part();
            return is_scalar(to) ? new_num(0, is_integer(to) ? to : ty_int, t)
                : n;
        }
    }
    if (from->kind == T_VOID && n->kind == N_CALL)
        error_at(t, "the function that is called has no result, and '%s' is "
                 "needed here", type_name(to));
    else if (from->kind == T_VOID && n->kind == N_DEREF)
        error_at(t, "what a 'void *' points to has no type and no value: "
                 "give the pointer the type of what it points to, or write "
                 "a cast");
    else
        error_at(t, "incompatible types in %s ('%s' to '%s')", what,
                 type_name(from), type_name(to));
    if (is_vector(to) && is_arith(from))
        note_at(t, "a cast, '(%s)', makes the vector that has the number in "
                "every element", type_name(unqual(to)));
    else if (is_vector(to) && is_vector(from))
        note_at(t, "a cast, '(%s)', gives the vector this type and leaves "
                "its bits", type_name(unqual(to)));
    else if (is_vector(from) && is_arith(to))
        note_at(t, "one element of the vector is a number, as in 'v[0]'");
    else if (is_slice(to) && (is_null(n) || (n->kind == N_COND
                                             && of_literals(n))))
        note_slice(n, t);
    else if (is_slice(to) && from->kind == T_PTR && of_text(from)
             && of_text(to))
        note_at(t, "a pointer does not know how many bytes there are: "
                "'string_slice(p)' is the slice of a string, and 'p[0..n]' "
                "that of the first n");
    else if (is_slice(to) && from->kind == T_ARRAY && n->tok->kind == TK_STR
             && of_text(to))
        note_at(t, "a string literal cannot be changed: this takes a "
                "'const char[]'");
    else if (is_slice(to) && from->kind == T_PTR
             && element_fits(from->base, to->rec->slice))
        note_at(t, "a pointer does not know how many elements there are: "
                "'p[0..n]' is the slice of the first n");
    else if (is_slice(from) && to->kind == T_PTR
             && (to->base->kind == T_VOID
                 || element_fits(from->rec->slice, to->base)))
        note_at(t, of_text(to) && (to->base->quals & Q_CONST)
                ? "a string ends with a 0, and a slice does not: "
                "'new_string(s)' makes one of it, and '.ptr' is the address "
                "of the first byte"
                : "the address of a slice's first element is its '.ptr'");
    else if (way == 2 && strcmp(what, "argument passing") == 0
             && is_lvalue(n) && compatible(unqual(to->base), unqual(from))
             && (is_record(from) || !of_text(to)))
        note_at(t, "with an '&' before it, its address is passed");
    return is_scalar(to) ? new_num(0, is_integer(to) ? to : ty_int, t) : n;
}

static int is_lvalue(const Node *n)
{
    if (n->kind == N_MEMBER)
        return is_lvalue(n->a);
    return (n->kind == N_VAR || n->kind == N_DEREF)
        && n->type->kind != T_FUNC;
}

int modifiable(Node *n, Token *t)
{
    if (n->kind == N_DEREF && n->type->kind == T_VOID) {
        error_at(t, "what a 'void *' points to has no type and cannot be "
                 "assigned to: give the pointer the type of what it points "
                 "to, or write a cast");
        return 0;
    }
    if (is_lvalue(n) && n->type->kind == T_ARRAY && t->id == P_ASSIGN) {
        error_at(t, "an array is not assigned to as a whole: copy the "
                 "elements, with 'memcpy', or with 'strcpy' if they are "
                 "text");
        return 0;
    }
    if (!is_lvalue(n) || n->type->kind == T_ARRAY || !is_complete(n->type)) {
        error_at(t, "operand of '%s' is not a modifiable lvalue",
                 op_text(t));
        return 0;
    }
    if ((n->type->quals & Q_CONST)
        || (is_record(n->type) && n->type->rec->has_const)) {
        error_at(t, "'%s' modifies a const object", op_text(t));
        return 0;
    }
    return 1;
}

Node *new_comma(Node *a, Node *b)
{
    Node *n;

    n = new_node(N_COMMA, b->type, b->tok);
    n->a = a;
    n->b = b;
    return n;
}

Node *new_store(Node *lhs, Node *rhs, Token *t)
{
    Node *n;

    if (is_wide(lhs->type))
        return wide_store(lhs, rhs, t);
    n = new_node(N_ASSIGN, unqual(lhs->type), t);
    n->a = lhs;
    n->b = rhs;
    return n;
}

static int is_plain(const Node *n)
{
    while (n->kind == N_MEMBER)
        n = n->a;
    return n->kind == N_VAR;
}

Node *new_deref(Node *p, Token *t)
{
    Node *n;

    n = new_node(N_DEREF, p->type->base, t);
    n->a = p;
    return n;
}

static Node *new_member(Node *rec, Member *m, Token *t)
{
    Node *n;

    n = new_node(N_MEMBER, qualified(m->type, rec->type->quals), t);
    n->a = rec;
    n->mem = m;
    return n;
}

/* Make an lvalue that can be used twice.  *pre gets a node to be evaluated
 * first, or NULL. */
Node *reusable(Node *n, Node **pre)
{
    Sym *tmp;
    Node *base, *r;

    *pre = NULL;
    if (is_plain(n))
        return n;
    if (n->kind == N_MEMBER) {
        base = reusable(n->a, pre);
        r = new_node(N_MEMBER, n->type, n->tok);
        r->a = base;
        r->mem = n->mem;
        return r;
    }
    if (n->kind != N_DEREF) {         /* a struct that is only a value */
        tmp = new_temp(unqual(n->type));
        *pre = new_store(new_var(tmp, n->tok), n, n->tok);
        return new_var(tmp, n->tok);
    }
    tmp = new_temp(n->a->type);
    *pre = new_store(new_var(tmp, n->tok), n->a, n->tok);
    r = new_node(N_DEREF, n->type, n->tok);
    r->a = new_var(tmp, n->tok);
    return r;
}

/* Is n a number that is 0 or 1 by what it is: a comparison, a `!`, a bool? */
static int is_truth(const Node *n)
{
    return n->type->kind == T_BOOL || n->kind == N_NOT || n->kind == N_ANDAND
        || n->kind == N_OROR || (n->kind >= N_LT && n->kind <= N_NE);
}

static Node *op_assign(int kind, Node *lhs, Node *rhs, Token *t)
{
    Node *pre, *val;

    lhs = as_place(lhs, t);
    if (!modifiable(lhs, t))
        return bad(t);
    if (lhs->type->kind == T_BOOL && t->id == P_DEC)
        error_at(t, "a 'bool' does not count, and '--' makes 'true' of "
                 "'false': assign 'false' to it, or use an integer");
    lhs = reusable(lhs, &pre);
    val = new_binary(kind, lhs, rhs, t);
    val = new_store(lhs, assign_conv(val, lhs->type, t, "assignment"), t);
    return pre ? new_comma(pre, val) : val;
}

static Node *post_inc(int kind, Node *lhs, Token *t)
{
    Node *pre, *val, *r, *one;
    Sym *old;

    one = new_num(1, ty_int, t);
    lhs = as_place(lhs, t);
    if (!modifiable(lhs, t))
        return bad(t);
    if (!is_scalar(lhs->type)) {
        error_at(t, "invalid operand of '%s'", op_text(t));
        return bad(t);
    }
    r = op_assign(kind, lhs, one, t);
    lhs = reusable(lhs, &pre);
    old = new_temp(unqual(lhs->type));
    val = assign_conv(new_binary(kind, new_var(old, t), one, t),
                      lhs->type, t, "assignment");
    val = new_comma(new_store(lhs, val, t), new_var(old, t));
    val = new_comma(new_store(new_var(old, t), decay(lhs), t), val);
    if (pre)
        val = new_comma(pre, val);
    val->unused = r;
    return val;
}

Node *discard(Node *n)
{
    Node *r;

    if (n->unused)
        return n->unused;
    if (n->kind == N_CAST)
        return discard(n->a);
    if (n->kind == N_PAIR)
        return n->a ? n->a : new_num(0L, ty_int, n->tok);
    if (n->kind == N_COMMA) {
        r = new_comma(n->a, discard(n->b));
        return r;
    }
    return n;
}

/* ---- primary expressions ---- */

/* The value of 0x1.8p3 and the like; *end gets what follows it.  All the
 * digits count, but it is rounded only once: to `bits` bits. */
static long double hex_value(const char *s, const char **end, int bits)
{
    unsigned long m;
    long double v, scale;
    long e, x;
    int c, d, any, point, lost, half, dropped, neg, i;

    m = 0;
    e = 0;
    any = point = lost = half = dropped = 0;
    for (s += 2;; s++) {
        c = *s;
        if (c == '.' && !point) {
            point = 1;
            continue;
        }
        d = digit_value(c);
        if (d >= 16)
            break;
        any = 1;
        for (i = 3; i >= 0; i--) {
            if (m >> 63) {            /* full: remember what is dropped */
                if (dropped++ == 0)
                    half = d >> i & 1;
                else
                    lost |= d >> i & 1;
                e++;
            } else {
                m = m << 1 | (unsigned long)(d >> i & 1);
            }
        }
        if (point)
            e -= 4;
    }
    *end = s;
    if (!any || (*s != 'p' && *s != 'P'))
        return 0;
    s++;
    neg = *s == '-';
    if (*s == '+' || *s == '-')
        s++;
    if (digit_value(*s) >= 10)
        return 0;
    for (x = 0; digit_value(*s) < 10; s++)
        if (x < 100000)
            x = x * 10 + digit_value(*s);
    *end = s;
    if (m == 0)
        return 0;
    e += neg ? -x : x;
    if (e > 17000)
        e = 17000;
    if (e < -17000)
        e = -17000;
    for (; bits == 64 && e < -16445; e++) {     /* a subnormal's bits */
        lost |= half;
        half = (int)(m & 1);
        m >>= 1;
    }
    if (bits < 64)
        m |= (unsigned long)(half | lost);
    else if (half && (lost || (m & 1)) && ++m == 0) {
        m = 1UL << 63;
        e++;
    }
    v = m;
    while (e < -16000) {              /* stay exact as long as possible */
        v /= 18446744073709551616.0L;
        e += 64;
        if (v < 1e-300L)
            break;
    }
    for (scale = 1, x = e < 0 ? -e : e; x > 0; x--)
        scale *= 2;
    return e < 0 ? v / scale : v * scale;
}

static Node *float_literal(Token *t)
{
    const char *s, *p;
    int digits, over, hex, i;
    long double v;
    double d;
    Type *ty;

    s = p = t->name->s;
    digits = 0;
    v = 0;
    hex = s[0] == '0' && (s[1] == 'x' || s[1] == 'X');
    if (hex) {
        i = (int)strlen(s) - 1;
        v = hex_value(s, &p, i > 2 && strcmp(s + i - 2, "f80") == 0
                      ? 64 : 53);
        digits = p[-1] >= '0' && p[-1] <= '9' && (strchr(s, 'p')
                                                  || strchr(s, 'P'));
    }
    for (; !hex && *p >= '0' && *p <= '9'; p++)
        digits++;
    if (!hex && *p == '.')
        for (p++; *p >= '0' && *p <= '9'; p++)
            digits++;
    if (digits && (*p == 'e' || *p == 'E')) {
        p++;
        if (*p == '+' || *p == '-')
            p++;
        digits = 0;
        for (; *p >= '0' && *p <= '9'; p++)
            digits++;
    }
    ty = ty_double;
    if (strcmp(p, "f80") == 0) {
        ty = ty_ldouble;              /* for std */
        p += 3;
    } else if (*p == 'f' || *p == 'F') {
        ty = ty_float;
        p++;
    }
    if (!digits || *p) {
        error_at(t, "invalid number '%s'", s);
        if (digits && (strcmp(p, "l") == 0 || strcmp(p, "L") == 0))
            note_at(t, "there is no long double: leave out the '%s'", p);
        return bad(t);
    }
    if (ty == ty_ldouble) {
        if (!hex)
            sscanf(s, "%Lf", &v);
        over = v > LDBL_MAX;
    } else {
        d = hex ? (double)v : strtod(s, NULL);
        if (!hex || ty == ty_double)
            v = d;                    /* else new_fnum rounds it, once */
        /* halfway between FLT_MAX and the next power of two */
        over = d == HUGE_VAL
            || (ty == ty_float && d >= 3.40282356779733661637e38);
    }
    if (over)
        error_at(t, "floating constant '%s' is out of range", s);
    return new_fnum(v, ty, t);
}

static Node *number(Token *t)
{
    const char *s;
    unsigned long v;
    int kind, hex;

    s = t->name->s;
    hex = s[0] == '0' && (s[1] == 'x' || s[1] == 'X');
    if (strchr(s, '.') || strchr(s, hex ? 'p' : 'e')
        || strchr(s, hex ? 'P' : 'E'))
        return float_literal(t);
    kind = int_literal(t, &v);
    return new_num((long)v, ty_basic[kind], t);
}

Type *string_type(Token *t, Data *d)
{
    const char *s;
    int wide, size;
    unsigned long part[4];
    long n;
    int i, k, parts;
    char b[4];

    wide = t->name->s[0] == 'L';
    size = wide ? 4 : 1;
    n = 0;
    do {
        s = tok->name->s;
        if ((*s == 'L') != wide)
            error_at(tok, "concatenation of wide and narrow strings");
        s += (*s == 'L') + 1;
        while (*s != '"') {
            parts = char_escape(&s, tok, wide, part);
            for (k = 0; k < parts; k++) {
                for (i = 0; i < size; i++)
                    b[i] = (char)(part[k] >> (i * 8) & 255);
                data_put(d, n++ * size, b, size);
            }
        }
        tok = tok->next;
    } while (tok->kind == TK_STR);
    memset(b, 0, sizeof b);
    data_put(d, n++ * size, b, size);
    return array_of(qualified(wide ? ty_wchar : ty_uchar, Q_CONST), n);
}

/* The function's name, as an array that is made when it is first used. */
static Node *function_name(Token *t)
{
    Sym *s;
    const char *name;

    if (!cur_func->name) {
        name = cur_func->sym->name->s;
        s = new_static(array_of(qualified(ty_uchar, Q_CONST),
                                (long)strlen(name) + 1), "__func__");
        s->data = xalloc(sizeof *s->data);
        data_put(s->data, 0L, name, (long)strlen(name) + 1);
        s->defined = 1;
        cur_func->name = s;
    }
    return new_var(cur_func->name, t);
}

static Node *string(void)
{
    Sym *s;
    Data *d;
    Token *t;

    t = tok;
    d = xalloc(sizeof *d);
    s = new_static(string_type(t, d), ".Lstr");
    s->is_string = 1;
    s->data = d;
    s->defined = 1;
    return new_var(s, t);
}

/* An expression that designates a va_list object, as a pointer to it. */
static Node *va_operand(void)
{
    Node *n;
    Type *want;

    n = decay(assignment());
    want = ty_va_list->base;
    if (n->type->kind != T_PTR
        || !compatible(unqual(n->type->base), want))
        error_at(n->tok, "operand is not a va_list");
    return n;
}

/* The source text of the tokens from t up to end. */
static void source_text(Buf *b, const Token *t, const Token *end)
{
    const Token *first;
    const char *s;

    for (first = t; t != end && t->kind != TK_EOF; t = t->next) {
        if (t != first && (t->space || t->bol))
            buf_putc(b, ' ');
        for (s = t->name->s; *s; s++) {
            if (*s == '"' || *s == '\\')
                buf_putc(b, '\\');
            buf_putc(b, *s);
        }
    }
}

/* What a failed check does if there is no system to report it to. */
static Node *trap(Token *t)
{
    Asm *a;

    a = new_asm();
    asm_line(a, "ud2", 3, t);
    return asm_node(a, t);
}

/* assert(e) becomes e ? (void)0 : __assert_fail("e", file, line). */
static Node *assertion(Item *it, Token *t)
{
    Buf b;
    Node *n, *c;
    Token *start;
    char num[32];
    const char *s;

    expect(P_LPAREN);
    start = tok;
    unevaluated += !opt_assert;
    c = decay(assignment());
    check_condition();
    unevaluated -= !opt_assert;
    if (!is_scalar(c->type)) {
        error_at(t, "assert condition has type '%s'", type_name(c->type));
        c = bad(t);
    }
    if (!opt_assert) {
        expect(P_RPAREN);
        return new_cast(new_num(0, ty_int, t), ty_void, t);
    }
    memset(&b, 0, sizeof b);
    buf_puts(&b, "__assert_fail(\"");
    source_text(&b, start, tok);
    buf_puts(&b, "\", \"");
    for (s = t->file; *s; s++) {
        if (*s == '"' || *s == '\\')
            buf_putc(&b, '\\');
        buf_putc(&b, *s);
    }
    sprintf(num, "\", %d, 0)", t->line);
    buf_puts(&b, num);
    expect(P_RPAREN);
    n = new_node(N_COND, ty_void, t);
    n->a = c;
    n->b = new_cast(new_num(0, ty_int, t), ty_void, t);
    n->c = opt_trap ? trap(t) : parse_in(it->mod, b.p, t);
    free(b.p);
    return n;
}

/* offsetof(type, member), where the member may be a path such as a.b[1] */
static Node *offset_of(Token *t)
{
    Node *n;
    Type *ty;
    Token dot;

    expect(P_LPAREN);
    ty = type_name_decl();
    expect(P_COMMA);
    if (!is_record(ty))
        error_at(t, "offsetof applied to type '%s'", type_name(ty));
    dot = *t;
    dot.id = P_DOT;
    n = new_deref(new_num(0, ptr_to(ty), t), t);
    n = address_of(postfix_ops(member(n, &dot)), t);
    expect(P_RPAREN);
    n = new_cast(n, ty_ulong, t);
    if (n->kind != N_NUM) {
        error_at(t, "offsetof is not constant");
        return new_num(0, ty_ulong, t);
    }
    return n;
}

/* len(array), the number of its elements */
static Node *length_of(Token *t)
{
    Node *n;
    Token *arg;

    expect(P_LPAREN);
    arg = tok;
    unevaluated++;
    n = expression();
    unevaluated--;
    if (is_slice(n->type)) {
        /* this one is evaluated */
        tok = arg;
        n = expression();
        expect(P_RPAREN);
        if (!is_slice(n->type))
            return new_num(1, ty_ulong, t);
        return decay(new_member(n, n->type->rec->members->next, t));
    }
    expect(P_RPAREN);
    if ((n->type->kind == T_ARRAY || is_vector(n->type)) && n->type->len >= 0)
        return new_num(n->type->len, ty_ulong, t);
    if (n->type->kind == T_ARRAY) {
        error_at(t, "'%s' does not say how long the array is",
                 type_name(n->type));
    } else {
        error_at(t, "len needs an array or a slice, but its argument is '%s'",
                 type_name(n->type));
        if (n->type->kind == T_PTR)
            note_at(t, "a pointer does not know how many elements there "
                    "are, and an array is passed to a function as a pointer");
    }
    return new_num(1, ty_ulong, t);
}

/* An operation of std that is part of the language; t is its name. */
static Node *intrinsic(Item *it, Token *t)
{
    Node *n;
    Sym *s;
    Type *ty;

    switch (it->intrinsic) {
    case K_ASSERT:
        return assertion(it, t);
    case K_HERE:
        expect(P_LPAREN);
        expect(P_RPAREN);
        return place_of(t);
    case K_OFFSETOF:
        return offset_of(t);
    case K_ALIGNOF:
        expect(P_LPAREN);
        ty = type_name_decl();
        expect(P_RPAREN);
        if (ty->kind == T_FUNC || !is_complete(ty))
            error_at(t, "alignof of type '%s'", type_name(ty));
        return new_num((long)type_align(ty), ty_ulong, t);
    case K_LEN:
        return length_of(t);
    case K_ERRNO:
        return parse_in(it->mod, "*__errno_location()", t);
    case K_ATOMIC_LOAD: case K_ATOMIC_STORE: case K_ATOMIC_EXCHANGE:
    case K_ATOMIC_CAS: case K_ATOMIC_FENCE: case K_ATOMIC_ADD:
    case K_ATOMIC_SUB: case K_ATOMIC_AND: case K_ATOMIC_OR:
    case K_ATOMIC_XOR:
        effects++;
        return atomic(it->intrinsic, t);
    case K_CHECKED_ADD: case K_CHECKED_SUB: case K_CHECKED_MUL:
        effects++;
        return checked(it->intrinsic, t);
    case K_VECTOR_MIN: case K_VECTOR_MAX: case K_VECTOR_SQRT:
    case K_VECTOR_SIGNS: case K_VECTOR_CHOOSE: case K_VECTOR_ORDER:
    case K_VECTOR_CONVERT:
        return vector_function(it->intrinsic, t);
    case K_VA_START:
        expect(P_LPAREN);
        n = new_node(N_VASTART, ty_void, t);
        n->a = va_operand();
        expect(P_COMMA);
        assignment();
        expect(P_RPAREN);
        if (!cur_func || !cur_func->sym->type->variadic)
            error_at(t, "va_start in a function without '...'");
        return n;
    case K_VA_COPY:
        expect(P_LPAREN);
        n = va_operand();
        expect(P_COMMA);
        n = new_deref(n, t);
        n = new_store(n, new_deref(va_operand(), t), t);
        expect(P_RPAREN);
        return new_cast(n, ty_void, t);
    case K_VA_END:
        expect(P_LPAREN);
        n = new_cast(va_operand(), ty_void, t);
        expect(P_RPAREN);
        return n;
    case K_VA_ARG:
        expect(P_LPAREN);
        n = va_operand();
        expect(P_COMMA);
        ty = type_name_decl();
        expect(P_RPAREN);
        if (!is_complete(ty) || ty->kind == T_FUNC || is_vector(ty)) {
            error_at(t, "va_arg with invalid type '%s'", type_name(ty));
            return bad(t);
        }
        if (is_arith(ty) && arg_promoted(ty)->kind != ty->kind)
            warn_at(t, "'%s' is promoted when passed through '...'",
                    type_name(ty));
        s = is_block(ty) ? new_temp(unqual(ty)) : NULL;
        {
            Node *v;

            v = new_node(N_VAARG, ptr_to(ty), t);
            v->a = n;
            v->sym = s;
            n = new_deref(v, t);
        }
        /* the result is a value, not an lvalue */
        return is_scalar(ty) ? force_cast(decay(n), unqual(ty), t) : n;
    }
    return bad(t);
}

/* What stands for a name that cannot be used, after the error: an int, or a
 * function if it is called, so that there are no more errors about it. */
static Sym *unknown(void)
{
    Type *ty;

    if (tok->id != P_LPAREN)
        return new_temp(ty_int);
    ty = new_type(T_FUNC, ty_int);
    ty->unknown = 1;
    return new_temp(ptr_to(ty));
}

static Node *primary(void)
{
    Token *t;
    Node *n;
    Sym *s;
    Item *it;

    t = tok;
    switch (t->kind) {
    case TK_NUM:
        tok = t->next;
        return number(t);
    case TK_CHAR:
        tok = t->next;
        if (t->name->s[0] == 'L')
            return new_num(char_literal(t), ty_wchar, t);
        return new_num(char_literal(t), ty_int, t);
    case TK_STR:
        return string();
    case TK_OTHER:
        fatal_at(t, "stray '%s' in program", t->name->s);
    }
    switch (t->id) {
    case P_LPAREN:
        tok = t->next;
        n = expression();
        expect(P_RPAREN);
        return n;
    case K_TRUE:
    case K_FALSE:
        tok = t->next;
        return new_num(t->id == K_TRUE, ty_bool, t);
    case K_FUNC_NAME:
        tok = t->next;
        if (cur_func)
            return function_name(t);
        error_at(t, "'__func__' outside of a function");
        return bad(t);
    case K_HUGE_VAL:
        tok = t->next;
        expect(P_LPAREN);
        expect(P_RPAREN);
        n = new_node(N_FNUM, ty_double, t);
        n->fnum = HUGE_VAL;
        return n;
    }
    if (t->id == K_EXPORT || t->id == K_IMPORT || t->id == K_MODULE)
        fatal_at(t, "'%s' is only for modules, not for functions", t->name->s);
    if (t->kind != TK_IDENT || t->id)
        fatal_at(t, "expected an expression before '%s'",
                 t->kind == TK_EOF ? "end of file" : t->name->s);
    s = t->next->id == P_SCOPE ? NULL : lookup(t->name);
    if (s) {
        tok = t->next;
        s->used++;
        if (s->bad)
            poison_part();
    } else {
        it = use_item(t, &tok);
        if (it && it->kind == I_INTRINSIC)
            return intrinsic(it, t);
        s = it ? item_sym(it, t) : unknown();
        if (s->bad)                   /* a function with an error in its head */
            poison_part();
    }
    if (s->kind == S_TYPEDEF && tok->id == P_LPAREN)
        fatal_at(t, "'%s' is a type and no function: a value of it is "
                 "written '(%s){ ... }'", t->name->s, t->name->s);
    if (s->kind == S_TYPEDEF)
        fatal_at(t, "unexpected type name '%s'", t->name->s);
    if (s->kind == S_ENUMCONST)
        return new_num(s->value, s->type, t);
    return new_var(s, t);
}

/* ---- postfix and unary ---- */

/* Pass the place of the call for the parameters that ask for it, and return
 * the next one.  Pointers to functions know nothing about that. */
static Param *skip_places(Param *p, int named, Node ***end, Token *t)
{
    for (; named && p && p->here; p = p->next) {
        **end = place_of(t);
        *end = &(**end)->next;
    }
    return p;
}

/* The size of a pointer that sizeof has just yielded, and the pointer. */
static const Node *sized;
static Sym *sized_sym;

/* Is a value of the type `from` one for a parameter of the type `to`,
 * whatever const says? */
static int passes(Type *from, Type *to)
{
    if (from->kind == T_PTR && to->kind == T_PTR)
        return compatible(unqual(from->base), unqual(to->base));
    return (is_arith(from) && is_arith(to))
        || compatible(unqual(from), unqual(to));
}

/* Was it said already what to pass: its address, a slice of it, or what is
 * not const? */
static int is_explained(Type *from, Type *to)
{
    return (to->kind == T_PTR && compatible(unqual(to->base), unqual(from)))
        || (from->kind == T_PTR && to->kind == T_PTR
            && to->base->kind == T_VOID)
        || (from->kind == T_PTR && is_slice(to))
        || (is_slice(from) && to->kind == T_PTR);
}

static Node *call(Node *fn, Token *t)
{
    Node *n, *arg, *a, **end;
    Type *ft, *ty, *from, *wrong, *wanted;
    Param *p;
    Token *extra, *size_at;
    Sym *size_of_pointer, *callee;
    Found hidden;
    int format, named, i, errors, show;

    show = 0;                 /* the arguments are not those of the function */
    callee = fn->kind == N_VAR && fn->sym->kind == S_FUNC ? fn->sym : NULL;
    format = fn->kind == N_VAR ? fn->sym->format : 0;
    named = fn->kind == N_VAR && fn->sym->kind == S_FUNC;
    fn = decay(fn);
    if (fn->type->kind != T_PTR || fn->type->base->kind != T_FUNC) {
        if (fn->kind != N_VAR || !fn->sym->name || !fn->tok
            || fn->tok->kind != TK_IDENT)
            fatal_at(t, "what is called here is not a function: it has the "
                     "type '%s'", type_name(fn->type));
        error_at(t, "'%s' is called, and here it is %s of the type '%s', "
                 "not a function", fn->sym->name->s,
                 fn->sym->is_param ? "a parameter" : fn->sym->is_local
                 ? "a variable" : "an object", type_name(fn->type));
        if (fn->sym->is_local || fn->sym->is_param) {
            find_item(fn->tok, &hidden);
            if (hidden.item && !hidden.hidden && hidden.item->kind != I_MODULE
                && !hidden.item->is_type)
                note_at(fn->tok, "it hides the '%s' that the program has "
                        "outside of the function: with another name for "
                        "the %s, that one is called", fn->sym->name->s,
                        fn->sym->is_param ? "parameter" : "variable");
        }
        exit(EXIT_FAILURE);
    }
    ft = fn->type->base;
    ty = unqual(ft->base);
    if (ty->kind != T_VOID && !is_complete(ty)) {
        error_at(t, "function returns incomplete type '%s'", type_name(ty));
        note_hidden(ty, t);
        ty = ty_int;
    }
    effects++;
    n = new_node(N_CALL, ty, t);
    n->a = fn;
    end = &n->b;
    extra = size_at = NULL;
    size_of_pointer = NULL;
    wrong = wanted = NULL;
    p = ft->params;
    for (i = 1; p; p = p->next, i++)
        if (p->format)
            format = i;
    p = skip_places(ft->params, named, &end, t);
    if (tok->id != P_RPAREN) {
        do {
            t = tok;
            arg = decay(assignment());
            /* a size among the variable arguments is only shown */
            if (arg == sized && !ft->unknown && p) {
                size_of_pointer = sized_sym;
                size_at = t;
            }
            if (!ft->unknown && p) {
                star_count = &p->starred;
                for_std = callee && callee->foreign;
                literal_said = for_std ? NULL : &p->literal;
                from = arg->type;
                errors = error_count;
                arg = assign_conv(arg, p->type, t, "argument passing");
                star_count = literal_said = NULL;
                for_std = 0;
                if (error_count > errors && !wrong) {
                    wrong = from;
                    wanted = p->type;
                    show = !passes(from, wanted)
                        && !is_explained(from, wanted);
                } else if (error_count > errors && passes(wrong, p->type)
                           && passes(from, wanted)) {
                    note_at(t, "these are the other way round: the '%s' "
                            "comes before the '%s'", type_name(wanted),
                            type_name(p->type));
                    show = 0;
                }
                p = p->next;
            } else {
                if (!ft->unknown && !ft->variadic) {
                    if (!extra)
                        extra = t;
                    p = NULL;
                    ft = new_type(T_FUNC, ty);
                    ft->unknown = 1;
                }
                if (!is_scalar(arg->type) && !is_record(arg->type)) {
                    error_at(t, "invalid argument of type '%s'",
                             type_name(arg->type));
                    arg = bad(t);
                }
                if (is_arith(arg->type) && !format) {
                    arg = promote(arg);
                    arg = new_cast(arg, arg_promoted(arg->type), t);
                }
            }
            *end = arg;
            end = &arg->next;
            p = skip_places(p, named, &end, n->tok);
        } while (accept(P_COMMA));
    }
    if (tok->id != P_RPAREN)
        expect(P_RPAREN);             /* fatal: the arguments are not all */
    if (extra)
        error_at(extra, "too many arguments to function");
    /* memset(p, 0, sizeof p): the size of the pointer, where the size of
     * what it points to is wanted */
    for (arg = n->b; arg && size_of_pointer; arg = arg->next) {
        for (a = arg; a->kind == N_CAST; a = a->a)
            ;
        if (a->kind == N_VAR && a->sym == size_of_pointer) {
            error_at(size_at, "this is the size of the pointer '%s', which "
                     "is passed too, and not of what it points to",
                     a->sym->name->s);
            break;
        }
    }
    if (!ft->unknown && p)
        error_at(tok, "too few arguments to function");
    if (callee && callee->tok && !callee->shown
        && (show || extra || (!ft->unknown && p))) {
        note_at(callee->tok, "'%s' is declared here", callee->name->s);
        callee->shown = 1;
    }
    if (format)
        check_format(&n->b, format);
    if (callee && !unevaluated)
        check_library_call(n, callee);
    expect(P_RPAREN);
    if (is_block(ty) || is_vector(ty))
        n->sym = new_temp(ty);
    return n;
}

/* The member of r with this name, or the anonymous one that contains it. */
Member *find_member(const Record *r, const Name *name)
{
    Member *m;

    for (m = r->members; m; m = m->next)
        if (m->name == name || (!m->name && !m->is_bits
                                && find_member(m->type->rec, name)))
            return m;
    return NULL;
}

/* Adds the names of r's members that can be used here to list. */
static int member_names(const Record *r, const char **list, int n, int room)
{
    Member *m;

    for (m = r->members; m; m = m->next)
        if (!m->name && is_record(m->type))
            n = member_names(m->type->rec, list, n, room);
        else if (m->name && n < room)
            list[n++] = m->name->s;
    return n;
}

/* The member of r that s is probably meant to be, or NULL. */
const char *member_meant(const Record *r, const char *s)
{
    const char *list[64];

    return nearest_name(s, list, member_names(r, list, 0, 64));
}

static Node *member(Node *n, Token *op)
{
    Member *m;
    Token *name;
    const char *near;
    Sym *v;
    Node *pre;

    pre = NULL;
    name = tok;
    if (name->kind != TK_IDENT)
        fatal_at(name, "expected a member name");
    tok = name->next;
    if (op->id == P_ARROW) {
        n = decay(n);
        if (n->type->kind != T_PTR || !is_record(n->type->base)) {
            if (is_record(n->type) && !is_slice(n->type)) {
                if (blamed(n, 2))
                    return bad(op);
                error_at(op, "left operand of '->' has type '%s', which is "
                         "no pointer: write '.'", type_name(n->type));
            } else if (n->type->kind == T_PTR
                       && n->type->base->kind == T_PTR
                       && is_record(n->type->base->base)) {
                if (blamed(n, 1))
                    return bad(op);
                error_at(op, "left operand of '->' has type '%s', which "
                         "points to another pointer: '(*%s)->' follows both",
                         type_name(n->type),
                         n->kind == N_VAR ? n->sym->name->s : "p");
            } else
                error_at(op, "left operand of '->' has type '%s'",
                         type_name(n->type));
            return bad(op);
        }
        n = new_deref(n, op);
    } else if (!is_record(n->type)) {
        if (n->type->kind == T_PTR && is_record(n->type->base)
            && !is_slice(n->type->base)) {
            if (blamed(n, 1))
                return bad(op);
            error_at(op, "left operand of '.' has type '%s', which is a "
                     "pointer: write '->'", type_name(n->type));
        } else
            error_at(op, "left operand of '.' has type '%s'",
                     type_name(n->type));
        return bad(op);
    }
    if (!is_complete(n->type)) {
        error_at(op, "use of incomplete type '%s'", type_name(n->type));
        note_hidden(n->type, op);
        return bad(op);
    }
    while ((m = find_member(n->type->rec, name->name)) != NULL) {
        /* an array in a value that no object holds, as the result of a
         * call: the value gets an object, where its elements are */
        if (m->type->kind == T_ARRAY && !is_lvalue(n)) {
            v = new_temp(unqual(n->type));
            pre = new_store(new_var(v, name), n, name);
            n = new_var(v, name);
        }
        n = new_member(n, m, name);
        if (m->name)
            return pre ? new_comma(pre, n) : n;
    }
    /* like a name that is not declared: once */
    if (member_missing_again(name, n->type->rec))
        return bad(name);
    near = member_meant(n->type->rec, name->name->s);
    if (near)
        error_at(name, "'%s' has no member '%s'; did you mean '%s'?",
                 type_name(n->type), name->name->s, near);
    else if (is_slice(n->type))
        error_at(name, "'%s' has no member '%s': a slice has 'len', the "
                 "number of its elements, and 'ptr'", type_name(n->type),
                 name->name->s);
    else
        error_at(name, "'%s' has no member '%s'", type_name(n->type),
                 name->name->s);
    return bad(name);
}

static Node *indirect(Node *n, Token *t)
{
    n = decay(n);
    if (n->type->kind != T_PTR) {
        error_at(t, "invalid operand of '%s' ('%s')", op_text(t),
                 type_name(n->type));
        return bad(t);
    }
    if (n->kind == N_ADDR && n->type->base == n->a->type
        && (is_lvalue(n->a) || n->type->base->kind == T_FUNC))
        return n->a;
    return new_deref(n, t);
}

/* Does the operand go on with t? */
static int continues(const Token *t)
{
    switch (t->id) {
    case P_LBRACK: case P_LPAREN: case P_DOT: case P_ARROW: case P_INC:
    case P_DEC:
        return 1;
    }
    return 0;
}

/* The name of the file of t, as a string of the program. */
Node *name_of_file(Token *t)
{
    static const char *known;
    static Sym *s;

    if (t->file != known) {
        known = t->file;
        s = new_static(array_of(ty_uchar, (long)strlen(known) + 1), ".Lfile");
        s->data = xalloc(sizeof *s->data);
        data_put(s->data, 0L, known, (long)strlen(known) + 1);
        s->defined = 1;
    }
    return decay(new_var(s, t));
}

/* A type that a module of std exports. */
Type *std_type(const char *mod, const char *name)
{
    Item *m, *it;

    m = std_module(mod);
    it = own_item(m->target, intern_str(name));
    if (!it)
        it = own_item(m->target, tag_name(K_STRUCT, intern_str(name)));
    return item_sym(it, m->tok)->type;
}

static void put_address(Data *d, long off, Node *n)
{
    Reloc *r;

    r = xalloc(sizeof *r);
    r->offset = off;
    r->sym = n->a->sym;
    r->next = d->relocs;
    d->relocs = r;
}

Node *place_of(Token *t)
{
    Sym *s;
    Type *ty;
    char line[24];
    int i;

    ty = qualified(std_type("rinka::core", "Location"), Q_CONST);
    s = new_static(ty, ".Lhere");
    s->data = xalloc(sizeof *s->data);
    memset(line, 0, sizeof line);
    for (i = 0; i < 4; i++)
        line[16 + i] = (char)(t->line >> (8 * i) & 255);
    data_put(s->data, 0L, line, (long)sizeof line);
    put_address(s->data, 0L, name_of_file(t));
    put_address(s->data, 8L, cur_func ? decay(function_name(t))
                : text_node("", t));
    s->defined = 1;
    return new_addr(new_var(s, t), ptr_to(ty), t);
}

/* The index i of an array with n elements.  One that is not in the array is
 * an error, or stops the program.  If the address is all that is wanted,
 * it can be the end of the array too. */
/* ---- slices ----
 *
 * A slice is a structure of the address of an element and a number of
 * elements: see slice_of.  An array is converted to the slice of all its
 * elements, a string to that of its characters without the zero, and a
 * slice to one whose elements have more qualifiers. */

static int element_fits(Type *have, Type *want)
{
    return compatible(unqual(have), unqual(want))
        && !(have->quals & ~want->quals);
}

/* The address and the length that make the decayed n a slice of type to,
 * if n is an array that is one. */
int slice_parts(Node *n, Type *to, Node **ptr, Node **len)
{
    Type *a;

    /* the array of a value that was given an object: see decay */
    if (n->kind == N_COMMA && slice_parts(n->b, to, ptr, len)) {
        *ptr = new_comma(n->a, *ptr);
        return 1;
    }
    if (n->kind != N_ADDR || n->a->type->kind != T_ARRAY
        || n->type->base != n->a->type->base)
        return 0;
    a = n->a->type;
    if (a->len < 0 || !element_fits(a->base, to->rec->slice))
        return 0;
    *ptr = new_cast(n, ptr_to(to->rec->slice), n->tok);
    *len = new_num(a->len - (n->a->kind == N_VAR && n->a->sym->is_string),
                   ty_ulong, n->tok);
    return 1;
}

static Node *make_slice(Type *ty, Node *ptr, Node *len, Token *t)
{
    Sym *s;
    Member *m;
    Node *r;

    s = new_temp(unqual(ty));
    m = ty->rec->members;
    r = new_store(new_member(new_var(s, t), m, t), ptr, t);
    r = new_comma(r, new_store(new_member(new_var(s, t), m->next, t), len,
                               t));
    return new_comma(r, new_var(s, t));
}

/* The decayed n as a slice of type to, or NULL if it is not one. */
Node *slice_conv(Node *n, Type *to, Token *t)
{
    Node *ptr, *len, *r;

    if (is_slice(n->type)) {
        if (!element_fits(n->type->rec->slice, to->rec->slice))
            return NULL;
        r = xalloc(sizeof *r);
        *r = *n;
        r->type = unqual(to);
        return r;
    }
    if (!slice_parts(n, to, &ptr, &len))
        return NULL;
    return make_slice(to, ptr, len, t);
}

/* A slice that is used more than once but evaluated once. */
typedef struct {
    Sym *sym;
    Type *type;
    int pointer;              /* sym is its address */
} Held;

static Node *hold(Held *h, Node *n, Token *t)
{
    h->type = n->type;
    h->pointer = 0;
    if (n->kind == N_VAR) {
        h->sym = n->sym;
        return NULL;
    }
    if (is_lvalue(n)) {
        h->pointer = 1;
        h->sym = new_temp(ptr_to(n->type));
        return new_store(new_var(h->sym, t), address_of(n, t), t);
    }
    h->sym = new_temp(unqual(n->type));
    return new_store(new_var(h->sym, t), n, t);
}

/* Member 0 of it is the address, member 1 the length. */
static Node *held(const Held *h, int which, Token *t)
{
    Node *n;
    Member *m;

    n = new_var(h->sym, t);
    if (h->pointer)
        n = new_deref(n, t);
    else
        n->type = h->type;
    m = h->type->rec->members;
    return decay(new_member(n, which ? m->next : m, t));
}

/* The length of the slice n and the address of its first element, as two
 * arguments of a call.  The first of them evaluates n: arguments are
 * evaluated in their order. */
Node *slice_arguments(Node *n, Token *t)
{
    Held h;
    Node *pre, *len;

    pre = hold(&h, n, t);
    len = new_cast(held(&h, 1, t), ty_int, t);
    if (pre)
        len = new_comma(pre, len);
    len->next = held(&h, 0, t);
    return len;
}

/* A call of a function of std::runtime::bounds, or what stands for it. */
static Node *bounds_error(const char *name, Node *args, Token *t)
{
    Node *n;
    Buf b;

    if (opt_trap)
        return trap(t);
    memset(&b, 0, sizeof b);
    buf_puts(&b, "std::runtime::bounds::");
    buf_puts(&b, name);
    n = new_node(N_CALL, ty_void, t);
    n->a = decay(parse_in(std_mod, b.p, t));
    n->b = name_of_file(t);
    n->b->next = new_num((long)t->line, ty_int, t);
    n->b->next->next = args;
    return n;
}

static int checks_bounds(void)
{
    return opt_bounds && !std_file && cur_func && !cur_func->sym->foreign
        && !unevaluated;
}

static Node *otherwise(Node *test, Node *error, Token *t)
{
    Node *check;

    check = new_node(N_COND, ty_void, t);
    check->num = -1;
    check->a = test;
    check->b = new_cast(new_num(0L, ty_int, t), ty_void, t);
    check->c = error;
    return check;
}

/* Element i of the slice n. */
static Node *slice_element(Node *n, Node *i, int address, Token *t)
{
    Held h;
    Node *pre, *r, *arg, *check;
    Sym *at, *len;

    if (!is_integer(i->type)) {
        error_at(t, "invalid operands of subscript ('%s' and '%s')",
                 type_name(n->type), type_name(i->type));
        return bad(t);
    }
    if (i->kind == N_NUM && i->num < 0)
        error_at(t, "index %ld is outside of the slice", i->num);
    if (unevaluated)
        return indirect(new_binary(N_ADD, decay(new_member(
            n, n->type->rec->members, t)), i, t), t);
    pre = hold(&h, n, t);
    if (checks_bounds()) {
        at = new_temp(ty_long);
        len = new_temp(ty_ulong);
        r = new_store(new_var(at, t), new_cast(promote(i), ty_long, t), t);
        pre = pre ? new_comma(pre, r) : r;
        pre = new_comma(pre, new_store(new_var(len, t), held(&h, 1, t), t));
        arg = new_var(at, t);
        arg->next = new_cast(new_var(len, t), ty_long, t);
        check = new_binary(address ? N_LE : N_LT,
                           new_cast(new_var(at, t), ty_ulong, t),
                           new_var(len, t), t);
        pre = new_comma(pre, otherwise(check, bounds_error("slice_error", arg,
                                                           t), t));
        i = new_var(at, t);
    }
    r = new_binary(N_ADD, held(&h, 0, t), i, t);
    return indirect(pre ? new_comma(pre, r) : r, t);
}

/* n[lo..hi]: the elements lo to hi - 1 of an array, of a slice or of what a
 * pointer points to, as a slice.  Without lo it begins with the first, and
 * without hi it ends with the last, which a pointer does not know. */
static Node *slice_part(Node *n, Node *lo, Node *hi, Token *t)
{
    Held h;
    Node *pre, *r, *arg, *check, *ptr, *len;
    Sym *from, *to, *all;
    Type *elem;
    long known;

    pre = len = NULL;
    known = -1;
    if (is_slice(n->type)) {
        elem = n->type->rec->slice;
        pre = hold(&h, n, t);
        ptr = held(&h, 0, t);
        len = held(&h, 1, t);
    } else if (n->type->kind == T_ARRAY) {
        elem = n->type->base;
        known = n->type->len;
        if (known >= 0)
            len = new_num(known, ty_ulong, t);
        ptr = decay(n);
    } else {
        ptr = n = decay(n);
        if (n->type->kind != T_PTR || n->type->base->kind == T_FUNC
            || n->type->base->kind == T_VOID) {
            error_at(t, "'%s' has no elements to take a part of",
                     type_name(n->type));
            return bad(t);
        }
        elem = n->type->base;
    }
    if (!is_slice(n->type) && ptr->kind != N_VAR && ptr->kind != N_NUM
        && !(ptr->kind == N_ADDR && ptr->a->kind == N_VAR) && cur_func
        && !unevaluated) {
        /* where the elements are is found before the bounds */
        from = new_temp(ptr->type);
        pre = new_store(new_var(from, t), ptr, t);
        ptr = new_var(from, t);
    }
    if ((lo && !is_integer(lo->type)) || (hi && !is_integer(hi->type))) {
        error_at(t, "the bounds of a part are integers, not '%s'",
                 type_name(lo && !is_integer(lo->type) ? lo->type
                           : hi->type));
        return bad(t);
    }
    if (!hi && !len) {
        error_at(t, "'%s' does not say how many elements there are: give "
                 "the end of the part", type_name(n->type));
        return bad(t);
    }
    if (!lo)
        lo = new_num(0L, ty_long, t);
    if (lo->kind == N_NUM && (!hi || hi->kind == N_NUM)
        && (known >= 0 || hi)) {
        /* all is known here */
        if (lo->num < 0 || (hi && hi->num < lo->num)
            || (known >= 0 && (hi ? hi->num : lo->num) > known)) {
            if (hi && hi->num < lo->num)
                error_at(t, "the part %ld..%ld ends before it begins",
                         lo->num, hi->num);
            else
                error_at(t, "the part %ld..%ld is outside of the array, "
                         "which has %ld element%s", lo->num,
                         hi ? hi->num : known, known, known == 1 ? "" : "s");
            return bad(t);
        }
        if (!hi)
            hi = new_num(known, ty_long, t);
        r = make_slice(slice_of(elem),
                       new_binary(N_ADD, ptr, new_num(lo->num, ty_long, t), t),
                       new_num(hi->num - lo->num, ty_ulong, t), t);
        return pre ? new_comma(pre, r) : r;
    }
    from = new_temp(ty_long);
    to = new_temp(ty_long);
    r = new_store(new_var(from, t), new_cast(promote(lo), ty_long, t), t);
    pre = pre ? new_comma(pre, r) : r;
    all = NULL;
    if (len && (!hi || checks_bounds())) {
        all = new_temp(ty_long);
        pre = new_comma(pre, new_store(new_var(all, t),
                                       new_cast(len, ty_long, t), t));
    }
    pre = new_comma(pre, new_store(new_var(to, t), hi
        ? new_cast(promote(hi), ty_long, t) : new_var(all, t), t));
    if (checks_bounds()) {
        /* 0 <= from <= to <= all, as two comparisons without a sign */
        check = new_binary(N_LE, new_cast(new_var(from, t), ty_ulong, t),
                           new_cast(new_var(to, t), ty_ulong, t), t);
        if (all)
            check = new_binary(N_ANDAND, check, new_binary(
                N_LE, new_cast(new_var(to, t), ty_ulong, t),
                new_cast(new_var(all, t), ty_ulong, t), t), t);
        arg = new_var(from, t);
        arg->next = new_var(to, t);
        arg->next->next = all ? new_var(all, t) : new_num(-1L, ty_long, t);
        pre = new_comma(pre, otherwise(check, bounds_error("part_error", arg,
                                                           t), t));
    }
    r = make_slice(slice_of(elem),
                   new_binary(N_ADD, ptr, new_var(from, t), t),
                   new_cast(new_binary(N_SUB, new_var(to, t),
                                       new_var(from, t), t), ty_ulong, t), t);
    return new_comma(pre, r);
}

static Node *checked_index(Node *i, long n, int address, Token *t)
{
    Node *check, *arg;
    Sym *s;

    if (unevaluated)
        return i;
    if (i->kind == N_NUM) {
        if (i->num < 0 || i->num >= n + address)
            error_at(t, "index %ld is outside of the array, which has %ld "
                     "element%s", i->num, n, n == 1 ? "" : "s");
        return i;
    }
    if (!opt_bounds || std_file || !cur_func || cur_func->sym->foreign)
        return i;
    s = new_temp(ty_long);
    i = new_store(new_var(s, t), new_cast(promote(i), ty_long, t), t);
    check = new_node(N_COND, ty_void, t);
    check->num = n + address;
    check->a = new_binary(N_LT, new_cast(new_var(s, t), ty_ulong, t),
                          new_num(n + address, ty_ulong, t), t);
    check->b = new_cast(new_num(0L, ty_int, t), ty_void, t);
    if (opt_trap) {
        check->c = trap(t);
        return new_comma(new_comma(i, check), new_var(s, t));
    }
    check->c = new_node(N_CALL, ty_void, t);
    check->c->a = decay(parse_in(std_mod,
                                 "std::runtime::bounds::index_error", t));
    check->c->b = arg = name_of_file(t);
    arg = arg->next = new_num((long)t->line, ty_int, t);
    arg = arg->next = new_var(s, t);
    arg->next = new_num(n, ty_long, t);
    return new_comma(new_comma(i, check), new_var(s, t));
}

/* Element i of the vector n.  With a constant i it is taken from the value
 * of n, which can be in a register; the node says of what it is an element,
 * for when it is written to. */
static Node *element(Node *n, Node *i, Token *t)
{
    Node *r, *pre;
    Type *e;
    Sym *s;

    e = qualified(n->type->base, n->type->quals);
    if (i->kind == N_NUM) {
        if (i->num < 0 || i->num >= n->type->len)
            return bad(t);
        r = new_node(N_CAST, n->type->base, t);
        r->a = vector_element(decay(n), i->num, t);
        r->c = is_lvalue(n) ? n : NULL;
        r->num = i->num;
        return r;
    }
    pre = NULL;
    if (!is_lvalue(n)) {
        s = new_temp(unqual(n->type));
        pre = new_store(new_var(s, t), decay(n), t);
        n = new_var(s, t);
    }
    r = new_cast(address_of(n, t), ptr_to(e), t);
    r = indirect(new_binary(N_ADD, r, i, t), t);
    return pre ? new_comma(pre, r) : r;
}

/* n is to be written to, or its address is wanted: if it is an element of a
 * vector, that is in memory for it. */
static Node *as_place(Node *n, Token *t)
{
    Node *p;

    if (n->kind != N_CAST || !n->c)
        return n;
    p = new_cast(address_of(n->c, t),
                 ptr_to(qualified(n->type, n->c->type->quals)), t);
    return indirect(new_binary(N_ADD, p, new_num(n->num, ty_long, t), t), t);
}

/* What follows an operand.  `address` is set if the operand of a & ends
 * here. */
static Node *postfix_tail(Node *n, int address)
{
    Node *i, *hi;
    Token *t;
    int steps;

    for (steps = 0;; steps++) {
        t = tok;
        deeper(t);
        switch (t->id) {
        case P_LBRACK:
            tok = t->next;
            i = tok->id == P_DOTDOT ? NULL : decay(expression());
            if (accept(P_DOTDOT)) {
                hi = tok->id == P_RBRACK ? NULL : decay(expression());
                expect(P_RBRACK);
                n = slice_part(n, i, hi, t);
                break;
            }
            expect(P_RBRACK);
            if (is_slice(n->type)) {
                n = slice_element(n, i, address && !continues(tok), t);
                break;
            }
            if (is_vector(n->type) && is_integer(i->type)) {
                n = element(n, checked_index(i, n->type->len, 0, t), t);
                break;
            }
            if (n->type->kind == T_ARRAY && n->type->len >= 0
                && is_integer(i->type))
                i = checked_index(i, n->type->len, address
                                  && !continues(tok), t);
            n = decay(n);
            if ((n->type->kind != T_PTR || !is_integer(i->type))
                && (i->type->kind != T_PTR || !is_integer(n->type))) {
                error_at(t, "invalid operands of subscript ('%s' and '%s')",
                         type_name(n->type), type_name(i->type));
                n = bad(t);
                break;
            }
            n = indirect(new_binary(N_ADD, n, i, t), t);
            break;
        case P_LPAREN:
            tok = t->next;
            n = call(n, t);
            break;
        case P_DOT:
        case P_ARROW:
            tok = t->next;
            n = member(n, t);
            break;
        case P_INC:
        case P_DEC:
            tok = t->next;
            effects++;
            n = post_inc(t->id == P_INC ? N_ADD : N_SUB, n, t);
            break;
        default:
            nesting -= steps + 1;
            return n;
        }
    }
}

static Node *postfix_ops(Node *n)
{
    return postfix_tail(n, 0);
}

static Node *postfix(void)
{
    Token *t;
    Type *ty;
    int address;

    address = after_and;
    after_and = 0;
    t = tok;
    if (t->id == P_LPAREN && is_typename(t->next)) {
        tok = t->next;
        ty = type_name_decl();
        expect(P_RPAREN);
        return postfix_ops(compound_literal(ty, t));
    }
    return postfix_tail(primary(), address);
}

static Node *address_of(Node *n, Token *t)
{
    n = as_place(n, t);
    if (n->type->kind != T_FUNC) {
        if (!is_lvalue(n)) {
            error_at(t, "operand of '&' is not an lvalue");
            return bad(t);
        }
        if (n->kind == N_MEMBER && n->mem->is_bits) {
            error_at(t, "cannot take the address of a bit-field");
            return bad(t);
        }
    }
    if (n->kind == N_DEREF)
        return n->a->kind == N_NUM ? new_cast(n->a, ptr_to(n->type), t)
            : force_cast(n->a, ptr_to(n->type), t);
    return new_addr(n, ptr_to(n->type), t);
}

static Node *size_of(Token *t)
{
    Node *n, *size;
    Type *ty;

    if (tok->id == P_LPAREN && is_typename(tok->next)) {
        tok = tok->next;
        ty = type_name_decl();
        expect(P_RPAREN);
        n = NULL;
        if (tok->id == P_LBRACE) {
            unevaluated++;
            n = postfix_ops(compound_literal(ty, t));
            unevaluated--;
        }
    } else {
        if (is_typename(tok))
            fatal_at(tok, "the size of a type takes parentheses: "
                     "'sizeof(%s)'", tok->name->s);
        unevaluated++;
        n = unary();
        unevaluated--;
        ty = NULL;
    }
    if (n) {
        ty = n->type;
        if (n->kind == N_MEMBER && n->mem->is_bits)
            error_at(t, "sizeof applied to a bit-field");
        if (n->kind == N_VAR && n->sym->array_param
            && ty->base == ty_va_list->base) {
            error_at(t, "sizeof applied to the parameter '%s': a va_list is "
                     "passed as a pointer to it, and this is the size of "
                     "that pointer", n->sym->name->s);
        } else if (n->kind == N_VAR && n->sym->array_param) {
            error_at(t, "sizeof applied to the parameter '%s', which is a "
                     "pointer and not the array that it is written as",
                     n->sym->name->s);
            if (ty->base->kind != T_ARRAY)
                note_at(n->sym->tok, "a slice '%s[] %s' has its length: "
                        "len(%s)", type_name(ty->base), n->sym->name->s,
                        n->sym->name->s);
        }
    }
    if (ty->kind == T_FUNC || !is_complete(ty)) {
        error_at(t, "sizeof applied to type '%s'", type_name(ty));
        note_hidden(ty, t);
        return new_num(1, ty_ulong, t);
    }
    size = new_num(type_size(ty), ty_ulong, t);
    if (n && n->kind == N_VAR && ty->kind == T_PTR
        && !n->sym->array_param) {
        sized = size;                 /* for the call that it may be in */
        sized_sym = n->sym;
    }
    return size;
}

static Node *unary_op(void);

static Node *unary(void)
{
    Node *n;

    deeper(tok);
    n = unary_op();
    nesting--;
    return n;
}

static Node *unary_op(void)
{
    Token *t;
    Node *n, *r;
    int id, address;

    t = tok;
    id = t->id;
    address = after_and;
    after_and = 0;
    switch (id) {
    case P_INC:
    case P_DEC:
        tok = t->next;
        effects++;
        n = unary();
        if (!is_scalar(n->type)) {
            error_at(t, "invalid operand of '%s'", op_text(t));
            return bad(t);
        }
        return op_assign(id == P_INC ? N_ADD : N_SUB, n,
                         new_num(1, ty_int, t), t);
    case P_AND:
        tok = t->next;
        after_and = 1;
        n = cast_expr();
        after_and = 0;
        return address_of(n, t);
    case P_STAR:
        tok = t->next;
        return indirect(cast_expr(), t);
    case K_SIZEOF:
        tok = t->next;
        return size_of(t);
    case P_PLUS:
    case P_MINUS:
    case P_TILDE:
        tok = t->next;
        n = decay(cast_expr());
        if (is_vector(n->type))
            return id == P_PLUS ? force_cast(n, n->type, t)
                : vector_unary(id == P_MINUS, n, t);
        if (id == P_TILDE && enum_of(n->type)) {
            /* ~a is of a's enumeration, like a | b */
            Type *flags;

            flags = unqual(n->type);
            n = promote(n);
            if (is_const(n))
                return new_num(~n->num, flags, t);
            r = new_node(N_BITNOT, n->type, t);
            r->a = n;
            return new_cast(r, flags, t);
        }
        if (id == P_TILDE && is_truth(n) && !unevaluated)
            error_at(t, "'~' of a truth is never 0, so it is always true: "
                     "write '!', or '~(int)' if its bits are meant");
        n = promote(n);
        if (id == P_TILDE ? !is_integer(n->type) : !is_arith(n->type)) {
            error_at(t, "invalid operand of unary '%s' ('%s')", op_text(t),
                     type_name(n->type));
            return bad(t);
        }
        if (is_const(n)) {
            if (id == P_PLUS)
                return n;
            if (n->kind == N_FNUM)
                return new_fnum(-n->fnum, n->type, t);
            r = new_num(id == P_TILDE ? ~n->num
                        : (long)-(unsigned long)n->num, n->type, t);
            r->overflow = n->overflow
                || (id == P_MINUS && !is_unsigned(n->type) && n->num < 0
                    && r->num == n->num);
            return r;
        }
        if (is_wide(n->type)) {
            if (id == P_TILDE)
                return wide_not(n, t);
            r = new_cast(new_num(0L, ty_int, t), n->type, t);
            return new_binary(id == P_PLUS ? N_ADD : N_SUB, r, n, t);
        }
        r = new_node(id == P_PLUS ? N_CAST : id == P_MINUS ? N_NEG
                     : N_BITNOT, n->type, t);
        r->a = n;
        return r;
    case P_NOT:
        tok = t->next;
        n = decay(cast_expr());
        if (!is_scalar(n->type)) {
            error_at(t, "invalid operand of '!' ('%s')",
                     type_name(n->type));
            return bad(t);
        }
        n = truth(n, t);
        if (n->kind == N_NUM)
            return new_num(!n->num, ty_int, t);
        if (n->kind == N_FNUM)
            return new_num(!n->fnum, ty_int, t);
        r = new_node(N_NOT, ty_int, t);
        r->a = n;
        return r;
    }
    after_and = address;
    return postfix();
}

static Node *cast(void);

static Node *cast_expr(void)
{
    Node *n;

    if (tok->id != P_LPAREN || !is_typename(tok->next))
        return unary();
    deeper(tok);
    n = cast();
    nesting--;
    return n;
}

static Node *cast(void)
{
    Token *t;
    Type *ty;
    Node *n;

    t = tok;
    after_and = 0;
    tok = t->next;
    ty = type_name_decl();
    expect(P_RPAREN);
    if (tok->id == P_LBRACE)
        return postfix_ops(compound_literal(ty, t));
    ty = unqual(ty);
    n = decay(cast_expr());
    if (ty->kind == T_VOID)
        return new_cast(n, ty, t);
    /* a vector keeps its bits, and a number is each element */
    if (is_vector(ty) && is_vector(n->type))
        return force_cast(n, ty, t);
    if (is_vector(ty) && is_arith(n->type))
        return vector_spread(new_cast(n, ty->base, t), ty, t);
    if (!is_scalar(ty) || !is_scalar(n->type)
        || (ty->kind == T_PTR && is_floating(n->type))
        || (n->type->kind == T_PTR && is_floating(ty))) {
        error_at(t, "invalid cast from '%s' to '%s'", type_name(n->type),
                 type_name(ty));
        return bad(t);
    }
    if (is_const(n)) {
        n = new_cast(n, ty, t);
        if (is_const(n))
            return n;
    }
    if (ty->kind == T_BOOL)
        n = to_bool(n, t);
    return force_cast(n, ty, t);
}

/* ---- binary, conditional, assignment ---- */

static int binary_op(int id, int *prec)
{
    static const struct { int id, prec, kind; } ops[] = {
        {P_STAR, 10, N_MUL}, {P_SLASH, 10, N_DIV}, {P_PERCENT, 10, N_MOD},
        {P_PLUS, 9, N_ADD}, {P_MINUS, 9, N_SUB}, {P_SHL, 8, N_SHL},
        {P_SHR, 8, N_SHR}, {P_LT, 7, N_LT}, {P_GT, 7, N_LT},
        {P_LE, 7, N_LE}, {P_GE, 7, N_LE}, {P_EQ, 6, N_EQ}, {P_NE, 6, N_NE},
        {P_AND, 5, N_AND}, {P_XOR, 4, N_XOR}, {P_OR, 3, N_OR},
        {P_ANDAND, 2, N_ANDAND}, {P_OROR, 1, N_OROR}
    };
    size_t i;

    for (i = 0; i < sizeof ops / sizeof ops[0]; i++)
        if (ops[i].id == id) {
            *prec = ops[i].prec;
            return ops[i].kind;
        }
    *prec = 0;
    return 0;
}

static const char *punct(int id)
{
    switch (id) {
    case P_PLUS: return "+";
    case P_MINUS: return "-";
    case P_LT: return "<";
    case P_GT: return ">";
    case P_LE: return "<=";
    case P_GE: return ">=";
    case P_EQ: return "==";
    case P_NE: return "!=";
    }
    return "&&";
}

/* Report operators whose order is easily mistaken: t has an operand that
 * ends or begins with the operator `id`, which binds more tightly. */
static int check_order(Token *t, int id)
{
    int outer, inner, wrong;

    if (!id)
        return 0;
    binary_op(t->id, &outer);
    binary_op(id, &inner);
    if (outer == inner && (outer == 6 || outer == 7)) {
        error_at(t, "this compares the result of '%s', which is 0 or 1: "
                 "write '&&' between two comparisons, or parentheses",
                 punct(id));
        return 1;
    }
    switch (t->id) {
    case P_AND: case P_XOR: case P_OR:
        wrong = inner == 6 || inner == 7;
        break;
    case P_SHL: case P_SHR:
        wrong = inner == 9;
        break;
    case P_OROR:
        wrong = inner == 2;
        break;
    default:
        wrong = 0;
    }
    if (wrong)
        error_at(t, "'%s' comes before '%s' here: write parentheses to show "
                 "what is meant", punct(id), op_text(t));
    return wrong;
}

/* Does evaluating n change nothing, so that it can be evaluated later than
 * it is written? */
int has_no_effect(const Node *n)
{
    for (; n; n = n->next) {
        switch (n->kind) {
        case N_CALL: case N_ASSIGN: case N_ASM: case N_PAIR: case N_VAARG:
        case N_VASTART:
            return 0;
        }
        if (!has_no_effect(n->a) || !has_no_effect(n->b)
            || !has_no_effect(n->c))
            return 0;
    }
    return 1;
}

/* a > b is b < a, with a evaluated first all the same. */
static Node *greater(int kind, Node *a, Node *b, Token *t)
{
    Sym *s;

    if (!cur_func || unevaluated || (has_no_effect(a) && has_no_effect(b)))
        return new_binary(kind, b, a, t);
    a = decay(a);
    if (!is_scalar(a->type))
        return new_binary(kind, b, a, t);
    s = new_temp(unqual(a->type));
    a = new_store(new_var(s, t), a, t);
    return new_comma(a, new_binary(kind, b, new_var(s, t), t));
}

/* The numbers that n can be, by its type or by the bits of its bit-field.
 * Returns 0 if that says nothing; *top is 0 if there is no highest number
 * to speak of. */
static int limits_of(const Node *n, long *lo, long *hi, int *top)
{
    int bits;

    if (n->kind == N_NUM || !is_integer(n->type) || is_wide(n->type)
        || n->type->kind == T_BOOL || enum_of(n->type))
        return 0;
    bits = n->kind == N_MEMBER && n->mem->is_bits ? (int)n->mem->bit_width
        : (int)type_size(n->type) * 8;
    *top = bits < 64;
    if (is_unsigned(n->type)) {
        *lo = 0;
        *hi = *top ? (long)((1UL << bits) - 1) : 0;
        return 1;
    }
    if (!*top)
        return 0;
    *lo = -(long)(1UL << (bits - 1));
    *hi = (long)((1UL << (bits - 1)) - 1);
    return 1;
}

/* Is n, the operand that begins at the token `start`, a number that the
 * program has written as one: 5, -5, 'a'? */
static int is_written(const Node *n, const Token *start)
{
    if (n->kind != N_NUM || n->tok != start)
        return 0;
    return start->kind == TK_NUM || start->kind == TK_CHAR
        || (start->id == P_MINUS && start->next->kind == TK_NUM);
}

/* A comparison with a constant that no value of the other side can make
 * true, or false: `u >= 0`, `char < 256`, `c == EOF` for a char.  It is
 * reported for a number that is written there; of a named constant, which
 * may be another number tomorrow, only what cannot be equal is. */
static void check_limits(const Token *t, const Node *v, const Node *c,
                         const Token *start, int id)
{
    long lo, hi, n;
    int top, always, low, above;

    if (c->kind == N_VAR && c->sym->constant)
        c = c->sym->constant;                 /* a named constant */
    if (c->kind != N_NUM || !is_integer(c->type) || is_wide(c->type)
        || !limits_of(v, &lo, &hi, &top))
        return;
    n = c->num;
    /* an unsigned constant of 64 bits whose highest bit is set */
    above = is_unsigned(c->type) && type_size(c->type) == 8 && n < 0;
    low = !above && n < lo;                   /* below every value */
    above = top && (above || n > hi);         /* above every value */
    always = -1;
    switch (id) {
    case P_EQ:
        always = low || above ? 0 : -1;
        break;
    case P_NE:
        always = low || above ? 1 : -1;
        break;
    default:
        if (!is_written(c, start))
            return;
        if (id == P_LT)
            always = above ? 1 : low || n == lo ? 0 : -1;
        else if (id == P_LE)
            always = above || (top && n == hi) ? 1 : low ? 0 : -1;
        else if (id == P_GT)
            always = low ? 1 : above || (top && n == hi) ? 0 : -1;
        else
            always = low || n == lo ? 1 : above ? 0 : -1;
        low = low || n == lo;
    }
    if (always < 0)
        return;
    if (v->kind == N_MEMBER && v->mem->is_bits)
        error_at(t, "this is %s: the bit-field '%s' is from %ld to %ld",
                 always ? "always true" : "never true", v->mem->name->s, lo,
                 hi);
    else if (low && lo == 0)
        error_at(t, "this is %s: '%s' has no negative numbers",
                 always ? "always true" : "never true", type_name(v->type));
    else
        error_at(t, "this is %s: '%s' is from %ld to %ld",
                 always ? "always true" : "never true", type_name(v->type),
                 lo, hi);
}

/* The floating constant that n is, also one with a name, or NULL. */
static const Node *known_float(const Node *n)
{
    while (n->kind == N_CAST && is_floating(n->type)
           && is_floating(n->a->type))
        n = n->a;
    if (n->kind == N_VAR && n->sym->constant)
        n = n->sym->constant;
    return n->kind == N_FNUM ? n : NULL;
}

/* An == or != of a and the constant b that has one result only, or that
 * depends on what the library does not promise. */
static void check_equal(const Token *t, const Node *a, const Node *b)
{
    const char *result, *s;
    const Node *c;

    result = t->id == P_EQ ? "never true" : "always true";
    c = known_float(b);
    if (c && c->fnum != c->fnum) {
        error_at(t, "this is %s: nothing is equal to NaN, not even NaN: use "
                 "'isnan'", result);
        return;
    }
    if (c && a->type->kind == T_FLOAT && c->type->kind == T_DOUBLE
        && !known_float(a) && c->fnum == c->fnum
        && (long double)(float)c->fnum != c->fnum)
        error_at(t, "this is %s: no 'float' has exactly this value, which "
                 "is a 'double': write '(float)' before it", result);
    if (b->kind == N_NUM && b->num != 0 && (s = loose_truth(a)) != NULL)
        error_at(t, "the result of '%s' %s", a->a->a->sym->name->s, s);
    if (b->kind == N_NUM && a->type->kind == T_BOOL && a->kind != N_NUM
        && b->num != 0 && b->num != 1)
        error_at(t, "this is %s: a 'bool' is 0 or 1", result);
}

/* Comparisons that are not what they look like. */
static void check_comparison(const Token *t, const Token *first, int steps,
                             const Node *a, const Node *b)
{
    int id;

    if (unevaluated)
        return;
    /* !(a) == b has said what the `!` is for */
    if (first->id == P_NOT && steps == 0 && !is_truth(b)
        && !(b->kind == N_NUM && b->type->kind == T_BOOL)
        && !(first->next->id == P_LPAREN && skip_group(first->next) == t))
        error_at(first, "this '!' negates only what is left of '%s': write "
                 "parentheses to show what is meant", op_text(t));
    id = t->id;
    if (id == P_AND)
        return;
    if (id == P_EQ || id == P_NE) {
        check_equal(t, a, b);
        check_equal(t, b, a);
    }
    if (a->kind == N_VAR && b->kind == N_VAR && a->sym == b->sym
        && first->next == t && tok == t->next->next
        && (is_integer(a->type) || a->type->kind == T_PTR))
        error_at(t, "this compares '%s' with itself", a->sym->name->s);
    else if ((id == P_EQ || id == P_NE) && a->type->kind == T_ARRAY
             && b->type->kind == T_ARRAY
             && !(a->kind == N_VAR && a->sym->is_string)
             && !(b->kind == N_VAR && b->sym->is_string))
        error_at(t, "'%s' compares the addresses of the arrays, not what is "
                 "in them: use 'memcmp'", op_text(t));
    check_limits(t, a, b, t->next, id);
    /* 0 < u is u > 0 */
    id = id == P_LT ? P_GT : id == P_GT ? P_LT : id == P_LE ? P_GE
        : id == P_GE ? P_LE : id;
    check_limits(t, b, a, steps == 0 ? first : NULL, id);
}

/* x == 1 || 2: a number as an operand of `||` or `&&`.  0 and 1 are let
 * through, as they are what C has for false and true. */
static void check_truth(const Token *t, const Node *n, const Token *start)
{
    if (!is_written(n, start) || start->id == P_MINUS || n->num == 0
        || (start->kind == TK_NUM && n->num == 1))
        return;
    if (t->id == P_OROR)
        error_at(start, "%s as an operand of '||' is always true: is a "
                 "comparison missing?", start->name->s);
    else
        error_at(start, "%s as an operand of '&&' is always true: is '&' "
                 "meant, or is a comparison missing?", start->name->s);
}

static void check_truths(const Token *t, const Token *first, int steps,
                         const Node *a, const Node *b)
{
    if (unevaluated)
        return;
    if (steps == 0)
        check_truth(t, a, first);
    check_truth(t, b, t->next);
}

/* 2 ^ 8 and 10 ^ 3, written in decimal: no one wants the exclusive or. */
static void check_power(const Token *t, const Token *first, int steps,
                        const Node *b)
{
    const char *base, *exponent;

    if (steps || first->kind != TK_NUM || first->next != t
        || b->kind != N_NUM || b->tok != t->next
        || b->tok->kind != TK_NUM || unevaluated)
        return;
    base = first->name->s;
    exponent = b->tok->name->s;
    if ((strcmp(base, "2") != 0 && strcmp(base, "10") != 0)
        || (exponent[0] == '0' && exponent[1]))
        return;
    if (base[0] == '2')
        error_at(t, "'^' is the exclusive or, and no power: write "
                 "'(long)1 << %s', or '0x2' if it is meant", exponent);
    else
        error_at(t, "'^' is the exclusive or, and no power: write '1e%s', or "
                 "'0xa' if it is meant", exponent);
}

static Node *binary(int min)
{
    Condition *chain;
    Node *a, *b;
    Token *t, *first;
    int kind, prec, left, steps;

    first = tok;
    a = cast_expr();
    left = 0;
    chain = NULL;
    for (steps = 0;; steps++) {
        t = tok;
        kind = binary_op(t->id, &prec);
        if (prec == 0 || prec < min) {
            top_op = left;
            nesting -= steps;
            return a;
        }
        deeper(t);
        tok = t->next;
        b = binary(prec + 1);
        if (prec >= 5 && prec <= 7)
            check_comparison(t, first, steps, a, b);
        else if (prec <= 2) {
            check_truths(t, first, steps, a, b);
            if (left != t->id)
                chain = add_condition(NULL, a, first, t, t->id);
            chain = add_condition(chain, b, t->next, tok, t->id);
        } else if (kind == N_XOR)
            check_power(t, first, steps, b);
        else if (kind == N_DIV && a == sized && !unevaluated
                 && b->kind == N_NUM && b->tok->id == K_SIZEOF)
            error_at(first, "this is the size of the pointer '%s', not of "
                     "an array: the division does not count elements",
                     sized_sym->name->s);
        if (!check_order(t, left))
            check_order(t, top_op);
        left = t->id;
        if (t->id == P_GT || t->id == P_GE)
            a = greater(kind, a, b, t);
        else
            a = new_binary(kind, a, b, t);
    }
}

Node *conditional(void)
{
    Node *c, *a, *b, *n;
    Token *t;
    Type *ty;

    c = binary(1);
    t = tok;
    if (t->id != P_QUEST)
        return c;
    tok = t->next;
    c = decay(c);
    if (!is_scalar(c->type)) {
        error_at(t, "condition of '?:' has type '%s'", type_name(c->type));
        c = bad(t);
    }
    c = truth(c, t);
    a = decay(expression());
    expect(P_COLON);
    deeper(t);
    b = decay(conditional());
    nesting--;
    if (enum_of(a->type) && a->type->en == b->type->en) {
        ty = a->type;
    } else if (is_arith(a->type) && is_arith(b->type)) {
        usual_conv(&a, &b);
        ty = a->type;
    } else if (a->type->kind == T_VOID && b->type->kind == T_VOID) {
        ty = ty_void;
    } else if ((is_record(a->type) || is_vector(a->type))
               && compatible(a->type, b->type)) {
        ty = a->type;
    } else {
        ty = common_ptr(a, b, 1);
        if (!ty) {
            n = bad_operands(a, b, t);
            if (is_slice(a->type) != is_slice(b->type))
                note_slice(is_slice(a->type) ? b : a, t);
            return n;
        }
        a = new_cast(a, ty, t);
        b = new_cast(b, ty, t);
    }
    if (is_const(c) && is_scalar(ty)) {
        n = (c->kind == N_NUM ? c->num != 0 : c->fnum != 0) ? a : b;
        return is_const(n) ? n : force_cast(n, ty, t);
    }
    if (is_wide(ty))
        return wide_cond(c, a, b, t);
    n = new_node(N_COND, ty, t);
    n->a = c;
    n->b = a;
    n->c = b;
    return n;
}

Node *assignment(void)
{
    Node *n, *r;
    Token *t;
    int kind;

    n = conditional();
    t = tok;
    bare_assign = NULL;
    if (t->id >= P_ASSIGN && t->id <= P_OREQ)
        effects++;
    switch (t->id) {
    case P_ASSIGN:
        tok = t->next;
        /* x =- 1 */
        if ((tok->id == P_MINUS || tok->id == P_PLUS) && !tok->space
            && tok->next->space)
            error_at(t, "'=%s' is not '%s=': write '%s=', or '= %s' with "
                     "the sign at its operand", tok->name->s, tok->name->s,
                     tok->name->s, tok->name->s);
        deeper(t);
        r = assignment();
        nesting--;
        bare_assign = t;
        n = as_place(n, t);
        if (!modifiable(n, t))
            return bad(t);
        if (n->kind == N_VAR && r->kind == N_VAR && n->sym == r->sym
            && r->tok == t->next && tok == r->tok->next && !unevaluated)
            error_at(t, "this assigns '%s' to itself", n->sym->name->s);
        return new_store(n, assign_conv(r, n->type, t, "assignment"), t);
    case P_MULEQ: kind = N_MUL; break;
    case P_DIVEQ: kind = N_DIV; break;
    case P_MODEQ: kind = N_MOD; break;
    case P_ADDEQ: kind = N_ADD; break;
    case P_SUBEQ: kind = N_SUB; break;
    case P_SHLEQ: kind = N_SHL; break;
    case P_SHREQ: kind = N_SHR; break;
    case P_ANDEQ: kind = N_AND; break;
    case P_XOREQ: kind = N_XOR; break;
    case P_OREQ: kind = N_OR; break;
    default:
        return n;
    }
    tok = t->next;
    deeper(t);
    r = assignment();
    nesting--;
    bare_assign = NULL;
    return op_assign(kind, n, r, t);
}

/* Report an expression from t on that has only a value, which is not used.
 * `before` and `errors` are the counts from before it. */
static void check_effect(const Node *n, Token *t, int before, int errors)
{
    const char *name;

    name = n->kind == N_COMMA && n->num ? n->tok->name->s
        : n->kind == N_CALL && n->a->kind == N_ADDR && n->a->a->kind == N_VAR
        && n->a->a->sym->no_discard ? n->a->a->sym->name->s : NULL;
    if (name && error_count == errors)
        error_at(t, "the result of '%s' is not used: write '(void)' before "
                 "the call if that is meant", name);
    if (error_count != errors || n->type->kind == T_VOID
        || (n->type->quals & Q_VOLATILE))
        return;
    if (effects != before) {
        /* something happens, but is its last step in vain?  `a == f();`
         * compares for nothing, and `*p++;` reads for nothing */
        switch (n->tok->kind == TK_PUNCT ? n->tok->id : 0) {
        case P_EQ:
            error_at(n->tok, "the result of '==' is not used: '=' assigns");
            break;
        case P_NE: case P_LT: case P_GT: case P_LE: case P_GE:
        case P_PLUS: case P_MINUS: case P_STAR: case P_SLASH: case P_PERCENT:
        case P_AND: case P_OR: case P_XOR: case P_SHL: case P_SHR:
        case P_NOT: case P_TILDE:
            if (n->kind != N_ASSIGN && n->kind != N_CALL)
                error_at(n->tok, "the result of '%s' is not used",
                         op_text(n->tok));
            break;
        }
        return;
    }
    if (n->type->kind == T_FUNC)
        error_at(t, "this does not call the function: write '()' after it");
    else
        error_at(t, "this has no effect: its value is not used");
}

/* Does the token begin a statement, and not an expression? */
int ends_expression(const Token *t)
{
    switch (t->id) {
    case P_RBRACE: case K_FOR: case K_IF: case K_ELSE: case K_WHILE:
    case K_DO: case K_RETURN: case K_SWITCH: case K_CASE: case K_DEFAULT:
    case K_BREAK: case K_CONTINUE: case K_GOTO: case K_DEFER:
        return 1;
    }
    return t->kind == TK_EOF || is_typename(t);
}

/* is_used: 1 if the value is, 2 if it is what a `return` gives, 0 if not,
 * -1 for a statement of its own */
static Node *expressions(int is_used)
{
    Node *n, *all;
    Token *t;
    int before, errors, steps;

    for (all = NULL, steps = 0;; all = discard(all), steps++) {
        t = tok;
        before = effects;
        errors = error_count;
        n = assignment();
        /* `x = 1,` and a line of its own after it: the `,` is taken for
         * the `;` that it should be, and so it is after `return x`.
         * Between brackets, or in the parts of a `for`, only if a
         * statement begins after it. */
        if (tok->id == P_COMMA && tok->next->bol
            && (is_used < 0 || is_used == 2 || ends_expression(tok->next))) {
            error_at(tok, "this ',' ends the line, but not the statement: "
                     "is ';' meant?");
            if (ends_expression(tok->next))
                tok->id = P_SEMI;
        }
        /* an assignment whose value goes nowhere, for check_unused */
        if ((tok->id == P_COMMA || is_used <= 0) && n->kind == N_ASSIGN
            && n->tok->id == P_ASSIGN && n->a->kind == N_VAR)
            n->a->sym->stored++;
        /* not before what cannot follow: that is the error to report */
        if (tok->id == P_COMMA
            || (is_used <= 0 && (tok->id == P_SEMI || tok->id == P_RPAREN))) {
            check_effect(n, t, before, errors);
            /* `f((a, b)`: with a `(` too many the arguments are operands
             * of a `,`, and what the call says of its one argument
             * follows from that */
            if (is_used > 0 && error_count != errors)
                poison_part();
        }
        all = all ? new_comma(all, decay(n)) : n;
        if (!accept(P_COMMA)) {
            nesting -= steps;
            return all;
        }
        deeper(t);
        all = decay(all);
    }
}

Node *expression(void)
{
    return expressions(1);
}

Node *returned_expression(void)
{
    return expressions(2);
}

Node *effect_expression(void)
{
    return discard(decay(expressions(0)));
}

/* The expression that is a statement. */
Node *statement_expression(void)
{
    return discard(decay(expressions(-1)));
}

void check_condition(void)
{
    if (bare_assign)
        error_at(bare_assign, "'=' assigns: write '==' to compare, or "
                 "another pair of parentheses to assign");
}

/* Does the pointer n lead to an object that ends with the function? */
/* Is n a slice that was made here of something local? */
int is_local_slice(const Node *n)
{
    if (n->kind == N_COMMA)
        return is_local_slice(n->a) || is_local_slice(n->b);
    return n->kind == N_ASSIGN && n->a->kind == N_MEMBER
        && n->a->mem->offset == 0 && n->b->type->kind == T_PTR
        && is_slice(n->a->a->type) && is_local_address(n->b);
}

int is_local_address(const Node *n)
{
    switch (n->kind) {
    case N_CAST:
        return n->a->type->kind == T_PTR && is_local_address(n->a);
    case N_ADD:
    case N_SUB:
        return n->a->type->kind == T_PTR && is_local_address(n->a);
    case N_COMMA:
        return is_local_address(n->b);
    case N_COND:
        return is_local_address(n->b) || is_local_address(n->c);
    case N_ADDR:
        for (n = n->a; n->kind == N_MEMBER; n = n->a)
            ;
        if (n->kind == N_DEREF)
            return is_local_address(n->a);
        return n->kind == N_VAR && n->sym->is_local;
    }
    return 0;
}

Node *condition(const char *what)
{
    Node *n;
    Token *t;

    t = expect(P_LPAREN);
    n = decay(expression());
    check_condition();
    expect(P_RPAREN);
    if (!is_scalar(n->type)) {
        error_at(t, "%s condition has type '%s'", what, type_name(n->type));
        if (is_vector(n->type))
            note_at(t, "'vector_signs(v)' has a bit for each element: it is "
                    "not 0 if one is true, and %d if all are",
                    (1 << n->type->len) - 1);
        n = bad(t);
    }
    return truth(n, t);
}

void check_overflow(Node *n)
{
    if (is_const(n) && n->overflow)
        error_at(n->tok, "overflow in constant expression");
}

long const_int(const char *what)
{
    Node *n;
    Token *t;

    t = tok;
    n = conditional();
    if (n->kind == N_VAR)
        n = decay(n);
    if (is_wide_const(n) && wide_fits(n, ty_long))
        n = new_cast(n, ty_long, t);
    if (n->kind != N_NUM || !is_integer(n->type)) {
        error_at(t, "%s is not an integer constant expression", what);
        if (strcmp(what, "array size") == 0 && is_integer(n->type)
            && n->kind != N_NUM && !is_wide_const(n))
            note_at(t, "the number of elements is known when the program "
                    "is compiled: for one that is found when it runs, "
                    "there is 'malloc'");
        return 1;
    }
    check_overflow(n);
    return n->num;
}
