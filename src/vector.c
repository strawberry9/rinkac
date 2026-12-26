/* vector.c - vectors
 *
 * A vector is 16 bytes of numbers of one type, which an SSE register holds,
 * and an operator on vectors is one instruction of SSE2 on all its elements,
 * or a few.  Here the operators are taken apart into these instructions.
 * N_PACKED is one of them: the low 8 bits of `num` say which, and the bits
 * above them are the number that some have in them.  a and b are its
 * operands; b is NULL if it has one.  An operand or the result can also be a
 * number: a `float` or a `double` is the lowest element of a register, an
 * integer is in a general register.  The node has an object, `sym`, for when
 * its value is needed in memory.
 *
 * The code generators only load, store and pass vectors, and write the
 * instruction of an N_PACKED. */
#include <stdio.h>
#include <string.h>
#include "cc.h"

/* The forms are those of the assembler, where the result comes last. */
static const Packed list[] = {
    /* op b, a */
    {"addps", PK_TWO}, {"subps", PK_TWO}, {"mulps", PK_TWO},
    {"divps", PK_TWO}, {"addpd", PK_TWO}, {"subpd", PK_TWO},
    {"mulpd", PK_TWO}, {"divpd", PK_TWO}, {"xorps", PK_TWO},
    {"paddb", PK_TWO}, {"paddw", PK_TWO}, {"paddd", PK_TWO},
    {"paddq", PK_TWO}, {"psubb", PK_TWO}, {"psubw", PK_TWO},
    {"psubd", PK_TWO}, {"psubq", PK_TWO}, {"pmullw", PK_TWO},
    {"pmuludq", PK_TWO}, {"pand", PK_TWO}, {"por", PK_TWO},
    {"pxor", PK_TWO}, {"pcmpeqb", PK_TWO}, {"pcmpeqw", PK_TWO},
    {"pcmpeqd", PK_TWO}, {"pcmpgtb", PK_TWO}, {"pcmpgtw", PK_TWO},
    {"pcmpgtd", PK_TWO}, {"psllw", PK_TWO}, {"pslld", PK_TWO},
    {"psllq", PK_TWO}, {"psrlw", PK_TWO}, {"psrld", PK_TWO},
    {"psrlq", PK_TWO}, {"psraw", PK_TWO}, {"psrad", PK_TWO},
    {"punpckldq", PK_TWO}, {"pandn", PK_TWO}, {"packsswb", PK_TWO},
    {"minps", PK_TWO}, {"maxps", PK_TWO}, {"minpd", PK_TWO},
    {"maxpd", PK_TWO}, {"pminub", PK_TWO}, {"pmaxub", PK_TWO},
    {"pminsw", PK_TWO}, {"pmaxsw", PK_TWO}, {"cmpeqps", PK_TWO}, {"cmpltps", PK_TWO},
    {"cmpleps", PK_TWO}, {"cmpneqps", PK_TWO}, {"cmpeqpd", PK_TWO},
    {"cmpltpd", PK_TWO}, {"cmplepd", PK_TWO}, {"cmpneqpd", PK_TWO},
    /* op $n, a */
    {"psllw", PK_SELF}, {"pslld", PK_SELF}, {"psllq", PK_SELF},
    {"psrlw", PK_SELF}, {"psrld", PK_SELF}, {"psrlq", PK_SELF},
    {"psraw", PK_SELF}, {"psrad", PK_SELF},
    /* op a, result */
    {"movd", PK_ONE}, {"movq", PK_ONE}, {"sqrtps", PK_ONE},
    {"sqrtpd", PK_ONE}, {"movmskps", PK_ONE}, {"movmskpd", PK_ONE},
    {"pmovmskb", PK_ONE}, {"cvtdq2ps", PK_ONE}, {"cvtdq2pd", PK_ONE},
    {"cvttps2dq", PK_ONE}, {"cvtps2pd", PK_ONE}, {"cvttpd2dq", PK_ONE},
    {"cvtpd2ps", PK_ONE},
    /* op $n, a, result */
    {"pshufd", PK_ONE | PK_IMM}, {"pextrw", PK_ONE | PK_IMM}
};

