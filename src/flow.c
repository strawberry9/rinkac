/* flow.c - local variables that are used before they have a value or after
 * what they point to was freed, and loops that cannot end (at the end of this
 * file).
 *
 * A variable of arithmetic or pointer type has to be assigned on every way
 * to each place that reads it.  What is known at a place is the set of
 * variables that are; where ways meet, it is what all of them know.  A way
 * that cannot be taken knows everything.  As assignments only add to a set,
 * the beginning of a loop knows what the way into it does, and only a label
 * that a later goto jumps back to needs a second look.
 *
 * Variables whose address is taken are left alone, as are arrays and
 * structures, of which parts can be assigned.  But a structure such as Text,
 * which std's functions expect to be zeros, must be that when its address is
 * given to one of them; for any other use of the address, it may be set by
 * that.
 *
 * In a function that calls free, a second bit of each variable says that what
 * it points to was freed on every way to a place, and one more bit is known
 * only on ways that cannot be taken.  Here an assignment takes a bit away, so
 * the beginning of a loop does not know it of the variables that the loop
 * assigns to.
 */
#include <string.h>
#include "cc.h"

typedef unsigned long Word;

static int nvars, nwords;
static int first_label, nlabels;
static Word **at_label;       /* what all jumps to a label know, or NULL */
static int changed;           /* some at_label has */
static int reporting;
static int nfrees;            /* calls that free a variable's block */
static const Node **freed_in; /* the last of them for each variable */

static Word *new_set(int all)
{
    Word *s;

    s = xalloc((size_t)(nwords ? nwords : 1) * sizeof *s);
    if (all)
        memset(s, 0xff, (size_t)nwords * sizeof *s);
    return s;
}

static void copy(Word *to, const Word *from)
{
    memcpy(to, from, (size_t)nwords * sizeof *to);
}

static void everything(Word *s)
{
    memset(s, 0xff, (size_t)nwords * sizeof *s);
}

/* to = what both know */
static void meet(Word *to, const Word *other)
{
    int i;

    for (i = 0; i < nwords; i++)
        to[i] &= other[i];
}

static void jump_to(int label, const Word *s)
{
    Word *l;
    int i;

    if (label < first_label || label >= first_label + nlabels)
        return;
    l = at_label[label - first_label];
    if (!l) {
        l = at_label[label - first_label] = new_set(1);
        changed = 1;
    }
    for (i = 0; i < nwords; i++)
        if (l[i] & ~s[i]) {
            l[i] &= s[i];
            changed = 1;
        }
}

static void arrive_at(int label, Word *s)
{
    if (label >= first_label && label < first_label + nlabels
        && at_label[label - first_label])
        meet(s, at_label[label - first_label]);
}

/* ---- which variables ---- */

static int is_followed(const Sym *s)
{
    if (s->bare)
        return 1;
    return s->kind == S_VAR && s->is_local && s->name
        && (!s->is_param || s->type->kind == T_PTR)
        && (is_scalar(s->type) || is_vector(s->type)) && !is_wide(s->type)
        && !(s->type->quals & Q_VOLATILE);
}

static void note_label(int label)
{
    if (!label)
        return;
    if (!nlabels) {
        first_label = label;
        nlabels = 1;
    }
    if (label < first_label) {
        nlabels += first_label - label;
        first_label = label;
    }
    if (label >= first_label + nlabels)
        nlabels = label - first_label + 1;
}

/* Number the variables of the expression, and find those to leave alone. */
static void survey_expr(Node *n)
{
    Node *arg;

    for (; n; n = n->c) {
        if (n->kind == N_VAR) {
            if (is_followed(n->sym) && !n->sym->flow)
                n->sym->flow = ++nvars;
            return;
        }
        if (n->kind == N_ADDR && n->a->kind == N_VAR && !n->a->sym->bare) {
            n->a->sym->flow = -1;
            return;
        }
        if (n->kind == N_CALL || n->kind == N_ASM) {
            for (arg = n->b; arg; arg = arg->next)
                survey_expr(arg);
            if (n->kind == N_CALL) {
                survey_expr(n->a);
                nfrees += freed_by(n) != NULL;
            }
            return;
        }
        if (n->a)
            survey_expr(n->a);
        if (n->b)
            survey_expr(n->b);
    }
}

