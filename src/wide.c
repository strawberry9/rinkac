/* wide.c - __int128 and unsigned __int128
 *
 * A value of these types is a pair of 64-bit halves, and an operation on them
 * is taken apart here into operations on the halves.  The rest of the compiler
 * only stores, copies and passes them, as it does with a struct of two
 * integers.  N_PAIR is such a value: `a` is evaluated first, for its effects,
 * and may be NULL; b and c, which have none, are the halves.  It has an
 * object, `sym`, for when its value is needed in memory. */
#include <string.h>
#include "cc.h"

/* The low and the high half of an object. */
static Member half[2];

static Node *pair(Node *pre, Node *low, Node *high, Type *ty, Token *t)
{
    Node *n;

    n = new_node(N_PAIR, ty, t);
    n->a = pre;
    n->b = low;
    n->c = high;
    if (cur_func && !(low->kind == N_NUM && high->kind == N_NUM
                      && unevaluated))
        n->sym = new_temp(ty);
    return n;
}

static Node *number(unsigned long low, unsigned long high, Type *ty,
                    Token *t)
{
    return pair(NULL, new_num((long)low, ty_ulong, t),
                new_num((long)high, ty_ulong, t), ty, t);
}

int is_wide_const(const Node *n)
{
    return n->kind == N_PAIR && !n->a && n->b->kind == N_NUM
        && n->c->kind == N_NUM;
}

/* Does the constant n have the same value in the integer type `to`? */
int wide_fits(const Node *n, const Type *to)
{
    unsigned long low, high;
    int bits;

    low = (unsigned long)n->b->num;
    high = (unsigned long)n->c->num;
    if (to->kind == T_BOOL || is_wide(to) || !is_integer(to))
        return 1;
    bits = (int)type_size(to) * 8 - !is_unsigned(to);
    if (high == ~0UL && !is_unsigned(n->type))      /* negative */
        return (long)low < 0 && (is_unsigned(to)
                                 || (long)low
                                 >= -1L - (long)(~0UL >> (64 - bits)));
    return high == 0 && (bits == 64 || low >> bits == 0);
}

/* The same constant again, as each has its own object. */
Node *wide_again(const Node *n, Token *t)
{
    return number((unsigned long)n->b->num, (unsigned long)n->c->num,
                  unqual(n->type), t);
}

Node *then(Node *pre, Node *n)
{
    return !pre ? n : !n ? pre : new_comma(pre, n);
}

static Node *half_of(Node *object, int which, Token *t)
{
    Node *n;

    half[which].type = ty_ulong;
    half[which].offset = which * 8;
    n = new_node(N_MEMBER, qualified(ty_ulong, object->type->quals), t);
    n->a = object;
    n->mem = &half[which];
    return n;
}

/* A value that can be used more than once. */
Node *keep_value(Node *n, Node **pre, Token *t)
{
    Sym *s;

    if (n->kind == N_NUM || (n->kind == N_VAR && !n->sym->name))
        return n;
    s = new_temp(unqual(n->type));
    *pre = then(*pre, new_store(new_var(s, t), n, t));
    return new_var(s, t);
}

/* Take a wide value apart.  *pre gets what comes before the halves. */
static void split(Node *n, Node **pre, Node **low, Node **high)
{
    Token *t;
    Node *set;

    t = n->tok;
    while (n->kind == N_COMMA) {
        *pre = then(*pre, n->a);
        n = n->b;
    }
    if (n->kind == N_PAIR) {
        *pre = then(*pre, n->a);
        *low = n->b;
        *high = n->c;
        return;
    }
    if (n->kind == N_CALL) {          /* it leaves its result there */
        *pre = then(*pre, n);
        n = new_var(n->sym, t);
    } else if (n->kind == N_VAR || n->kind == N_MEMBER
               || n->kind == N_DEREF) {
        n = reusable(n, &set);
        *pre = then(*pre, set);
    }
    *low = keep_value(half_of(n, 0, t), pre, t);
    *high = keep_value(half_of(n, 1, t), pre, t);
}

/* ---- constants ---- */

typedef struct Wide {
    unsigned long low, high;
} Wide;