const Packed *packed_op(long num)
{
    return &list[num & 255];
}

static Node *packed(const char *name, int form, long n, Node *a, Node *b,
                    Type *ty, Token *t)
{
    Node *r;
    int k;

    for (k = 0; strcmp(list[k].name, name) != 0 || list[k].form != form; k++)
        ;
    r = new_node(N_PACKED, ty, t);
    r->num = k | n << 8;
    r->a = a;
    r->b = b;
    if (is_vector(ty) && cur_func)
        r->sym = new_temp(ty);
    return r;
}

/* The instruction for elements of v's type: its name ends with their size,
 * or with ps or pd if they are not integers. */
static const char *sized(const char *stem, const Type *v)
{
    static char name[16];

    sprintf(name, "%s%s", stem, v->base->kind == T_FLOAT ? "ps"
            : v->base->kind == T_DOUBLE ? "pd" : type_size(v->base) == 1
            ? "b" : type_size(v->base) == 2 ? "w"
            : type_size(v->base) == 4 ? "d" : "q");
    return name;
}

static Node *two(const char *stem, Node *a, Node *b, Token *t)
{
    return packed(sized(stem, a->type), PK_TWO, 0L, a, b, a->type, t);
}

static Node *exclusive_or(Node *a, Node *b, Token *t)
{
    return packed("pxor", PK_TWO, 0L, a, b, a->type, t);
}

/* The vector of type v in which every element is the number n, which has
 * the type of one. */
Node *vector_spread(Node *n, Type *v, Token *t)
{
    long size;

    size = type_size(v->base);
    if (is_floating(v->base))
        return packed("pshufd", PK_ONE | PK_IMM, size == 4 ? 0L : 0x44L, n,
                      NULL, v, t);
    if (size == 8)
        return packed("pshufd", PK_ONE | PK_IMM, 0x44L,
                      packed("movq", PK_ONE, 0L, n, NULL, v, t), NULL, v, t);
    if (size < 4) {
        /* as many of it as 32 bits hold */
        n = new_cast(n, size == 1 ? ty_uchar : ty_basic[T_USHORT], t);
        n = new_binary(N_MUL, new_cast(n, ty_uint, t),
                       new_num(size == 1 ? 0x01010101L : 0x00010001L,
                               ty_uint, t), t);
    }
    return packed("pshufd", PK_ONE | PK_IMM, 0L,
                  packed("movd", PK_ONE, 0L, n, NULL, v, t), NULL, v, t);
}

/* The vector of integers that a comparison of two of type v gives: each
 * element is -1 where it holds and 0 where not. */
static Type *truths(const Type *v)
{
    static const int kinds[] = {T_SCHAR, T_SHORT, 0, T_INT, 0, 0, 0, T_LONG};

    return vector_of(ty_basic[kinds[type_size(v->base) - 1]], v->len);
}

/* n with all its bits the other way; its elements are integers. */
static Node *inverted(Node *n, Token *t)
{
    return exclusive_or(n, vector_spread(new_num(-1L, n->type->base, t), n->type,
                                 t), t);
}

/* The value of n in an object: *pre, which is evaluated first, puts it
 * there. */
static Node *kept(Node *n, Node **pre, Token *t)
{
    Sym *s;
    Node *set;

    s = new_temp(n->type);
    set = new_store(new_var(s, t), n, t);
    *pre = *pre ? new_comma(*pre, set) : set;
    return new_var(s, t);
}

/* SSE2 multiplies the even elements of 32 bits to 64: so twice, the second
 * time with the odd ones in the even places, and the low halves of the four
 * products side by side. */