static void survey(Node *n)
{
    Case *c;

    for (; n; n = n->next)
        switch (n->kind) {
        case N_BLOCK:
            survey(n->a);
            break;
        case N_IF:
            survey_expr(n->a);
            survey(n->b);
            survey(n->c);
            break;
        case N_LOOP:
            survey_expr(n->a);
            survey_expr(n->b);
            survey(n->c);
            note_label(n->brk);
            note_label(n->cont);
            break;
        case N_SWITCH:
            survey_expr(n->a);
            survey(n->b);
            note_label(n->brk);
            note_label(n->label);
            for (c = n->cases; c; c = c->next)
                note_label(c->label);
            break;
        case N_LABEL:
        case N_JUMP:
            note_label(n->label);
            break;
        case N_EXPR:
        case N_RETURN:
            survey_expr(n->a);
            break;
        default:
            survey_expr(n);
        }
}

/* Give back the numbers. */
static void forget_expr(Node *n)
{
    Node *arg;

    for (; n; n = n->c) {
        if (n->kind == N_VAR) {
            n->sym->flow = 0;
            return;
        }
        if (n->kind == N_CALL || n->kind == N_ASM) {
            for (arg = n->b; arg; arg = arg->next)
                forget_expr(arg);
            if (n->kind == N_CALL)
                forget_expr(n->a);
            return;
        }
        if (n->a)
            forget_expr(n->a);
        if (n->b)
            forget_expr(n->b);
    }
}

static void forget(Node *n)
{
    for (; n; n = n->next)
        switch (n->kind) {
        case N_BLOCK:
            forget(n->a);
            break;
        case N_IF:
        case N_LOOP:
            forget_expr(n->a);
            if (n->kind == N_LOOP)
                forget_expr(n->b);
            else
                forget(n->b);
            forget(n->c);
            break;
        case N_SWITCH:
            forget_expr(n->a);
            forget(n->b);
            break;
        case N_LABEL:
        case N_JUMP:
            break;
        case N_EXPR:
        case N_RETURN:
            forget_expr(n->a);
            break;
        default:
            forget_expr(n);
        }
}

/* ---- what is known where ---- */

static void expr(Node *n, Word *s);

static int tested;            /* the variable that comes is only tested */

static int has(const Word *s, int v)
{
    return (int)(s[(v - 1) / 64] >> ((v - 1) % 64) & 1);
}

static void set(Word *s, const Sym *v)
{
    if (v->flow > 0)
        s[(v->flow - 1) / 64] |= (Word)1 << ((v->flow - 1) % 64);
}

/* The bit that says that v's block was freed; the one of no variable, 0, is
 * known only where no way leads. */
static int freed_bit(int v)
{
    return nvars + 1 + v;
}

/* v gets another value. */
static void renew(Word *s, const Sym *v)
{
    int b;

    if (!nfrees || v->flow <= 0 || has(s, freed_bit(0)))
        return;
    b = freed_bit(v->flow) - 1;
    s[b / 64] &= ~((Word)1 << (b % 64));
}

/* Do so for all that the expression assigns to. */
static void renew_expr(const Node *n, Word *s)
{
    const Node *arg;

    for (; n; n = n->c) {
        if (n->kind == N_VAR)
            return;
        if (n->kind == N_ASSIGN && n->a->kind == N_VAR)
            renew(s, n->a->sym);
        if (n->kind == N_CALL || n->kind == N_ASM) {
            for (arg = n->b; arg; arg = arg->next)
                renew_expr(arg, s);
            if (n->kind == N_CALL)
                renew_expr(n->a, s);
            return;
        }
        if (n->a)
            renew_expr(n->a, s);
        if (n->b)
            renew_expr(n->b, s);
    }
}

