/* conditions.c - conditions that others have decided already
 *
 * The operands of a chain of && or ||, and the conditions of a chain of
 * else-ifs, are compared with those before them.  One that is written with the
 * same words adds nothing.  And if two compare the same thing with constants,
 * the numbers for which each is true tell whether both can be, or whether one
 * of them always is: x != 1 || x != 2.
 *
 * All of that holds only as long as nothing between two conditions can change
 * what they read, so one that has an effect begins a new chain. */
#include <limits.h>
#include "cc.h"

struct Condition {
    Token *first, *end;           /* its words; the end is not one of them */
    const Node *n;
    Condition *before;
};

static int is_volatile(const Type *type)
{
    return type && (type->quals & Q_VOLATILE);
}

/* Does the value of n stay as it is if nothing is assigned to? */
static int is_lasting(const Node *n)
{
    for (; n; n = n->next)
        if (is_volatile(n->type) || (n->sym && is_volatile(n->sym->type))
            || (n->mem && is_volatile(n->mem->type))
            || (n->type && n->type->kind == T_PTR
                && is_volatile(n->type->base))
            || !is_lasting(n->a) || !is_lasting(n->b) || !is_lasting(n->c))
            return 0;
    return 1;
}

/* Take away parentheses around the whole. */
static void bare_words(Token **first, Token **end)
{
    Token *t;

    while ((*first)->id == P_LPAREN && skip_group(*first) == *end) {
        for (t = *first; t->next != *end; t = t->next)
            ;
        *first = (*first)->next;
        *end = t;
    }
}

static int same_words(const Condition *x, const Condition *y)
{
    Token *a, *b, *a_end, *b_end;

    a = x->first;
    a_end = x->end;
    b = y->first;
    b_end = y->end;
    bare_words(&a, &a_end);
    bare_words(&b, &b_end);
    for (; a != a_end && b != b_end; a = a->next, b = b->next)
        if (a->id != b->id || a->kind != b->kind || a->name != b->name)
            return 0;
    return a == a_end && b == b_end;
}

/* Do both have the same value, if nothing is done between them? */
int same_thing(const Node *a, const Node *b)
{
    if (!a || !b)
        return a == b;
    return a->kind == b->kind && a->sym == b->sym && a->mem == b->mem
        && (a->num == b->num || a->kind == N_VAR)
        && a->kind != N_FNUM && a->kind != N_CALL && same_thing(a->a, b->a)
        && same_thing(a->b, b->b) && same_thing(a->c, b->c);
}

/* The integer in a wider type is the same number. */
const Node *without_casts(const Node *n)
{
    const Type *from, *to;

    while (n->kind == N_CAST && is_integer(n->type)
           && is_integer(n->a->type)) {
        from = n->a->type;
        to = n->type;
        if (type_size(to) < type_size(from)
            || (type_size(to) == type_size(from)
                && is_unsigned(to) != is_unsigned(from))
            || (is_unsigned(to) && !is_unsigned(from)))
            break;
        n = n->a;
    }
    return n;
}

/* The numbers for which a comparison of an integer with a constant is true,
 * or not true: from lo to hi, where LONG_MIN and LONG_MAX stand for no limit.
 * Returns what is compared, or NULL.  A constant that has a name may be
 * another one tomorrow, and counts only in == and !=. */
static const Node *range_of(const Node *n, int negated, long *lo, long *hi)
{
    const Node *what, *c;
    int kind, left;
    long k;

    if (n->kind < N_LT || n->kind > N_NE)
        return NULL;
    left = n->a->kind == N_NUM;       /* the constant is */
    c = left ? n->a : n->b;
    what = left ? n->b : n->a;
    if (c->kind != N_NUM || what->kind == N_NUM || !is_integer(c->type)
        || !is_integer(what->type) || type_size(what->type) > 8
        || c->num == LONG_MIN || c->num == LONG_MAX
        || (is_unsigned(c->type) && c->num < 0))
        return NULL;
    k = c->num;
    kind = n->kind;
    *lo = LONG_MIN;
    *hi = LONG_MAX;
    if (kind == N_EQ || kind == N_NE) {
        if ((kind == N_NE) != negated)
            return NULL;              /* all numbers but one */
        *lo = *hi = k;
        return without_casts(what);
    }
    if (c->tok->kind != TK_NUM && c->tok->kind != TK_CHAR
        && c->tok->id != P_MINUS)
        return NULL;
    if (left != negated)              /* k < x, k <= x, or x >= k, x > k */
        *lo = (kind == N_LT) != negated ? k + 1 : k;
    else                              /* x < k, x <= k, or x <= k, x < k */
        *hi = (kind == N_LT) != negated ? k - 1 : k;
    return without_casts(what);
}

/* Report what is wrong with y after x, both operands of the operator `op`,
 * or, if that is K_ELSE, conditions of two ifs.  Returns whether there is
 * something. */
static int compare_two(const Condition *x, const Condition *y, int op)
{
    const Node *a, *b;
    long lo, hi, from, to;

    if (same_words(x, y)) {
        if (op == K_ELSE)
            error_at(y->first, "this is never true here: an 'if' before this "
                     "'else' has the same condition");
        else
            error_at(y->first, "this operand of '%s' stands before it "
                     "already", op == P_OROR ? "||" : "&&");
        return 1;
    }
    a = range_of(x->n, op == P_OROR, &lo, &hi);
    b = a ? range_of(y->n, op == P_OROR, &from, &to) : NULL;
    if (!b || !same_thing(a, b))
        return 0;
    if (op == K_ELSE) {
        if (from < lo || to > hi)
            return 0;
        error_at(y->first, "this is never true here: wherever it is, the "
                 "condition of an 'if' before this 'else' is true as well");
        return 1;
    }
    if ((from > lo ? from : lo) <= (to < hi ? to : hi))
        return 0;
    if (op == P_OROR)
        error_at(y->first, "with this, the '||' is always true, as one of "
                 "its comparisons is for every number: is '&&' meant?");
    else
        error_at(y->first, "with this, the '&&' is never true, as no number "
                 "is right for both comparisons: is '||' meant?");
    return 1;
}

/* A generated program can have chains of thousands. */
#define MAX_COMPARED 100

/* Add the condition n, whose words are those from `first` up to `end`, to the
 * chain of those before it, and return the new chain. */
Condition *add_condition(Condition *before, const Node *n, Token *first,
                         Token *end, int op)
{
    const Condition *x;
    Condition *y;
    int k;

    if (!has_no_effect(n) || !is_lasting(n))
        return NULL;
    y = xalloc(sizeof *y);
    y->first = first;
    y->end = end;
    y->n = n;
    y->before = before;
    if (n->kind != N_NUM && !unevaluated)
        for (x = before, k = 0; x && k < MAX_COMPARED; x = x->before, k++)
            if (x->n->kind != N_NUM && compare_two(x, y, op))
                break;
    return y;
}