static Node *multiply(Node *a, Node *b, Token *t)
{
    Node *pre, *low, *high;
    Type *v;

    if (!cur_func)
        return a;
    v = a->type;
    pre = NULL;
    a = kept(a, &pre, t);
    b = kept(b, &pre, t);
    low = packed("pmuludq", PK_TWO, 0L, a, b, v, t);
    high = packed("pmuludq", PK_TWO, 0L,
                  packed("psrlq", PK_SELF, 32L, a, NULL, v, t),
                  packed("psrlq", PK_SELF, 32L, b, NULL, v, t), v, t);
    low = packed("pshufd", PK_ONE | PK_IMM, 8L, low, NULL, v, t);
    high = packed("pshufd", PK_ONE | PK_IMM, 8L, high, NULL, v, t);
    return new_comma(pre, packed("punpckldq", PK_TWO, 0L, low, high, v, t));
}

static Node *shift(int kind, Node *a, Node *b, Token *t)
{
    Type *v;
    long bits;
    const char *stem;

    v = a->type;
    bits = type_size(v->base) * 8;
    if (!is_integer(v->base) || !is_integer(b->type)) {
        error_at(t, "'%s' shifts the integers of a vector by an integer, "
                 "not '%s' by '%s'", t->name->s, type_name(a->type),
                 type_name(b->type));
        return a;
    }
    stem = kind == N_SHL ? "psll" : is_unsigned(v->base) ? "psrl" : "psra";
    if (bits == 8 || (bits == 64 && stem[3] == 'a')) {
        error_at(t, "SSE2 has no instruction for '%s' of elements of type "
                 "'%s'", t->name->s, type_name(v->base));
        return a;
    }
    if (b->kind == N_NUM) {
        if (b->num < 0 || b->num >= bits) {
            error_at(t, "'%s' has %ld bits and cannot be shifted by %ld",
                     type_name(v->base), bits, b->num);
            return a;
        }
        return packed(sized(stem, v), PK_SELF, b->num, a, NULL, v, t);
    }
    b = packed("movd", PK_ONE, 0L, new_cast(b, ty_int, t), NULL, v, t);
    return two(stem, a, b, t);
}

static Node *compare(int kind, Node *a, Node *b, Token *t)
{
    Type *v, *r;
    Node *sign, *n;

    v = a->type;
    r = truths(v);
    if (is_floating(v->base))
        return packed(sized(kind == N_EQ ? "cmpeq" : kind == N_LT ? "cmplt"
                            : kind == N_LE ? "cmple" : "cmpneq", v), PK_TWO,
                      0L, a, b, r, t);
    if (type_size(v->base) == 8) {
        error_at(t, "SSE2 has no instruction that compares elements of 64 "
                 "bits");
        return a;
    }
    if (kind == N_EQ || kind == N_NE) {
        n = packed(sized("pcmpeq", v), PK_TWO, 0L, a, b, r, t);
        return kind == N_EQ ? n : inverted(n, t);
    }
    if (is_unsigned(v->base)) {
        /* without their highest bits they compare as with a sign */
        sign = new_num(1L << (type_size(v->base) * 8 - 1), v->base, t);
        a = exclusive_or(a, vector_spread(sign, v, t), t);
        b = exclusive_or(b, vector_spread(sign, v, t), t);
    }
    /* a < b is b > a, and a <= b is not a > b; a comes first all the same */
    if (kind == N_LE)
        return inverted(packed(sized("pcmpgt", v), PK_TWO, 0L, a, b, r, t),
                        t);
    if (!has_effects(a) && !has_effects(b))
        return packed(sized("pcmpgt", v), PK_TWO, 0L, b, a, r, t);
    n = NULL;
    a = kept(a, &n, t);
    return new_comma(n, packed(sized("pcmpgt", v), PK_TWO, 0L, b, a, r, t));
}

/* One of *a and *b is a vector, and the other is one of its type, or a
 * number, which is taken for each element.  Returns whether that is so,
 * after it has made a vector of the number. */