static void renew_all(const Node *n, Word *s)
{
    for (; n; n = n->next)
        switch (n->kind) {
        case N_BLOCK:
            renew_all(n->a, s);
            break;
        case N_IF:
            renew_expr(n->a, s);
            renew_all(n->b, s);
            renew_all(n->c, s);
            break;
        case N_LOOP:
            renew_expr(n->a, s);
            renew_expr(n->b, s);
            renew_all(n->c, s);
            break;
        case N_SWITCH:
            renew_expr(n->a, s);
            renew_all(n->b, s);
            break;
        case N_LABEL:
        case N_JUMP:
            break;
        case N_EXPR:
        case N_RETURN:
            renew_expr(n->a, s);
            break;
        default:
            renew_expr(n, s);
        }
}

/* The call frees the block of v. */
static void end_block(const Node *call, Word *s, const Sym *v)
{
    int b;

    if (v->flow <= 0)
        return;
    b = freed_bit(v->flow) - 1;
    s[b / 64] |= (Word)1 << (b % 64);
    freed_in[v->flow] = call;
}

static void check_freed(const Node *n, const Word *s)
{
    const Node *call;
    Sym *v;

    v = n->sym;
    if (!nfrees || !reporting || v->flow <= 0
        || !has(s, freed_bit(v->flow)) || has(s, freed_bit(0)))
        return;
    call = freed_in[v->flow];
    error_at(n->tok, "'%s' is used after it was given to '%s'", v->name->s,
             call->a->a->sym->name->s);
    note_at(call->b->tok, "that happens here: take what is needed from '%s' "
            "before, or assign to it after", v->name->s);
    v->flow = -1;
}

/* Is n nothing but a variable?  To compare one that was freed, or to test it,
 * does not touch the block. */
static int is_plain(const Node *n)
{
    while (n->kind == N_CAST)
        n = n->a;
    return n->kind == N_VAR;
}

static int is_truth(const Node *n)
{
    return n->kind == N_ANDAND || n->kind == N_OROR || n->kind == N_NOT
        || (n->kind >= N_LT && n->kind <= N_NE);
}

/* The condition n, reached knowing s: what is known if it is true, and if it
 * is false. */
static void cond(Node *n, const Word *s, Word *yes, Word *no)
{
    Word *t, *f;

    switch (n->kind) {
    case N_NUM:
        copy(yes, s);
        copy(no, s);
        everything(n->num ? no : yes);
        return;
    case N_NOT:
        cond(n->a, s, no, yes);
        return;
    case N_CAST:
        if (is_integer(n->type) && is_truth(n->a)) {
            cond(n->a, s, yes, no);
            return;
        }
        break;
    case N_ANDAND:
    case N_OROR:
        t = new_set(0);
        f = new_set(0);
        if (n->kind == N_ANDAND) {
            cond(n->a, s, t, no);
            cond(n->b, t, yes, f);
            meet(no, f);
        } else {
            cond(n->a, s, yes, f);
            cond(n->b, f, t, no);
            meet(yes, t);
        }
        return;
    }
    copy(yes, s);
    tested = is_plain(n);
    expr(n, yes);
    tested = 0;
    copy(no, yes);
}

/* The variable that n is, or a member of; not an element of an array. */
static Sym *variable_of(const Node *n)
{
    while (n->kind == N_MEMBER)
        n = n->a;
    return n->kind == N_VAR ? n->sym : NULL;
}

/* An argument of a function of std that takes_zeros: is it the address of a
 * Text, a mutex or the like that is not zeros yet? */