static Wide value_of(const Node *n)
{
    Wide w;

    w.low = (unsigned long)n->b->num;
    w.high = (unsigned long)n->c->num;
    return w;
}

static Wide shifted(Wide a, long by, int left, int sign)
{
    Wide r;
    unsigned long fill;

    fill = sign && a.high >> 63 ? ~0UL : 0;
    if (by == 0)
        return a;
    if (left) {
        r.high = by >= 64 ? a.low << (by - 64)
            : a.high << by | a.low >> (64 - by);
        r.low = by >= 64 ? 0 : a.low << by;
    } else {
        r.low = by == 64 ? a.high : by > 64
            ? a.high >> (by - 64) | fill << (128 - by)
            : a.low >> by | a.high << (64 - by);
        r.high = by >= 64 ? fill : a.high >> by | fill << (64 - by);
    }
    return r;
}

static Wide sum(Wide a, Wide b)
{
    a.low += b.low;
    a.high += b.high + (a.low < b.low);
    return a;
}

static Wide negative(Wide a)
{
    a.low = -a.low;
    a.high = ~a.high + (a.low == 0);
    return a;
}

static int less(Wide a, Wide b, int sign)
{
    if (a.high != b.high)
        return sign ? (long)a.high < (long)b.high : a.high < b.high;
    return a.low < b.low;
}

static Wide product(Wide a, Wide b)
{
    Wide r;
    int i;

    r.low = r.high = 0;
    for (i = 127; i >= 0; i--) {
        r = shifted(r, 1L, 1, 0);
        if ((i > 63 ? b.high >> (i - 64) : b.low >> i) & 1)
            r = sum(r, a);
    }
    return r;
}

static Wide quotient(Wide a, Wide b, int sign, int remainder)
{
    Wide q, r;
    int i, minus_a, minus_b;

    minus_a = sign && a.high >> 63;
    minus_b = sign && b.high >> 63;
    if (minus_a)
        a = negative(a);
    if (minus_b)
        b = negative(b);
    q.low = q.high = r.low = r.high = 0;
    for (i = 127; i >= 0; i--) {
        int over;

        over = r.high >> 63 != 0;
        r = shifted(r, 1L, 1, 0);
        r.low |= (i > 63 ? a.high >> (i - 64) : a.low >> i) & 1;
        q = shifted(q, 1L, 1, 0);
        if (over || !less(r, b, 0)) {
            r = sum(r, negative(b));
            q.low |= 1;
        }
    }
    if (remainder)
        return minus_a ? negative(r) : r;
    return minus_a != minus_b ? negative(q) : q;
}

static Node *fold(int kind, Wide a, Wide b, Type *ty, Token *t)
{
    int sign;

    sign = !is_unsigned(ty);
    switch (kind) {
    case N_ADD: a = sum(a, b); break;
    case N_SUB: a = sum(a, negative(b)); break;
    case N_MUL: a = product(a, b); break;
    case N_DIV: a = quotient(a, b, sign, 0); break;
    case N_MOD: a = quotient(a, b, sign, 1); break;
    case N_AND: a.low &= b.low; a.high &= b.high; break;
    case N_OR: a.low |= b.low; a.high |= b.high; break;
    case N_XOR: a.low ^= b.low; a.high ^= b.high; break;
    case N_LT: return new_num((long)less(a, b, sign), ty_int, t);
    case N_LE: return new_num((long)!less(b, a, sign), ty_int, t);
    case N_EQ:
    case N_NE:
        return new_num((long)((a.low == b.low && a.high == b.high)
                              == (kind == N_EQ)), ty_int, t);
    }
    return number(a.low, a.high, ty, t);
}

/* ---- operations ---- */

/* A call of a function in std::runtime::wide. */
static Node *helper(const char *name, Type *ty, Node *args, Token *t)
{
    Node *n;

    n = new_node(N_CALL, ty, t);
    n->a = decay(parse_in(std_mod, name, t));
    n->b = args;
    if (is_block(ty))
        n->sym = new_temp(ty);
    return n;
}

/* Store the last 128 bits of a + b, a - b or a * b in the unsigned __int128
 * v.  Is that the exact result, as an __int128 or an unsigned __int128 like
 * `to`? */