static int same_type(Node **a, Node **b, Token *t)
{
    Type *v;
    int errors;

    v = is_vector((*a)->type) ? (*a)->type : (*b)->type;
    errors = error_count;
    if (is_arith((*a)->type))
        *a = vector_spread(assign_conv(*a, v->base, t, "the operation on a "
                                       "vector"), v, t);
    else if (is_arith((*b)->type))
        *b = vector_spread(assign_conv(*b, v->base, t, "the operation on a "
                                       "vector"), v, t);
    if (error_count != errors)
        return 0;
    if (is_vector((*a)->type) && is_vector((*b)->type)
        && compatible((*a)->type, (*b)->type))
        return 1;
    error_at(t, "invalid operands to '%s' ('%s' and '%s')", t->name->s,
             type_name((*a)->type), type_name((*b)->type));
    if (is_vector((*a)->type) && is_vector((*b)->type))
        note_at(t, "the operands are vectors of one type: a cast to it, "
                "'(%s)', gives the other the type and leaves its bits",
                type_name((*a)->type));
    return 0;
}

/* a and b are not arrays, and one of them is a vector. */
Node *vector_binary(int kind, Node *a, Node *b, Token *t)
{
    Type *v;

    v = is_vector(a->type) ? a->type : b->type;
    if (kind == N_SHL || kind == N_SHR)
        return is_vector(a->type) ? shift(kind, a, b, t)
            : shift(kind, b, a, t);
    if (kind == N_ANDAND || kind == N_OROR) {
        error_at(t, "'%s' is for two truths, and a vector is many: '%c' "
                 "is for the bits of each element", t->name->s,
                 t->name->s[0]);
        return new_num(0L, ty_int, t);
    }
    if (!same_type(&a, &b, t))
        return is_vector(a->type) ? a : b;
    switch (kind) {
    case N_ADD:
        return two(is_floating(v->base) ? "add" : "padd", a, b, t);
    case N_SUB:
        return two(is_floating(v->base) ? "sub" : "psub", a, b, t);
    case N_MUL:
        if (is_floating(v->base))
            return two("mul", a, b, t);
        if (type_size(v->base) == 2)
            return packed("pmullw", PK_TWO, 0L, a, b, v, t);
        if (type_size(v->base) == 4)
            return multiply(a, b, t);
        break;
    case N_DIV:
        if (is_floating(v->base))
            return two("div", a, b, t);
        break;
    case N_AND:
    case N_OR:
    case N_XOR:
        if (is_integer(v->base))
            return packed(kind == N_AND ? "pand" : kind == N_OR ? "por"
                          : "pxor", PK_TWO, 0L, a, b, v, t);
        error_at(t, "'%s' is for the bits of integers: a cast to a vector of "
                 "integers, as '(%s)', leaves the bits of '%s' as they are",
                 t->name->s, type_name(truths(v)), type_name(v));
        return a;
    case N_LT:
    case N_LE:
    case N_EQ:
    case N_NE:
        return compare(kind, a, b, t);
    }
    error_at(t, "SSE2 has no instruction for '%s' of elements of type '%s'",
             t->name->s, type_name(v->base));
    return a;
}

/* -n or ~n of the vector n */
Node *vector_unary(int negative, Node *n, Token *t)
{
    Type *v;

    v = n->type;
    if (!negative) {
        if (is_integer(v->base))
            return inverted(n, t);
        error_at(t, "'~' is for the bits of integers, not for '%s'",
                 type_name(v));
        return n;
    }
    /* the sign of a floating number is its highest bit */
    if (is_floating(v->base))
        return packed("xorps", PK_TWO, 0L, n,
                      vector_spread(new_fnum(-0.0L, v->base, t), v, t), v, t);
    return two("psub", vector_spread(new_num(0L, v->base, t), v, t), n, t);
}