static void check_zeros(const Node *arg, const Word *s)
{
    Sym *v;

    while (arg->kind == N_CAST)
        arg = arg->a;
    if (arg->kind != N_ADDR || (v = variable_of(arg->a)) == NULL)
        return;
    if (!v->bare || v->flow <= 0 || has(s, v->flow) || !reporting)
        return;
    if (arg->a->kind == N_VAR && v->bare == 1)
        error_at(arg->tok, "'%s' is not set yet: an empty '%s' is one of "
                 "zeros, so declare it with '= {0}'", v->name->s,
                 type_name(v->type));
    else if (arg->a->kind == N_MEMBER && arg->a->mem->name
             && begins_as_zeros(arg->a->type) == 1)
        error_at(arg->tok, "'%s' of '%s' is not set yet: an empty '%s' is "
                 "one of zeros, so declare '%s' with '= {0}'",
                 arg->a->mem->name->s, v->name->s, type_name(arg->a->type),
                 v->name->s);
    else
        return;
    v->flow = -1;
}

static void expr(Node *n, Word *s)
{
    Node *arg;
    Word *t, *f;
    Sym *v;

    for (; n; n = n->c)
        switch (n->kind) {
        case N_VAR:
            v = n->sym;
            if (v->flow > 0 && !v->is_param && v->bare != 2
                && !has(s, v->flow) && reporting) {
                error_at(n->tok, "'%s' may not have a value yet: give it "
                         "one before, or where it is declared", v->name->s);
                v->flow = -1;
            }
            if (!tested)
                check_freed(n, s);
            return;
        case N_ADDR:
            v = variable_of(n->a);
            if (n->a->kind != N_VAR && (!v || v->bare != 2))
                expr(n->a, s);
            else if (v->bare)
                set(s, v);
            return;
        case N_ASSIGN:
            if (n->a->kind != N_VAR) {
                expr(n->a, s);
                expr(n->b, s);
                v = variable_of(n->a);
                if (v && v->bare == 2 && is_record(n->a->type))
                    set(s, v);
                return;
            }
            expr(n->b, s);
            set(s, n->a->sym);
            renew(s, n->a->sym);
            return;
        case N_ANDAND:
        case N_OROR:
        case N_NOT:
            t = new_set(0);
            f = new_set(0);
            cond(n, s, t, f);
            copy(s, t);
            meet(s, f);
            return;
        case N_COND:
            t = new_set(0);
            f = new_set(0);
            cond(n->a, s, t, f);
            expr(n->b, t);
            expr(n->c, f);
            copy(s, t);
            meet(s, f);
            return;
        case N_CALL:
        case N_ASM:
            if (n->kind == N_CALL)
                expr(n->a, s);
            for (arg = n->b; arg; arg = arg->next) {
                if (n->kind == N_CALL && n->a->kind == N_ADDR
                    && n->a->a->kind == N_VAR && takes_zeros(n->a->a->sym))
                    check_zeros(arg, s);
                expr(arg, s);
            }
            if (nfrees && n->kind == N_CALL && (v = freed_by(n)) != NULL)
                end_block(n, s, v);
            return;
        case N_EQ:
        case N_NE:
            for (arg = n->a; arg; arg = arg == n->a ? n->b : NULL) {
                tested = is_plain(arg);
                expr(arg, s);
                tested = 0;
            }
            return;
        default:
            if (n->a)
                expr(n->a, s);
            if (n->b)
                expr(n->b, s);
        }
}