Node *checked_wide(int what, Node *a, Node *b, const Type *to, Sym *v,
                   Token *t)
{
    Node *n;
    Type *all;
    int signs;

    signs = !is_unsigned(a->type) + 2 * !is_unsigned(b->type)
        + 4 * !is_unsigned(to);
    all = ty_basic[T_U128];
    a = new_cast(a, all, t);
    a->next = new_cast(b, all, t);
    n = a->next->next = new_num((long)signs, ty_int, t);
    n->next = new_node(N_ADDR, ptr_to(all), t);
    n->next->a = new_var(v, t);
    return helper(what == K_CHECKED_ADD ? "std::runtime::wide::exact_sum"
                  : what == K_CHECKED_SUB
                  ? "std::runtime::wide::exact_difference"
                  : "std::runtime::wide::exact_product", ty_bool, a, t);
}

static Node *op(int kind, Node *a, Node *b, Token *t)
{
    return new_binary(kind, a, b, t);
}

static Node *as_signed(Node *n, Token *t)
{
    return new_cast(n, ty_long, t);
}

static Node *cond(Node *c, Node *a, Node *b, Type *ty, Token *t)
{
    Node *n;

    if (c->kind == N_NUM)
        return c->num ? a : b;
    n = new_node(N_COND, ty, t);
    n->a = c;
    n->b = a;
    n->c = b;
    return n;
}

static Node *multiply(Node *pre, Node **a, Node **b, Type *ty, Token *t)
{
    Asm *m;
    Node *low, *high, *n;

    m = new_asm();
    asm_line(m, "mulq %rcx", 9, t);
    asm_in(m, a[0], 1);
    asm_in(m, b[0], 2);
    low = asm_out(m, ty_ulong, 1, t);
    high = asm_out(m, ty_ulong, 3, t);
    n = asm_node(m, t);
    high = op(N_ADD, high, op(N_ADD, op(N_MUL, a[0], b[1], t),
                              op(N_MUL, a[1], b[0], t), t), t);
    return pair(then(pre, n), low, high, ty, t);
}

/* A shift by a number that is not known.  Two shifts take care of 0, because
 * no register can be shifted by 64. */
static Node *shift(int kind, Node *pre, Node **a, Node *by, Type *ty,
                   Token *t)
{
    Node *large, *near, *far, *moved, *fill, *rest;
    int left;

    left = kind == N_SHL;
    by = keep_value(new_cast(by, ty_int, t), &pre, t);
    large = keep_value(op(N_AND, by, new_num(64L, ty_int, t), t), &pre, t);
    by = keep_value(op(N_AND, by, new_num(63L, ty_int, t), t), &pre, t);
    near = a[!left];                  /* it loses bits, far gets them */
    far = a[left];
    fill = new_num(0L, ty_ulong, t);
    if (left || is_unsigned(ty)) {
        moved = op(kind, near, by, t);
    } else {
        moved = new_cast(op(kind, as_signed(near, t), by, t), ty_ulong, t);
        fill = new_cast(op(kind, as_signed(near, t), new_num(63L, ty_int, t),
                           t), ty_ulong, t);
    }
    moved = keep_value(moved, &pre, t);
    rest = op(left ? N_SHR : N_SHL,
              op(left ? N_SHR : N_SHL, near, new_num(1L, ty_int, t), t),
              op(N_XOR, by, new_num(63L, ty_int, t), t), t);
    rest = op(N_OR, op(kind, far, by, t), rest, t);
    near = cond(large, fill, moved, ty_ulong, t);
    far = cond(large, moved, rest, ty_ulong, t);
    return left ? pair(pre, near, far, ty, t) : pair(pre, far, near, ty, t);
}

/* a and b have the same type, except for a shift, where b is an integer of
 * any size.  A comparison is an int. */