/* Element i of the vector n, which is no object, or need not be one for
 * this; i is a constant. */
Node *vector_element(Node *n, long i, Token *t)
{
    Type *v, *e;
    long size;

    v = n->type;
    e = v->base;
    size = type_size(e);
    if (size == 8 || is_floating(e)) {
        /* it goes to the lowest place, where a number is */
        n = packed("pshufd", PK_ONE | PK_IMM, size == 4 ? i : i ? 0xeeL
                   : 0x44L, n, NULL, is_floating(e) ? e : v, t);
        return is_floating(e) ? n : packed("movq", PK_ONE, 0L, n, NULL, e, t);
    }
    if (size == 4)
        return packed("movd", PK_ONE, 0L,
                      packed("pshufd", PK_ONE | PK_IMM, i, n, NULL, v, t),
                      NULL, e, t);
    n = packed("pextrw", PK_ONE | PK_IMM, size == 2 ? i : i / 2, n, NULL,
               ty_int, t);
    if (size == 1 && i % 2)
        n = new_binary(N_SHR, n, new_num(8L, ty_int, t), t);
    return new_cast(n, e, t);
}

/* ---- the functions of std::rinka::vectors ---- */

/* a where the bits of m are 1, and b where they are 0 */
static Node *choose(Node *m, Node *a, Node *b, Token *t)
{
    Node *pre;

    if (!cur_func)
        return a;
    pre = NULL;
    m = kept(m, &pre, t);
    a = packed("pand", PK_TWO, 0L, m, a, a->type, t);
    b = packed("pandn", PK_TWO, 0L, m, b, a->type, t);
    return new_comma(pre, packed("por", PK_TWO, 0L, a, b, a->type, t));
}

static Node *least(int greatest, Node *a, Node *b, Token *t)
{
    Type *v;
    Node *pre;
    int errors;

    v = a->type;
    if (is_floating(v->base))
        return two(greatest ? "max" : "min", a, b, t);
    if (v->base->kind == T_UCHAR || v->base->kind == T_SHORT)
        return packed(greatest ? v->base->kind == T_SHORT ? "pmaxsw"
                      : "pmaxub" : v->base->kind == T_SHORT ? "pminsw"
                      : "pminub", PK_TWO, 0L, a, b, v, t);
    if (!cur_func)
        return a;
    /* SSE2 has none for these: the one of each pair that compares so */
    pre = NULL;
    a = kept(a, &pre, t);
    b = kept(b, &pre, t);
    errors = error_count;
    b = choose(greatest ? compare(N_LT, b, a, t) : compare(N_LT, a, b, t),
               a, b, t);
    return error_count == errors ? new_comma(pre, b) : a;
}

/* The highest bit of each element, the lowest element in bit 0. */
static Node *signs(Node *n, Token *t)
{
    Node *pre;
    long size;

    size = type_size(n->type->base);
    if (size != 2 || !cur_func)
        return packed(size == 1 ? "pmovmskb" : size == 4 ? "movmskps"
                      : "movmskpd", PK_ONE, 0L, n, NULL, ty_int, t);
    /* as bytes that keep the signs, twice */
    pre = NULL;
    n = kept(n, &pre, t);
    n = packed("pmovmskb", PK_ONE, 0L,
               packed("packsswb", PK_TWO, 0L, n, n, n->type, t), NULL,
               ty_int, t);
    return new_comma(pre, new_binary(N_AND, n, new_num(255L, ty_int, t), t));
}

/* The elements of n in the order of the numbers that follow. */
static Node *ordered(Node *n, Token *t)
{
    long k, i, len, order;

    len = n->type->len;
    order = 0;
    for (k = 0; k < len; k++) {
        expect(P_COMMA);
        i = const_int("the number of an element");
        if (i < 0 || i >= len) {
            error_at(t, "the vector has the elements 0 to %ld, and none "
                     "with the number %ld", len - 1, i);
            i = 0;
        }
        order |= len == 4 ? i << 2 * k
            : (2 * i | (2 * i + 1) << 2) << 4 * k;
    }
    if (len > 4) {
        error_at(t, "SSE2 has no instruction that puts %ld elements in "
                 "another order", len);
        return n;
    }
    return packed("pshufd", PK_ONE | PK_IMM, order, n, NULL, n->type, t);
}