static void statements(Node *n, Word *s)
{
    Word *t, *f;
    Case *c;

    for (; n; n = n->next)
        switch (n->kind) {
        case N_BLOCK:
            statements(n->a, s);
            break;
        case N_EXPR:
            expr(n->a, s);
            if (calls_noreturn(n->a))
                everything(s);
            break;
        case N_IF:
            t = new_set(0);
            f = new_set(0);
            cond(n->a, s, t, f);
            statements(n->b, t);
            statements(n->c, f);
            copy(s, t);
            meet(s, f);
            break;
        case N_LOOP:
            t = new_set(0);
            f = new_set(0);
            if (nfrees) {
                renew_expr(n->a, s);
                renew_expr(n->b, s);
                renew_all(n->c, s);
            }
            if (n->post) {
                statements(n->c, s);
                arrive_at(n->cont, s);
                cond(n->a, s, t, f);
            } else {
                if (n->a) {
                    cond(n->a, s, t, f);
                } else {
                    copy(t, s);
                    everything(f);
                }
                statements(n->c, t);
                arrive_at(n->cont, t);
                expr(n->b, t);
            }
            copy(s, f);
            arrive_at(n->brk, s);
            break;
        case N_SWITCH:
            expr(n->a, s);
            for (c = n->cases; c; c = c->next)
                jump_to(c->label, s);
            if (n->label)
                jump_to(n->label, s);
            t = new_set(1);
            statements(n->b, t);
            if (n->label)
                copy(s, t);
            else
                meet(s, t);
            arrive_at(n->brk, s);
            break;
        case N_LABEL:
            arrive_at(n->label, s);
            break;
        case N_JUMP:
            jump_to(n->label, s);
            everything(s);
            break;
        case N_RETURN:
            expr(n->a, s);
            everything(s);
            break;
        default:
            expr(n, s);
        }
}

/* ---- loops that cannot end ----
 *
 * while (i < n) { sum += a[i]; } goes on for ever: its condition reads
 * only local variables, whose address nothing has, and the loop neither
 * assigns to one of them nor leaves in another way.  A call that could
 * end the program is not looked for: only one of a `noreturn` function
 * counts as a way out. */

static int loops;             /* the number of the loop that is looked at */
static Sym *read[2];          /* the first variables of its condition */
static int nread;

/* Does the condition read nothing but variables that only an assignment
 * in this function can change?  They get the number of the loop. */
static int is_steady(const Node *n)
{
    Sym *s;

    switch (n->kind) {
    case N_NUM:
    case N_FNUM:
        return 1;
    case N_VAR:
        s = n->sym;
        if (s->kind != S_VAR || !s->is_local || s->flow < 0 || !s->name
            || !is_scalar(s->type) || (s->type->quals & Q_VOLATILE))
            return 0;
        if (s->loop != loops) {
            s->loop = loops;
            if (nread < 2)
                read[nread] = s;
            nread++;
        }
        return 1;
    case N_CAST: case N_NEG: case N_BITNOT: case N_NOT:
        return is_steady(n->a);
    case N_COND:
        return is_steady(n->a) && is_steady(n->b) && is_steady(n->c);
    default:
        if (n->kind < N_MUL || n->kind > N_OROR)
            return 0;
        return is_steady(n->a) && is_steady(n->b);
    }
}

/* Can the expression change a variable of the condition, or not come
 * back? */
static int disturbs(const Node *n)
{
    const Node *arg;

    for (; n; n = n->c) {
        if (n->kind == N_VAR)
            return 0;
        if (n->kind == N_COND && n->num != 0)
            return disturbs(n->a);    /* an index is right, as a rule */
        if (n->kind == N_ASM || calls_noreturn(n))
            return 1;
        if (n->kind == N_ASSIGN && n->a->kind == N_VAR
            && n->a->sym->loop == loops)
            return 1;
        if (n->kind == N_CALL) {
            for (arg = n->b; arg; arg = arg->next)
                if (disturbs(arg))
                    return 1;
            return disturbs(n->a);
        }
        if (n->a && disturbs(n->a))
            return 1;
        if (n->b && disturbs(n->b))
            return 1;
    }
    return 0;
}

/* Is the label one of the statements? */
static int holds_label(const Node *n, int label)
{
    const Case *c;

    for (; n; n = n->next)
        switch (n->kind) {
        case N_BLOCK:
            if (holds_label(n->a, label))
                return 1;
            break;
        case N_IF:
            if (holds_label(n->b, label) || holds_label(n->c, label))
                return 1;
            break;
        case N_LOOP:
            if (n->brk == label || n->cont == label
                || holds_label(n->c, label))
                return 1;
            break;
        case N_SWITCH:
            if (n->brk == label || n->label == label
                || holds_label(n->b, label))
                return 1;
            for (c = n->cases; c; c = c->next)
                if (c->label == label)
                    return 1;
            break;
        case N_LABEL:
            if (n->label == label)
                return 1;
            break;
        }
    return 0;
}