Node *wide_binary(int kind, Node *a, Node *b, Token *t)
{
    Node *pre, *x[2], *y[2], *low, *high, *n;
    Type *ty;
    int sign;

    ty = a->type;
    sign = !is_unsigned(ty);
    pre = NULL;
    split(a, &pre, &x[0], &x[1]);
    if (kind == N_SHL || kind == N_SHR) {
        if (b->kind == N_NUM && is_wide_const(a)) {
            Wide w;

            w = shifted(value_of(a), b->num, kind == N_SHL, sign);
            return number(w.low, w.high, ty, t);
        }
        x[0] = keep_value(x[0], &pre, t);
        x[1] = keep_value(x[1], &pre, t);
        return shift(kind, pre, x, b, ty, t);
    }
    split(b, &pre, &y[0], &y[1]);
    if (kind == N_DIV || kind == N_MOD) {
        if (is_wide_const(b) && !(b->b->num | b->c->num)) {
            error_at(t, "division by zero");
            return a;
        }
    }
    if (is_wide_const(a) && is_wide_const(b))
        return fold(kind, value_of(a), value_of(b), ty, t);
    if (kind == N_DIV || kind == N_MOD) {
        /* arguments are computed in no fixed order, so pre comes first */
        a = pair(NULL, x[0], x[1], ty, t);
        a->next = pair(NULL, y[0], y[1], ty, t);
        a = helper(kind == N_DIV ? sign ? "std::runtime::wide::quotient"
                   : "std::runtime::wide::unsigned_quotient"
                   : sign ? "std::runtime::wide::remainder"
                   : "std::runtime::wide::unsigned_remainder", ty, a, t);
        return then(pre, a);
    }
    if (kind != N_AND && kind != N_OR && kind != N_XOR) {
        x[0] = keep_value(x[0], &pre, t);
        x[1] = keep_value(x[1], &pre, t);
        y[0] = keep_value(y[0], &pre, t);
        y[1] = keep_value(y[1], &pre, t);
    }
    switch (kind) {
    case N_ADD:
        low = keep_value(op(N_ADD, x[0], y[0], t), &pre, t);
        high = op(N_ADD, op(N_ADD, x[1], y[1], t), op(N_LT, low, y[0], t),
                  t);
        return pair(pre, low, high, ty, t);
    case N_SUB:
        high = op(N_SUB, op(N_SUB, x[1], y[1], t), op(N_LT, x[0], y[0], t),
                  t);
        return pair(pre, op(N_SUB, x[0], y[0], t), high, ty, t);
    case N_MUL:
        return multiply(pre, x, y, ty, t);
    case N_AND: case N_OR: case N_XOR:
        return pair(pre, op(kind, x[0], y[0], t), op(kind, x[1], y[1], t),
                    ty, t);
    case N_EQ: case N_NE:
        n = op(kind, op(N_OR, op(N_XOR, x[0], y[0], t),
                        op(N_XOR, x[1], y[1], t), t),
               new_num(0L, ty_ulong, t), t);
        return then(pre, n);
    }
    /* the high halves decide, unless they are equal */
    low = op(kind, x[0], y[0], t);
    high = sign ? op(N_LT, as_signed(x[1], t), as_signed(y[1], t), t)
        : op(N_LT, x[1], y[1], t);
    n = cond(op(N_EQ, x[1], y[1], t), low, high, ty_int, t);
    return then(pre, n);
}

Node *wide_not(Node *n, Token *t)
{
    Node *ones;

    ones = number(~0UL, ~0UL, n->type, t);
    return wide_binary(N_XOR, n, ones, t);
}

static Node *from_float(Node *n, Type *ty, Token *t)
{
    long double f;
    Wide w;

    if (n->kind == N_FNUM) {
        f = n->fnum < 0 ? -n->fnum : n->fnum;
        if (f < 340282366920938463463374607431768211456.0L) {
            w.high = (unsigned long)(f / 18446744073709551616.0L);
            w.low = (unsigned long)(f - w.high * 18446744073709551616.0L);
            if (n->fnum < 0)
                w = negative(w);
            return number(w.low, w.high, ty, t);
        }
    }
    return helper(is_unsigned(ty) ? "std::runtime::wide::to_unsigned"
                  : "std::runtime::wide::to_signed", ty, new_cast(n, ty_double, t),
                  t);
}