/* The numbers of n as those of the type that follows: as many as both
 * have, and the others are 0. */
static Node *converted(Node *n, Token *t)
{
    static const char *const names[3][3] = {
        {NULL, "cvtdq2ps", "cvtdq2pd"},
        {"cvttps2dq", NULL, "cvtps2pd"},
        {"cvttpd2dq", "cvtpd2ps", NULL}
    };
    Type *to;
    Node *a;
    int from, k;

    to = unqual(type_name_decl());
    from = n->type->base->kind == T_INT ? 0
        : n->type->base->kind == T_FLOAT ? 1
        : n->type->base->kind == T_DOUBLE ? 2 : -1;
    k = !is_vector(to) ? -1 : to->base->kind == T_INT ? 0
        : to->base->kind == T_FLOAT ? 1 : to->base->kind == T_DOUBLE ? 2
        : -1;
    if (from < 0 || k < 0 || !names[from][k]) {
        error_at(t, "SSE2 converts between vectors of 'int', 'float' and "
                 "'double', not '%s' to '%s'", type_name(n->type),
                 type_name(to));
        if (!is_vector(to))
            return n;
        a = new_node(N_CAST, to, t);
        a->a = n;
        return a;
    }
    return packed(names[from][k], PK_ONE, 0L, n, NULL, to, t);
}

/* The call of one of them; the ( comes next. */
Node *vector_function(int what, Token *t)
{
    Node *a, *b, *c;

    expect(P_LPAREN);
    a = decay(assignment());
    b = c = NULL;
    if (what == K_VECTOR_MIN || what == K_VECTOR_MAX
        || what == K_VECTOR_CHOOSE) {
        expect(P_COMMA);
        b = decay(assignment());
    }
    if (what == K_VECTOR_CHOOSE) {
        expect(P_COMMA);
        c = decay(assignment());
    }
    if (!is_vector(a->type) && !(b && is_vector(b->type))) {
        error_at(t, "'%s' is for vectors, not for '%s'", t->name->s,
                 type_name(a->type));
        while (tok->id != P_RPAREN && tok->kind != TK_EOF)
            tok = tok->next;
    } else if (what == K_VECTOR_CHOOSE) {
        if (!is_vector(a->type) || !is_integer(a->type->base)
            || !(is_vector(b->type) || is_vector(c->type))
            || type_size(a->type->base)
               != type_size((is_vector(b->type) ? b : c)->type->base))
            error_at(t, "'%s' takes what a comparison of two such vectors "
                     "gives, and then the two", t->name->s);
        else if (same_type(&b, &c, t))
            a = choose(a, b, c, t);
        else
            a = is_vector(b->type) ? b : c;
    } else if (b) {
        if (same_type(&a, &b, t))
            a = least(what == K_VECTOR_MAX, a, b, t);
        else if (!is_vector(a->type))
            a = b;
    } else if (what == K_VECTOR_SQRT) {
        if (is_floating(a->type->base))
            a = packed(sized("sqrt", a->type), PK_ONE, 0L, a, NULL, a->type,
                       t);
        else
            error_at(t, "'%s' is for 'float' and 'double', not for '%s'",
                     t->name->s, type_name(a->type->base));
    } else if (what == K_VECTOR_SIGNS) {
        a = signs(a, t);
    } else if (what == K_VECTOR_ORDER) {
        a = ordered(a, t);
    } else {
        expect(P_COMMA);
        a = converted(a, t);
    }
    expect(P_RPAREN);
    return a;
}