/* Can the statements n of the loop end it, or change its condition? */
static int can_end(const Node *n, const Node *loop)
{
    for (; n; n = n->next)
        switch (n->kind) {
        case N_BLOCK:
            if (can_end(n->a, loop))
                return 1;
            break;
        case N_IF:
            if (disturbs(n->a) || can_end(n->b, loop)
                || can_end(n->c, loop))
                return 1;
            break;
        case N_LOOP:
            if ((n->a && disturbs(n->a)) || (n->b && disturbs(n->b))
                || can_end(n->c, loop))
                return 1;
            break;
        case N_SWITCH:
            if (disturbs(n->a) || can_end(n->b, loop))
                return 1;
            break;
        case N_LABEL:
            break;
        case N_JUMP:
            if (n->label != loop->cont && !holds_label(loop->c, n->label))
                return 1;
            break;
        case N_RETURN:
            return 1;
        case N_EXPR:
            if (n->a && disturbs(n->a))
                return 1;
            break;
        default:
            if (disturbs(n))
                return 1;
        }
    return 0;
}

/* What a loop does with its variable: for (; i < n; i += by). */
typedef struct Counting {
    Sym *i;
    long by;
    int side;                 /* 1: i is less than something; -1: more */
    const Node *end;          /* what it is compared with */
} Counting;

static int is_variable(const Node *n, const Sym *s)
{
    n = without_casts(n);
    return n->kind == N_VAR && n->sym == s;
}

/* Does the loop count, with a variable that nothing but its own step
 * changes, and end only by its condition?  `skips` says whether a `continue`
 * counts as another end. */
static int is_counting(const Node *loop, Counting *w, int skips)
{
    const Node *c, *step, *sum;
    Node copy;

    c = loop->a;
    step = loop->b;
    while (step && step->kind == N_CAST)
        step = step->a;
    if (!c || (c->kind != N_LT && c->kind != N_LE) || !step
        || step->kind != N_ASSIGN || step->a->kind != N_VAR)
        return 0;
    w->i = step->a->sym;
    if (!w->i->is_local || w->i->flow < 0 || !is_integer(w->i->type)
        || is_wide(w->i->type) || (w->i->type->quals & Q_VOLATILE))
        return 0;
    for (sum = step->b; sum->kind == N_CAST; sum = sum->a)
        ;
    if ((sum->kind != N_ADD && sum->kind != N_SUB)
        || !is_variable(sum->a, w->i) || sum->b->kind != N_NUM)
        return 0;
    w->by = sum->kind == N_ADD ? sum->b->num : -sum->b->num;
    w->side = is_variable(c->a, w->i) - is_variable(c->b, w->i);
    w->end = w->side > 0 ? c->b : c->a;
    loops++;
    w->i->loop = loops;
    copy = *loop;
    if (skips)
        copy.cont = -1;
    return w->by && w->side && !disturbs(c) && !can_end(loop->c, &copy);
}

/* Report the indexes that the expression evaluates whatever happens, and
 * that are outside of their array when the variable is `last`. */
static void check_reach(const Node *n, const Sym *i, long last)
{
    const Node *index, *arg;
    long at;

    if (!n)
        return;
    if (n->kind == N_COMMA && n->b->kind == N_COND && n->b->num > 0
        && n->a->kind == N_ASSIGN) {
        for (index = n->a->b; index->kind == N_CAST; index = index->a)
            ;
        at = last;
        if ((index->kind == N_ADD || index->kind == N_SUB)
            && index->b->kind == N_NUM && index->b->num < 1000000000
            && index->b->num > -1000000000) {
            at += index->kind == N_ADD ? index->b->num : -index->b->num;
            index = index->a;
        }
        if (is_variable(index, i) && at >= n->b->num)
            error_at(n->b->tok, "in the last round of the loop, this index "
                     "is %ld, and the array has %ld element%s", at,
                     n->b->num, n->b->num == 1 ? "" : "s");
    }
    switch (n->kind) {
    case N_ANDAND: case N_OROR: case N_COND:
        check_reach(n->a, i, last);
        return;
    case N_CALL:
        for (arg = n->b; arg; arg = arg->next)
            check_reach(arg, i, last);
        check_reach(n->a, i, last);
        return;
    case N_VAR: case N_ASM:
        return;
    }
    check_reach(n->a, i, last);
    check_reach(n->b, i, last);
}