/* Convert n to type, one of which is wide and neither bool or void. */
Node *wide_cast(Node *n, Type *type, Token *t)
{
    Node *pre, *low, *high;
    long double f;

    if (!is_wide(n->type)) {
        if (is_floating(n->type))
            return from_float(n, type, t);
        if (n->type->kind == T_PTR || is_unsigned(n->type)) {
            low = new_cast(n, ty_ulong, t);
            high = new_num(0L, ty_ulong, t);
            pre = NULL;
        } else {
            pre = NULL;
            low = keep_value(new_cast(n, ty_long, t), &pre, t);
            high = new_cast(op(N_SHR, low, new_num(63L, ty_int, t), t),
                            ty_ulong, t);
            low = new_cast(low, ty_ulong, t);
        }
        if (low->kind != N_NUM)       /* n may have effects */
            low = keep_value(low, &pre, t);
        return pair(pre, low, high, type, t);
    }
    pre = NULL;
    split(n, &pre, &low, &high);
    if (is_wide(type))
        return pair(pre, low, high, type, t);
    if (!is_floating(type))
        return then(pre, new_cast(low, type, t));
    if (is_wide_const(n) && type->kind == T_DOUBLE) {
        Wide w;

        w = value_of(n);
        if (w.high == 0 || (!is_unsigned(n->type) && w.high == ~0UL
                            && w.low >> 63)) {
            f = w.high ? (long double)(long)w.low : (long double)w.low;
            return new_fnum(f, type, t);
        }
    }
    n = pair(pre, low, high, n->type, t);
    return new_cast(helper(is_unsigned(n->type)
                           ? type->kind == T_FLOAT ? "std::runtime::wide::unsigned_f32"
                           : "std::runtime::wide::unsigned_f64"
                           : type->kind == T_FLOAT ? "std::runtime::wide::signed_f32"
                           : "std::runtime::wide::signed_f64",
                           type->kind == T_FLOAT ? ty_float : ty_double, n,
                           t), type, t);
}

Node *wide_store(Node *lhs, Node *rhs, Token *t)
{
    Node *pre, *low, *high, *set;

    lhs = reusable(lhs, &pre);
    split(rhs, &pre, &low, &high);
    low = keep_value(low, &pre, t);
    high = keep_value(high, &pre, t);
    set = new_comma(new_store(half_of(lhs, 0, t), low, t),
                    new_store(half_of(lhs, 1, t), high, t));
    return pair(then(pre, set), low, high, unqual(lhs->type), t);
}

/* c ? a : b */
Node *wide_cond(Node *c, Node *a, Node *b, Token *t)
{
    Node *arm[2], *low, *high, *set[2], *pre, *l, *h, *n;
    int i;

    arm[0] = a;
    arm[1] = b;
    low = new_var(new_temp(ty_ulong), t);
    high = new_var(new_temp(ty_ulong), t);
    for (i = 0; i < 2; i++) {
        pre = NULL;
        split(arm[i], &pre, &l, &h);
        n = new_comma(new_store(low, l, t), new_store(high, h, t));
        set[i] = new_cast(then(pre, n), ty_void, t);
    }
    n = new_node(N_COND, ty_void, t);
    n->a = c;
    n->b = set[0];
    n->c = set[1];
    return pair(n, low, high, unqual(a->type), t);
}

/* What printf prints with %s for a wide integer: c is one of its
 * conversions, or 'v'. */
Node *wide_text(Node *n, int c, Token *t)
{
    Node *buf;
    int sign;

    sign = !is_unsigned(n->type) && (c == 'd' || c == 'v');
    buf = decay(new_var(new_temp(array_of(ty_uchar, 130L)), t));
    n->next = NULL;
    buf->next = n = new_cast(n, ty_basic[T_U128], t);
    n->next = new_num((long)(c == 'x' || c == 'X' ? 16 : c == 'o' ? 8
                             : c == 'b' ? 2 : 10), ty_int, t);
    n->next->next = new_num((long)sign, ty_int, t);
    n->next->next->next = new_num((long)(c == 'X'), ty_int, t);
    return helper("std::runtime::names::wide_text", ptr_to(ty_uchar), buf, t);
}