/* for (i = 0; i <= 5; i++) a[i] with an array of 5. */
static void check_last(const Node *loop, const Counting *w)
{
    const Node *n, *inner;
    long last;

    if (w->by != 1 || w->side < 0 || w->end->kind != N_NUM
        || w->end->num >= 1000000000 || w->end->num <= 0)
        return;
    last = loop->a->kind == N_LE ? w->end->num : w->end->num - 1;
    for (n = loop->c; n; n = n->next) {
        for (inner = n->kind == N_BLOCK ? n->a : NULL; inner;
             inner = inner->next)
            if (inner->kind == N_EXPR || inner->kind == N_IF)
                check_reach(inner->a, w->i, last);
        if (n->kind == N_EXPR || n->kind == N_IF)
            check_reach(n->a, w->i, last);
    }
}

/* Loops that count: they have to go to their end, and not past that of an
 * array.  Without a sign, i-- is how to count down to 0 in i < n. */
static void check_counting(const Node *loop)
{
    Counting w;

    if (loop->post)
        return;
    if (is_counting(loop, &w, 0) && !is_unsigned(w.i->type)
        && (w.by > 0) != (w.side > 0))
        error_at(loop->b->tok, "this moves '%s' away from where the "
                 "condition ends the loop", w.i->name->s);
    else if (is_counting(loop, &w, 1))
        check_last(loop, &w);
}

static void check_loops(Node *n)
{
    for (; n; n = n->next)
        switch (n->kind) {
        case N_BLOCK:
            check_loops(n->a);
            break;
        case N_IF:
            check_loops(n->b);
            check_loops(n->c);
            break;
        case N_SWITCH:
            check_loops(n->b);
            break;
        case N_LOOP:
            check_loops(n->c);
            check_counting(n);
            loops++;
            nread = 0;
            if (!n->a || !is_steady(n->a) || !nread
                || (n->b && disturbs(n->b)) || can_end(n->c, n))
                break;
            if (nread == 1)
                error_at(n->tok, "this loop does not end once its "
                         "condition is true: nothing in it changes '%s'",
                         read[0]->name->s);
            else if (nread == 2)
                error_at(n->tok, "this loop does not end once its "
                         "condition is true: nothing in it changes '%s' or "
                         "'%s'",
                         read[0]->name->s, read[1]->name->s);
            else
                error_at(n->tok, "this loop does not end once its "
                         "condition is true: nothing in it changes what the "
                         "condition reads");
            break;
        }
}

/* Report the variables that the body of a function may read before it has
 * assigned them. */
void check_values(Node *body)
{
    Word *s;
    int rounds;

    nvars = nlabels = first_label = nfrees = 0;
    survey(body);
    if (nvars) {
        nwords = ((nfrees ? 2 * nvars + 1 : nvars) + 63) / 64;
        if (nfrees)
            freed_in = xalloc((size_t)(nvars + 1) * sizeof *freed_in);
        at_label = xalloc((size_t)(nlabels + 1) * sizeof *at_label);
        reporting = 0;
        rounds = 0;
        do {
            changed = 0;
            s = new_set(0);
            statements(body, s);
        } while (changed && ++rounds < 100);
        reporting = 1;
        s = new_set(0);
        statements(body, s);
    }
    check_loops(body);
    check_blocks(body);
    forget(body);
}
