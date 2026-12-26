/* opt.c - improve a function in its intermediate representation.
 *
 * Slots whose address goes nowhere become virtual registers, the function is
 * put in SSA form, and then: value numbering with folding, algebraic
 * simplification and forwarding of stored values; removal of checks that
 * cannot fail, and of dead code; cleaning up of branches; moving invariant
 * code out of loops. */
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include "ir.h"

#define BITS 64
#define HAS(set, n) ((set)[(n) / BITS] >> (n) % BITS & 1)
#define ADD(set, n) ((set)[(n) / BITS] |= 1UL << (n) % BITS)

/* What is known to be in memory.  A place is an object and an offset, or a
 * pointer and an offset from it. */
typedef struct MemVal {
    int base;
    long disp;
    int mt;
    int val;
} MemVal;

enum { MAX_MEM = 48, MAX_PARTS = 24 };

static int changed;
static int *copy_of;          /* what a removed value was replaced with */
static int ncopy;             /* later values are never replaced */
static char *escapes;         /* slots whose address may be anywhere */

/* ---- order, dominators, loops ---- */

static int successors(const Block *b, Block **s, int k)
{
    const Ins *i;

    i = b->last;
    *s = NULL;
    if (!i)
        return 0;
    if (i->op == O_JTAB) {
        if (k >= i->ntargets)
            return 0;
        *s = i->targets[k];
        return 1;
    }
    if (k == 0)
        *s = i->t;
    else if (k == 1)
        *s = i->f;
    return *s != NULL;
}

static int is_pred(const Block *b, const Block *p)
{
    int i;

    for (i = 0; i < b->npred; i++)
        if (b->pred[i] == p)
            return 1;
    return 0;
}

typedef struct Visit {
    Block *b, *s[2];
    int k, n;
} Visit;

/* Number the blocks in reverse postorder, dropping unreachable ones, and
 * find predecessors.  Of two successors the one in the deeper loop comes
 * first in the result, so that loops stay in one piece. */
void find_order(void)
{
    Visit *stack, *v;
    Block **order, *b, *s;
    Ins *i;
    int n, sp, k, j, total;

    total = fn->nblocks;
    stack = ir_alloc((size_t)(total + 1) * sizeof *stack);
    order = ir_alloc((size_t)(total + 1) * sizeof *order);
    for (k = 0; k < total; k++) {
        b = fn->block[k];
        b->reached = 0;
        b->npred = 0;
        /* nothing after a jump */
        for (i = b->first; i; i = i->next)
            if (i->op >= O_JMP && i->op <= O_RET) {
                i->next = NULL;
                b->last = i;
            }
    }
    n = 0;
    sp = 0;
    stack[sp++].b = fn->entry;
    fn->entry->reached = 1;
    stack[0].k = -1;
    while (sp > 0) {
        v = &stack[sp - 1];
        b = v->b;
        if (v->k < 0) {
            v->k = 0;
            v->n = 0;
            if (b->last->op != O_JTAB) {
                while (v->n < 2 && successors(b, &s, v->n))
                    v->s[v->n++] = s;
                /* visited first means placed last */
                if (v->n == 2 && v->s[1]->depth <= v->s[0]->depth) {
                    s = v->s[0];
                    v->s[0] = v->s[1];
                    v->s[1] = s;
                }
            } else {
                v->n = b->last->ntargets;
            }
        }
        if (v->k >= v->n) {
            order[n++] = b;
            sp--;
            continue;
        }
        s = b->last->op == O_JTAB ? b->last->targets[v->n - 1 - v->k]
            : v->s[v->k];
        v->k++;
        if (!s->reached) {
            s->reached = 1;
            stack[sp].b = s;
            stack[sp++].k = -1;
        }
    }
    fn->nblocks = n;
    for (k = 0; k < n; k++) {
        fn->block[k] = order[n - 1 - k];
        fn->block[k]->id = k;
    }
    for (j = 0; j < 2; j++)
        for (k = 0; k < n; k++) {
            b = fn->block[k];
            for (sp = 0; successors(b, &s, sp); sp++) {
                if (j == 0) {
                    s->reached++;     /* an upper limit */
                    continue;
                }
                if (s->npred == 0)
                    s->pred = ir_alloc((size_t)s->reached
                                       * sizeof *s->pred);
                if (!is_pred(s, b))
                    s->pred[s->npred++] = b;
            }
        }
    /* forget values from edges that are gone */
    for (k = 0; k < n; k++) {
        b = fn->block[k];
        for (i = b->first; i && i->op == O_PHI; i = i->next) {
            for (j = sp = 0; j < i->nargs; j++)
                if (is_pred(b, i->from[j])) {
                    i->args[sp] = i->args[j];
                    i->from[sp++] = i->from[j];
                }
            i->nargs = sp;
        }
    }
}

static Block *common_dom(Block *a, Block *b)
{
    while (a != b) {
        while (a->id > b->id)
            a = a->idom;
        while (b->id > a->id)
            b = b->idom;
    }
    return a;
}

void find_dominators(void)
{
    Block *b, *d, **path;
    int k, j, again, n, clock;

    for (k = 0; k < fn->nblocks; k++) {
        fn->block[k]->idom = NULL;
        fn->block[k]->kid = NULL;
    }
    fn->entry->idom = fn->entry;
    do {
        again = 0;
        for (k = 1; k < fn->nblocks; k++) {
            b = fn->block[k];
            d = NULL;
            for (j = 0; j < b->npred; j++)
                if (b->pred[j]->idom)
                    d = d ? common_dom(d, b->pred[j]) : b->pred[j];
            if (d != b->idom) {
                b->idom = d;
                again = 1;
            }
        }
    } while (again);
    for (k = fn->nblocks - 1; k > 0; k--) {
        b = fn->block[k];
        b->sibling = b->idom->kid;
        b->idom->kid = b;
    }
    /* number the tree so that dominance is an interval test */
    path = ir_alloc((size_t)(fn->nblocks + 1) * sizeof *path);
    n = clock = 0;
    path[n++] = fn->entry;
    fn->entry->pre = clock++;
    fn->entry->sibling = NULL;
    d = fn->entry->kid;
    while (n > 0) {
        if (d) {
            d->pre = clock++;
            path[n++] = d;
            d = d->kid;
        } else {
            b = path[--n];
            b->post = clock++;
            d = b->sibling;
        }
    }
}

int dominates(const Block *a, const Block *b)
{
    return a->pre <= b->pre && b->post <= a->post;
}

/* The blocks of the loop with the given header; all of them get mark. */
static int loop_blocks(Block *head, Block **list, int *mark, int id)
{
    int n, k, j;

    n = 0;
    list[n++] = head;
    mark[head->id] = id;
    for (j = 0; j < head->npred; j++)
        if (dominates(head, head->pred[j])
            && mark[head->pred[j]->id] != id) {
            mark[head->pred[j]->id] = id;
            list[n++] = head->pred[j];
        }
    for (k = 1; k < n; k++)
        for (j = 0; j < list[k]->npred; j++)
            if (mark[list[k]->pred[j]->id] != id) {
                mark[list[k]->pred[j]->id] = id;
                list[n++] = list[k]->pred[j];
            }
    return n;
}

static int is_loop(const Block *b)
{
    int j;

    for (j = 0; j < b->npred; j++)
        if (dominates(b, b->pred[j]))
            return 1;
    return 0;
}

void find_loops(void)
{
    Block **list;
    int *mark, k, j, n;

    find_dominators();
    list = ir_alloc((size_t)(fn->nblocks + 1) * sizeof *list);
    mark = ir_alloc((size_t)(fn->nblocks + 1) * sizeof *mark);
    for (k = 0; k < fn->nblocks; k++)
        fn->block[k]->depth = 0;
    for (k = 0; k < fn->nblocks; k++)
        if (is_loop(fn->block[k])) {
            n = loop_blocks(fn->block[k], list, mark, k + 1);
            for (j = 0; j < n; j++)
                list[j]->depth++;
        }
}

/* Guess how often each block runs.  Without a loop around it, that is once.
 * The head of a loop runs 8 times as often as what leads to it.  Of the ways
 * on from a block in a loop, one that leaves the loop is taken 1 time in 8,
 * the path of an error 1 in 64, and others equally often: so what is behind
 * an `if (...) continue;` counts less than what is before it. */
void find_runs(void)
{
    static const double rounds[] = {1, 8, 64, 512, 4096, 32768, 262144};
    Block *b, *s;
    double all, part[2];
    int k, j, n, before;

    for (k = 0; k < fn->nblocks; k++)
        fn->block[k]->runs = 0;
    for (k = 0; k < fn->nblocks; k++) {
        b = fn->block[k];
        all = rounds[b->depth < 6 ? b->depth : 6];
        if (is_loop(b) && b->depth > 1)
            b->runs *= 8;
        /* the ways here that jump back are not known yet */
        if (b->depth <= 1 && (!b->depth || is_loop(b)))
            b->runs = all;
        else if (b->runs > all)
            b->runs = all;
        else if (b->runs < all / 64)
            b->runs = all / 64;
        for (n = 0; successors(b, &s, n); n++)
            ;
        for (j = 0; j < n && n <= 2; j++) {
            successors(b, &s, j);
            part[j] = s->cold ? 1 : s->depth < b->depth ? 8 : 0;
        }
        before = b->id;
        for (j = 0; successors(b, &s, j); j++) {
            if (s->id <= before)
                continue;
            if (n > 2)
                s->runs += b->runs / (n < 16 ? n : 16);
            else if (n == 1)
                s->runs += b->runs;
            else if (part[0] == part[1])
                s->runs += b->runs / 2;
            else if (part[j])
                s->runs += b->runs * part[j] / 64;
            else
                s->runs += b->runs * (1 - part[1 - j] / 64);
        }
    }
    for (k = 0; k < fn->nblocks; k++)
        if (fn->block[k]->cold)
            fn->block[k]->runs = rounds[fn->block[k]->depth < 6
                                        ? fn->block[k]->depth : 6] / 64;
}

/* ---- slots to registers ---- */

typedef struct Part {
    long disp;
    int mt, var;
} Part;

typedef struct SlotInfo {
    int bad, n;
    Part part[MAX_PARTS];
} SlotInfo;

static Ins *slot_of(int v)
{
    Ins *d;

    d = v ? fn->def[v] : NULL;
    return d && d->op == O_SLOT ? d : NULL;
}

/* Can accesses of these types to the same place share a variable?  A double
 * and its bits as an integer can: that is what a union is often used for. */
static int may_share(int m, int n)
{
    return m == n || (m == T_LONG && n == T_DOUBLE)
        || (m == T_DOUBLE && n == T_LONG);
}

static void note_access(SlotInfo *s, long disp, int mt)
{
    int k;
    Part *p;

    for (k = 0; k < s->n; k++) {
        p = &s->part[k];
        if (p->disp == disp && may_share(p->mt, mt))
            return;
        if (disp < p->disp + mem_size(p->mt)
            && p->disp < disp + mem_size(mt)) {
            s->bad = 1;               /* overlaps in another way */
            return;
        }
    }
    if (s->n == MAX_PARTS) {
        s->bad = 1;
        return;
    }
    s->part[s->n].disp = disp;
    s->part[s->n].mt = mt;
    s->part[s->n++].var = 0;
}

static int part_var(SlotInfo *s, long disp, int mt, int ty)
{
    int k;

    for (k = 0; s->part[k].disp != disp || !may_share(s->part[k].mt, mt); k++)
        ;
    if (!s->part[k].var) {
        s->part[k].var = new_vreg(ty);
        fn->var[s->part[k].var] = 1;
    }
    return s->part[k].var;
}

/* Replace slots by variables where every access is a plain load or store of
 * a separate part.  Returns whether there were any. */
static int promote_slots(void)
{
    SlotInfo **info, *s;
    Ins *i, *d;
    int k, j, *u, found;

    if (fn->nslots == 1)
        return 0;
    info = ir_alloc((size_t)fn->nslots * sizeof *info);
    for (k = 0; k < fn->nblocks; k++)
        for (i = fn->block[k]->first; i; i = i->next)
            for (j = 0; (u = use_of(i, j)) != NULL; j++) {
                d = slot_of(*u);
                if (!d)
                    continue;
                if (!info[d->slot])
                    info[d->slot] = ir_alloc(sizeof **info);
                s = info[d->slot];
                /* what is read or written beside the object is memory,
                 * whatever is there, and no part of it */
                if (j == 0 && (i->op == O_LOAD || i->op == O_STORE)
                    && !i->vol && d->imm + i->disp >= 0
                    && d->imm + i->disp + mem_size(i->mt)
                       <= (long)fn->slot[d->slot].size)
                    note_access(s, d->imm + i->disp, i->mt);
                else
                    s->bad = 1;
            }
    found = 0;
    for (k = 0; k < fn->nblocks; k++)
        for (i = fn->block[k]->first; i; i = i->next) {
            if (i->op != O_LOAD && i->op != O_STORE)
                continue;
            d = slot_of(i->a);
            if (!d || info[d->slot]->bad)
                continue;
            found = 1;
            j = part_var(info[d->slot], d->imm + i->disp, i->mt, i->ty);
            if (i->op == O_LOAD) {
                i->a = j;
            } else {
                i->a = i->b;
                i->b = 0;
                i->dst = j;
            }
            i->op = i->ty == fn->type[j] ? O_COPY : O_BITS;
            if (i->dst == j)
                i->ty = fn->type[j];
        }
    return found;
}

/* ---- SSA form ---- */

typedef struct Undo {
    int var, old;
} Undo;

static int *var_index;        /* 1.. for variables */
static int *current;          /* the value a variable has now */
static Undo *undo;
static int nundo, undo_cap;

static void set_current(int var, int v)
{
    Undo *u;

    if (nundo == undo_cap) {
        undo_cap = undo_cap ? undo_cap * 2 : 256;
        u = ir_alloc((size_t)undo_cap * sizeof *u);
        if (nundo)
            memcpy(u, undo, (size_t)nundo * sizeof *u);
        undo = u;
    }
    undo[nundo].var = var;
    undo[nundo++].old = current[var];
    current[var] = v;
}

static int current_value(int var)
{
    int ty;

    if (current[var])
        return current[var];
    ty = fn->type[var];               /* used before it is set */
    return ty >= F32 ? fconst(ty, 0.0L) : iconst(ty, 0L);
}

static void rename_block(Block *b)
{
    Ins *i;
    Block *s;
    int k, j, *u, v;

    for (i = b->first; i; i = i->next) {
        if (i->op != O_PHI)
            for (k = 0; (u = use_of(i, k)) != NULL; k++)
                if (*u >= NHARD && fn->var[*u])
                    *u = current_value(*u);
        if (i->dst && fn->var[i->dst]) {
            v = new_vreg(fn->type[i->dst]);
            fn->def[v] = i;
            set_current(i->dst, v);
            i->dst = v;
        }
    }
    for (k = 0; successors(b, &s, k); k++)
        for (i = s->first; i && i->op == O_PHI; i = i->next)
            for (j = 0; j < i->nargs; j++)
                if (i->from[j] == b && i->args[j]
                    && fn->var[i->args[j]])
                    i->args[j] = current_value(i->args[j]);
}

static void find_frontiers(void)
{
    Block *b, *r;
    int k, j, pass;

    for (k = 0; k < fn->nblocks; k++)
        fn->block[k]->nfront = 0;
    for (pass = 0; pass < 2; pass++) {
        for (k = 0; k < fn->nblocks; k++) {
            b = fn->block[k];
            if (b->npred < 2)
                continue;
            for (j = 0; j < b->npred; j++)
                for (r = b->pred[j]; r != b->idom; r = r->idom) {
                    if (pass == 0) {
                        r->nfront++;  /* an upper limit */
                        continue;
                    }
                    if (!r->nfront || r->front[r->nfront - 1] != b)
                        r->front[r->nfront++] = b;
                }
        }
        for (k = 0; k < fn->nblocks && pass == 0; k++) {
            b = fn->block[k];
            b->front = ir_alloc((size_t)(b->nfront + 1) * sizeof *b->front);
            b->nfront = 0;
        }
    }
}

static void add_phi(Block *b, int var)
{
    Ins *i;
    int k;

    i = new_ins(O_PHI, fn->type[var], var, 0, 0);
    i->var = var;
    i->nargs = b->npred;
    i->args = ir_alloc((size_t)b->npred * sizeof *i->args);
    i->from = ir_alloc((size_t)b->npred * sizeof *i->from);
    for (k = 0; k < b->npred; k++) {
        i->args[k] = var;
        i->from[k] = b->pred[k];
    }
    if (b->first)
        insert_before(b->first, i);
    else
        append(b, i);
}

static void variable_liveness(int n)
{
    size_t words, w;
    Block *b, *s;
    Ins *i;
    unsigned long x;
    int k, j, *u, again;

    words = (size_t)n / BITS + 1;
    for (k = 0; k < fn->nblocks; k++) {
        b = fn->block[k];
        b->in = ir_alloc(4 * words * sizeof *b->in);
        b->out = b->in + words;
        b->use = b->out + words;
        b->def = b->use + words;
        for (i = b->first; i; i = i->next) {
            if (i->op != O_PHI)
                for (j = 0; (u = use_of(i, j)) != NULL; j++)
                    if (*u >= NHARD && var_index[*u]
                        && !HAS(b->def, var_index[*u]))
                        ADD(b->use, var_index[*u]);
            if (i->dst && var_index[i->dst])
                ADD(b->def, var_index[i->dst]);
        }
    }
    do {
        again = 0;
        for (k = fn->nblocks - 1; k >= 0; k--) {
            b = fn->block[k];
            for (j = 0; successors(b, &s, j); j++)
                for (w = 0; w < words; w++)
                    b->out[w] |= s->in[w];
            for (w = 0; w < words; w++) {
                x = b->use[w] | (b->out[w] & ~b->def[w]);
                if (x != b->in[w]) {
                    b->in[w] = x;
                    again = 1;
                }
            }
        }
    } while (again);
}

static void build_ssa(void)
{
    int nvars, v, k, n, j, *vars, *has, *next_def, *head, ndefs, total;
    Block **work, *b, **def_block, **path;
    Ins *i;
    int *marks, np;

    nvars = 0;
    total = fn->nvregs;
    var_index = ir_alloc((size_t)total * sizeof *var_index);
    vars = ir_alloc((size_t)(total + 1) * sizeof *vars);
    for (v = NHARD; v < total; v++)
        if (fn->var[v]) {
            var_index[v] = ++nvars;
            vars[nvars] = v;
        }
    if (nvars == 0)
        return;
    variable_liveness(nvars);
    find_frontiers();

    /* where each variable is assigned */
    ndefs = 0;
    for (k = 0; k < fn->nblocks; k++)
        for (i = fn->block[k]->first; i; i = i->next)
            ndefs += (i->dst && var_index[i->dst] != 0)
                + (i->call != NULL);
    next_def = ir_alloc((size_t)(ndefs + 1) * sizeof *next_def);
    def_block = ir_alloc((size_t)(ndefs + 1) * sizeof *def_block);
    head = ir_alloc((size_t)(nvars + 1) * sizeof *head);
    ndefs = 0;
    for (k = 0; k < fn->nblocks; k++)
        for (i = fn->block[k]->first; i; i = i->next)
            if (i->dst && var_index[i->dst]) {
                v = var_index[i->dst];
                def_block[++ndefs] = fn->block[k];
                next_def[ndefs] = head[v];
                head[v] = ndefs;
            }

    work = ir_alloc((size_t)(2 * fn->nblocks + 1) * sizeof *work);
    has = ir_alloc((size_t)(fn->nblocks + 1) * sizeof *has);
    marks = ir_alloc((size_t)(fn->nblocks + 1) * sizeof *marks);
    for (v = 1; v <= nvars; v++) {
        n = 0;
        for (j = head[v]; j; j = next_def[j])
            if (marks[def_block[j]->id] != v) {
                marks[def_block[j]->id] = v;
                work[n++] = def_block[j];
            }
        while (n > 0) {
            b = work[--n];
            for (j = 0; j < b->nfront; j++) {
                k = b->front[j]->id;
                if (has[k] == v || !HAS(b->front[j]->in, v))
                    continue;
                has[k] = v;
                add_phi(b->front[j], vars[v]);
                if (marks[k] != v) {
                    marks[k] = v;
                    work[n++] = b->front[j];
                }
            }
        }
    }

    /* walk the dominator tree */
    current = ir_alloc((size_t)total * sizeof *current);
    undo = NULL;
    nundo = undo_cap = 0;
    path = ir_alloc((size_t)(fn->nblocks + 1) * sizeof *path);
    np = 0;
    b = fn->entry;
    for (;;) {
        if (b) {
            path[np] = b;
            marks[np++] = nundo;
            rename_block(b);
            b = b->kid;
        } else {
            if (np == 0)
                break;
            b = path[--np];
            while (nundo > marks[np]) {
                nundo--;
                current[undo[nundo].var] = undo[nundo].old;
            }
            b = b->sibling;
        }
    }
}

/* ---- simplification ---- */

int swap_cc(int cc)
{
    static const int t[] = {
        CC_EQ, CC_NE, CC_GT, CC_LE, CC_GE, CC_LT, CC_UGT, CC_ULE, CC_UGE,
        CC_ULT
    };

    return t[cc];
}

int invert_cc(int cc)
{
    return cc ^ 1;
}

static int final_value(int v)
{
    while (v < ncopy && copy_of[v])
        v = copy_of[v];
    return v;
}

static int is_const(int v, long *c)
{
    Ins *d;

    d = fn->def[v];
    if (!d || d->op != O_ICONST)
        return 0;
    *c = d->imm;
    return 1;
}

static int add_ins(Ins *at, int op, int ty, int a, int b)
{
    int d;
    Ins *i;

    d = new_vreg(ty);
    i = new_ins(op, ty, d, a, b);
    i->at = at->at;
    insert_before(at, i);
    return d;
}

static int compare_ints(int cc, int ty, long a, long b)
{
    unsigned long x, y;

    x = (unsigned long)a;
    y = (unsigned long)b;
    if (ty == I32) {
        x &= 0xffffffffUL;
        y &= 0xffffffffUL;
    }
    switch (cc) {
    case CC_EQ: return a == b;
    case CC_NE: return a != b;
    case CC_LT: return a < b;
    case CC_GE: return a >= b;
    case CC_LE: return a <= b;
    case CC_GT: return a > b;
    case CC_ULT: return x < y;
    case CC_UGE: return x >= y;
    case CC_ULE: return x <= y;
    }
    return x > y;
}

static int log2_of(unsigned long v)
{
    int i;

    if (v == 0 || (v & (v - 1)))
        return -1;
    for (i = 0; v > 1; v >>= 1)
        i++;
    return i;
}

/* Fold a op b.  Returns 0 if that must be left to run time. */
static int fold(int op, int ty, long a, long b, long *r)
{
    unsigned long x, y, z;
    int bits;

    bits = ty == I32 ? 32 : 64;
    x = (unsigned long)a;
    y = (unsigned long)b;
    if (ty == I32) {
        x &= 0xffffffffUL;
        y &= 0xffffffffUL;
    }
    switch (op) {
    case O_ADD: z = x + y; break;
    case O_SUB: z = x - y; break;
    case O_MUL: z = x * y; break;
    case O_AND: z = x & y; break;
    case O_OR: z = x | y; break;
    case O_XOR: z = x ^ y; break;
    case O_SHL: z = x << (y & (unsigned long)(bits - 1)); break;
    case O_SHR: z = x >> (y & (unsigned long)(bits - 1)); break;
    case O_SAR:
        y &= (unsigned long)(bits - 1);
        z = a < 0 ? ~(~(unsigned long)a >> y) : (unsigned long)a >> y;
        break;
    case O_UDIV:
    case O_UMOD:
        if (y == 0)
            return 0;
        z = op == O_UDIV ? x / y : x % y;
        break;
    case O_DIV:
    case O_MOD:
        if (b == 0)
            return 0;
        if (b == -1)                  /* the smallest number wraps */
            z = op == O_DIV ? -(unsigned long)a : 0;
        else
            z = (unsigned long)(op == O_DIV ? a / b : a % b);
        break;
    default:
        return 0;
    }
    *r = ty == I32 ? (long)(int)(unsigned)(z & 0xffffffffUL) : (long)z;
    return 1;
}

static int is_commutative(int op)
{
    return op == O_ADD || op == O_MUL || op == O_AND || op == O_OR
        || op == O_XOR || op == O_FADD || op == O_FMUL || op == O_MULHS
        || op == O_MULHU;
}

/* 2^64 * hi / d, for hi < d */
static unsigned long divide_high(unsigned long hi, unsigned long d)
{
    unsigned long q;
    int k, carry;

    q = 0;
    for (k = 0; k < 64; k++) {
        carry = (int)(hi >> 63);
        hi <<= 1;
        q <<= 1;
        if (carry || hi >= d) {
            hi -= d;
            q |= 1;
        }
    }
    return q;
}

/* Divide by a constant that is not a power of two, multiplying by its
 * inverse (Granlund and Montgomery, 1994). */
static int divide_unsigned(Ins *i, int n, unsigned long d)
{
    int l, w, q, t;
    unsigned long m;

    for (l = 0; l < 64 && 1UL << l < d; l++)
        ;
    if (i->ty == I32) {
        w = add_ins(i, O_ZEXT32, I64, n, 0);
        for (t = 0; t <= l; t++) {
            /* does a multiplier of 32 bits do? */
            m = (1UL << (32 + (t < 31 ? t : 31))) / d + 1;
            if (t < 31 && m >> 32 == 0
                && m * d - (1UL << (32 + t)) <= 1UL << t) {
                q = add_ins(i, O_MUL, I64, w, iconst(I64, (long)m));
                q = add_ins(i, O_SHR, I64, q, iconst(I32, 32L + t));
                return add_ins(i, O_TRUNC, I32, q, 0);
            }
        }
        m = (((1UL << l) - d) << 32) / d + 1;
        q = add_ins(i, O_MUL, I64, w, iconst(I64, (long)m));
        q = add_ins(i, O_SHR, I64, q, iconst(I32, 32L));
        t = add_ins(i, O_SUB, I64, w, q);
        t = add_ins(i, O_SHR, I64, t, iconst(I32, 1L));
        q = add_ins(i, O_ADD, I64, q, t);
        q = add_ins(i, O_SHR, I64, q, iconst(I32, l - 1L));
        return add_ins(i, O_TRUNC, I32, q, 0);
    }
    m = divide_high((l == 64 ? 0UL : 1UL << l) - d, d) + 1;
    q = add_ins(i, O_MULHU, I64, n, iconst(I64, (long)m));
    t = add_ins(i, O_SUB, I64, n, q);
    t = add_ins(i, O_SHR, I64, t, iconst(I32, 1L));
    q = add_ins(i, O_ADD, I64, q, t);
    return add_ins(i, O_SHR, I64, q, iconst(I32, l - 1L));
}

/* What is added to n so that dividing it by 1 << l rounds toward zero:
 * (1 << l) - 1 if it is negative. */
static int rounding(Ins *i, int n, int l)
{
    int s, ty;

    ty = i->ty;
    s = l == 1 ? n
        : add_ins(i, O_SAR, ty, n, iconst(I32, ty == I32 ? 31L : 63L));
    return add_ins(i, O_SHR, ty, s,
                   iconst(I32, (ty == I32 ? 32L : 64L) - l));
}

/* n / d for a constant d.  i->imm says that n is not negative. */
static int divide_signed(Ins *i, int n, long d)
{
    unsigned long a, m;
    int l, q, s, ty;

    ty = i->ty;
    a = d < 0 ? -(unsigned long)d : (unsigned long)d;
    l = log2_of(a);
    if (l > 0 && i->imm) {
        q = add_ins(i, O_SHR, ty, n, iconst(I32, (long)l));
    } else if (l > 0) {
        q = add_ins(i, O_ADD, ty, n, rounding(i, n, l));
        q = add_ins(i, O_SAR, ty, q, iconst(I32, (long)l));
    } else {
        for (l = 0; 1UL << l < a; l++)
            ;
        if (ty == I32) {
            m = (1UL << (31 + l)) / a + 1;
            s = add_ins(i, O_SEXT32, I64, n, 0);
            q = add_ins(i, O_MUL, I64, s, iconst(I64, (long)m));
            q = add_ins(i, O_SAR, I64, q, iconst(I32, 31L + l));
            if (!i->imm) {
                s = add_ins(i, O_SAR, I64, s, iconst(I32, 63L));
                q = add_ins(i, O_SUB, I64, q, s);
            }
            q = add_ins(i, O_TRUNC, I32, q, 0);
        } else {
            m = divide_high(1UL << (l - 1), a) + 1;
            q = add_ins(i, O_MULHS, I64, n, iconst(I64, (long)m));
            q = add_ins(i, O_ADD, I64, q, n);
            q = add_ins(i, O_SAR, I64, q, iconst(I32, l - 1L));
            if (!i->imm) {
                s = add_ins(i, O_SAR, I64, n, iconst(I32, 63L));
                q = add_ins(i, O_SUB, I64, q, s);
            }
        }
    }
    return d < 0 ? add_ins(i, O_NEG, ty, q, 0) : q;
}

/* a op c for a constant c; returns a value for it, or 0. */
static int with_const(Ins *i, long c)
{
    int ty, a, k, q;
    unsigned long u;
    long c2;
    Ins *d;

    ty = i->ty;
    a = i->a;
    d = fn->def[a];
    u = ty == I32 ? (unsigned long)c & 0xffffffffUL : (unsigned long)c;
    k = log2_of(u);
    switch (i->op) {
    case O_ADD:
        if (c == 0)
            return a;
        if (d && d->op >= O_SLOT && d->op <= O_OUTA)
            return constant_value(d->op, I64, d->sym, d->slot, d->imm + c,
                                  0.0L);
        if (d && d->op == O_ADD && is_const(d->b, &c2)) {
            i->a = d->a;
            i->b = iconst(ty, (long)((unsigned long)c + (unsigned long)c2));
            changed = 1;
        }
        return 0;
    case O_SUB:
        i->op = O_ADD;
        i->b = iconst(ty, (long)-(unsigned long)c);
        return with_const(i, fn->def[i->b]->imm);
    case O_MUL:
        if (c == 0)
            return i->b;
        if (c == 1)
            return a;
        if (c == -1) {
            i->op = O_NEG;
            i->b = 0;
        } else if (k > 0) {
            i->op = O_SHL;
            i->b = iconst(I32, (long)k);
        } else if (d && d->op == O_MUL && is_const(d->b, &c2)) {
            i->a = d->a;
            i->b = iconst(ty, (long)((unsigned long)c * (unsigned long)c2));
        }
        return 0;
    case O_AND:
        if (c == 0)
            return i->b;
        if (c == -1)
            return a;
        if (d && d->op == O_AND && is_const(d->b, &c2)) {
            i->a = d->a;
            i->b = iconst(ty, c & c2);
        }
        return 0;
    case O_OR:
        return c == 0 ? a : c == -1 ? i->b : 0;
    case O_XOR:
        if (c == -1) {
            i->op = O_NOT;
            i->b = 0;
        }
        return c == 0 ? a : 0;
    case O_SHL:
    case O_SHR:
    case O_SAR:
        return (c & (ty == I32 ? 31 : 63)) == 0 ? a : 0;
    case O_UDIV:
        if (u == 0)
            return 0;
        if (k == 0)
            return a;
        if (k > 0) {
            i->op = O_SHR;
            i->b = iconst(I32, (long)k);
            return 0;
        }
        return divide_unsigned(i, a, u);
    case O_UMOD:
        if (u == 0)
            return 0;
        if (k >= 0) {
            i->op = O_AND;
            i->b = iconst(ty, (long)(u - 1));
            return 0;
        }
        q = divide_unsigned(i, a, u);
        q = add_ins(i, O_MUL, ty, q, i->b);
        return add_ins(i, O_SUB, ty, a, q);
    case O_DIV:
        if (c == 0)
            return 0;
        if (c == 1)
            return a;
        if (c == -1) {
            i->op = O_NEG;            /* the smallest number wraps */
            i->b = 0;
            return 0;
        }
        return divide_signed(i, a, c);
    case O_MOD:
        if (c == 0)
            return 0;
        if (c == 1 || c == -1)
            return iconst(ty, 0L);
        u = c < 0 ? -(unsigned long)c : (unsigned long)c;
        k = log2_of(u);
        if (k > 0) {                  /* the last bits, rounded as before */
            q = i->imm ? 0 : rounding(i, a, k);
            a = q ? add_ins(i, O_ADD, ty, a, q) : a;
            a = add_ins(i, O_AND, ty, a, iconst(ty, (long)(u - 1)));
            return q ? add_ins(i, O_SUB, ty, a, q) : a;
        }
        q = divide_signed(i, a, c);
        q = add_ins(i, O_MUL, ty, q, i->b);
        return add_ins(i, O_SUB, ty, a, q);
    }
    return 0;
}

/* Is the I32 v already what an extension from bits would make it? */
static int is_extended(int v, int bits, int sign, int level)
{
    Ins *d;
    long c;
    int k;

    d = fn->def[v];
    if (!d)
        return 0;
    switch (d->op) {
    case O_PHI:                       /* if all are that come together */
        if (level > 2 || (level > 0 && d->nargs > 8))
            return 0;
        for (k = 0; k < d->nargs; k++)
            if (is_const(d->args[k], &c)
                ? c < (sign ? -(1L << (bits - 1)) : 0L)
                  || c >= 1L << (sign ? bits - 1 : bits)
                : !is_extended(d->args[k], bits, sign, level + 1))
                return 0;
        return d->nargs > 0;
    case O_SET: return bits > 1;
    case O_ZEXT8: return bits > 8 || (bits == 8 && !sign);
    case O_SEXT8: return sign && bits >= 8;
    case O_ZEXT16: return bits > 16 || (bits == 16 && !sign);
    case O_SEXT16: return sign && bits >= 16;
    case O_AND:
        return is_const(d->b, &c) && c >= 0
            && c < 1L << (sign ? bits - 1 : bits);
    case O_LOAD:
        switch (d->mt) {
        case T_UCHAR: return bits > 8 || (bits == 8 && !sign);
        case T_SCHAR: return sign && bits >= 8;
        case T_USHORT: return bits > 16 || (bits == 16 && !sign);
        case T_SHORT: return sign && bits >= 16;
        }
    }
    return 0;
}

static long extend_const(int op, long c)
{
    switch (op) {
    case O_SEXT8:
        c &= 255;
        return c >= 128 ? c - 256 : c;
    case O_ZEXT8: return c & 255;
    case O_SEXT16:
        c &= 65535;
        return c >= 32768 ? c - 65536 : c;
    case O_ZEXT16: return c & 65535;
    case O_ZEXT32: return c & 0xffffffffL;
    }
    return c;                         /* SEXT32, and TRUNC by iconst */
}

static int conversion(Ins *i)
{
    long c;
    double p;
    Ins *d;
    long double f;

    d = fn->def[i->a];
    if (i->op >= O_SEXT8 && i->op <= O_TRUNC) {
        if (is_const(i->a, &c))
            return iconst(i->ty, extend_const(i->op, c));
        if (!d)
            return 0;
        if (i->op <= O_ZEXT16) {
            if (fn->type[i->a] == I32
                && is_extended(i->a, i->op <= O_ZEXT8 ? 8 : 16,
                               i->op == O_SEXT8 || i->op == O_SEXT16, 0))
                return i->a;
            /* only the low bits matter */
            if (d->op == O_TRUNC || d->op == O_SEXT32 || d->op == O_ZEXT32
                || ((d->op == O_SEXT16 || d->op == O_ZEXT16))
                || ((d->op == O_SEXT8 || d->op == O_ZEXT8)
                    && i->op <= O_ZEXT8)) {
                i->a = d->a;
                changed = 1;
            }
        } else if (i->op == O_TRUNC
                   && (d->op == O_SEXT32 || d->op == O_ZEXT32)) {
            return d->a;
        }
        return 0;
    }
    if (i->op == O_BITS) {
        if (d && d->op == O_BITS)
            return d->a;
        if (d && d->op == O_FCONST) {
            p = (double)d->fnum;
            memcpy(&c, &p, sizeof c);
            return p == p ? iconst(I64, c) : 0;
        }
        if (is_const(i->a, &c)) {
            memcpy(&p, &c, sizeof p);
            return p == p ? fconst(F64, p) : 0;
        }
        return 0;
    }
    if (i->op == O_F2F && d && d->op == O_FCONST)
        return fconst(i->ty, d->fnum);
    if (i->op == O_F2F && d && d->op == O_F2F && fn->type[d->a] == i->ty
        && d->ty > i->ty)
        return d->a;                  /* widened and narrowed again */
    if (i->op == O_I2F && is_const(i->a, &c)) {
        if (i->ty == F32) {
            if (c < -16777216L || c > 16777216L)
                return 0;             /* would be rounded twice */
            f = c;
        } else {
            f = c;
        }
        return fconst(i->ty, f);
    }
    if (i->op == O_F2I && d && d->op == O_FCONST
        && d->fnum > -9.0e18L && d->fnum < 9.0e18L)
        return iconst(I64, (long)d->fnum);
    return 0;
}

static int float_op(Ins *i)
{
    Ins *a, *b;
    long double x, y, r;
    double p, q;

    a = fn->def[i->a];
    b = i->b ? fn->def[i->b] : NULL;
    if (i->op == O_FNEG) {
        if (a && a->op == O_FNEG)
            return a->a;
        return a && a->op == O_FCONST ? fconst(i->ty, -a->fnum) : 0;
    }
    if (is_commutative(i->op) && a && a->op == O_FCONST
        && !(b && b->op == O_FCONST)) {
        i->a = i->b;                  /* a number goes last */
        i->b = a->dst;
        b = a;
        a = fn->def[i->a];
    }
    if (!b || b->op != O_FCONST)
        return 0;
    y = b->fnum;
    if (a && a->op == O_FCONST) {
        x = a->fnum;
        if (i->op == O_FDIV && y == 0.0L)
            return 0;
        if (i->ty == F80) {
            r = i->op == O_FADD ? x + y : i->op == O_FSUB ? x - y
                : i->op == O_FMUL ? x * y : x / y;
        } else {
            p = (double)x;            /* enough for float, too */
            q = (double)y;
            p = i->op == O_FADD ? p + q : i->op == O_FSUB ? p - q
                : i->op == O_FMUL ? p * q : p / q;
            r = p;
        }
        /* leave anything special, or that might have trapped */
        if (r - r != 0.0L || (r > -1e-30L && r < 1e-30L)
            || (i->ty == F32 && (r > 1e30L || r < -1e30L)))
            return 0;
        return fconst(i->ty, r);
    }
    if ((i->op == O_FMUL || i->op == O_FDIV) && y == 1.0L)
        return i->a;
    if (i->op == O_FMUL && y == 2.0L) {
        i->op = O_FADD;               /* the same, and sooner there */
        i->b = i->a;
    }
    if (i->op == O_FDIV && i->ty != F80) {
        /* the inverse of a moderate power of two is exact */
        for (x = 1.0L; x < y && x < 1e9L; x = x + x)
            ;
        if (x == y) {
            i->op = O_FMUL;
            i->b = fconst(i->ty, 1.0L / y);
        }
    }
    return 0;
}

/* Simplify the operands of SET and CBR.  Returns 1 or 0 if the outcome is
 * known, else -1. */
static int comparison(Ins *i)
{
    long x, y;
    int t, ca, cb;
    Ins *d, *e;
    Block *b;

    if (i->ty >= F32) {
        d = fn->def[i->a];
        e = fn->def[i->b];
        if (!d || !e || d->op != O_FCONST || e->op != O_FCONST)
            return -1;
        switch (i->cc) {
        case CC_LT: return d->fnum < e->fnum;
        case CC_LE: return d->fnum <= e->fnum;
        case CC_EQ: return d->fnum == e->fnum;
        }
        return d->fnum != e->fnum;
    }
    for (;;) {
        ca = is_const(i->a, &x);
        cb = is_const(i->b, &y);
        if (ca && cb)
            return compare_ints(i->cc, i->ty, x, y);
        if (i->a == i->b)
            return compare_ints(i->cc, i->ty, 0L, 0L);
        if (ca) {
            t = i->a;
            i->a = i->b;
            i->b = t;
            i->cc = swap_cc(i->cc);
            continue;
        }
        if (!cb)
            return -1;
        d = fn->def[i->a];
        if (y == 0 && i->cc == CC_ULT)
            return 0;
        if (y == 0 && i->cc == CC_UGE)
            return 1;
        if (!d || y != 0 || (i->cc != CC_EQ && i->cc != CC_NE))
            return -1;
        if (d->op == O_SEXT32 || d->op == O_ZEXT32) {
            i->a = d->a;
            i->ty = I32;
            i->b = iconst(I32, 0L);
            continue;
        }
        if (d->op != O_SET)
            return -1;
        /* (a cc b) != 0 */
        if (i->cc == CC_EQ) {
            if (i->op == O_CBR) {
                b = i->t;
                i->t = i->f;
                i->f = b;
            } else if (d->ty >= F32) {
                return -1;
            }
        }
        t = i->cc;
        i->cc = d->cc;
        i->ty = d->ty;
        i->a = d->a;
        i->b = d->b;
        if (t == CC_EQ && i->op == O_SET)
            i->cc = invert_cc(i->cc);
        changed = 1;
        if (i->ty >= F32)
            return -1;
    }
}

/* Is the I32 v always 0 or 1? */
static int is_truth(int v, int level)
{
    Ins *d;
    long c;
    int k;

    d = fn->def[v];
    if (!d || level > 3)
        return 0;
    switch (d->op) {
    case O_ICONST: return d->imm == 0 || d->imm == 1;
    case O_SET: return 1;
    case O_AND: return is_truth(d->a, level + 1) || is_truth(d->b, level + 1);
    case O_OR:
    case O_XOR: return is_truth(d->a, level + 1) && is_truth(d->b, level + 1);
    case O_SHR: return d->ty == I32 && is_const(d->b, &c) && (c & 31) == 31;
    case O_PHI:
        if (d->nargs > 8)
            return 0;
        for (k = 0; k < d->nargs; k++)
            if (!is_truth(d->args[k], level + 1))
                return 0;
        return d->nargs > 0;
    }
    return 0;
}

/* Returns a value that i can be replaced with, or 0; may improve i. */
static int simplify(Ins *i)
{
    long x, y, r;
    int t;
    Ins *d;

    if (i->op >= O_ADD && i->op <= O_MULHU) {
        if (is_const(i->a, &x) && is_const(i->b, &y)
            && fold(i->op, i->ty, x, y, &r))
            return iconst(i->ty, r);
        if (is_commutative(i->op) && is_const(i->a, &x)) {
            t = i->a;
            i->a = i->b;
            i->b = t;
        }
        if (is_const(i->b, &y))
            return with_const(i, y);
        if (i->a == i->b) {
            if (i->op == O_SUB || i->op == O_XOR)
                return iconst(i->ty, 0L);
            if (i->op == O_AND || i->op == O_OR)
                return i->a;
        }
        if (i->op == O_ADD) {
            /* a slot or symbol goes first */
            d = fn->def[i->b];
            if (d && d->op >= O_SLOT && d->op <= O_OUTA) {
                t = i->a;
                i->a = i->b;
                i->b = t;
            }
        }
        return 0;
    }
    switch (i->op) {
    case O_NEG:
    case O_NOT:
        if (is_const(i->a, &x))
            return iconst(i->ty, i->op == O_NOT ? ~x
                          : (long)-(unsigned long)x);
        d = fn->def[i->a];
        return d && d->op == i->op ? d->a : 0;
    case O_SET:
        t = comparison(i);
        if (t < 0 && i->cc == CC_NE && i->ty == I32 && is_const(i->b, &x)
            && x == 0 && is_truth(i->a, 0))
            return i->a;
        return t >= 0 ? iconst(I32, (long)t) : 0;
    case O_FADD: case O_FSUB: case O_FMUL: case O_FDIV: case O_FNEG:
        return float_op(i);
    }
    if ((i->op >= O_SEXT8 && i->op <= O_TRUNC)
        || (i->op >= O_I2F && i->op <= O_BITS))
        return conversion(i);
    return 0;
}

/* ---- memory ---- */

/* Bring the address of a load, store or known value into the form of an
 * object without offset, or a pointer, plus an offset. */
static void split_address(int *base, long *disp)
{
    Ins *d;
    long c;

    for (;;) {
        d = fn->def[*base];
        if (!d)
            return;
        if (d->op >= O_SLOT && d->op <= O_OUTA) {
            if (d->imm) {
                *disp += d->imm;
                *base = constant_value(d->op, I64, d->sym, d->slot, 0L,
                                       0.0L);
            }
            return;
        }
        if (d->op != O_ADD || !is_const(d->b, &c)
            || *disp + c > 0x3fffffffL || *disp + c < -0x3fffffffL)
            return;
        *disp += c;
        *base = d->a;
    }
}

/* Parameters that are `restrict`, one bit each: which ones an address can
 * come from, and which ones it comes from for sure.  What a pointer based on
 * one of them points to is not accessed by way of any other address. */
static unsigned *may_be, *must_be;
static int norigins, nrestricted;

static int find_origin(const Ins *i, unsigned *leaked)
{
    unsigned may, must, k_may, k_must;
    int k, *u;

    may = 0;
    must = i->op == O_PHI ? ~0U : 0;
    if (i->op == O_LOAD || i->op == O_CALL || i->op == O_ASM)
        may = *leaked;
    if (i->op == O_PARAM && i->cc)
        may = must = may_be[i->dst];
    for (k = 0; (u = use_of((Ins *)i, k)) != NULL; k++) {
        if (*u < NHARD || *u >= norigins)
            continue;
        k_may = may_be[*u];
        k_must = must_be[*u];
        if (i->call || (i->op == O_STORE && k == 1))
            *leaked |= k_may;
        if (i->op == O_LOAD)
            continue;
        may |= k_may;
        if (i->op == O_PHI)
            must &= k_must;
        else if (i->op == O_ADD || i->op == O_COPY)
            must |= k_must;
        else if (i->op == O_SUB)
            must = k == 0 ? k_must : must & ~k_may;
    }
    if (i->op == O_CALL || i->op == O_ASM)
        for (k = 0; k < i->call->nres; k++)
            if (i->call->res[k] >= NHARD && i->call->res[k] < norigins)
                may_be[i->call->res[k]] = *leaked;
    if (i->dst < NHARD || i->dst >= norigins
        || (may_be[i->dst] == may && must_be[i->dst] == must))
        return 0;
    may_be[i->dst] = may;
    must_be[i->dst] = must;
    return 1;
}

static void find_origins(void)
{
    int k, again;
    unsigned leaked, before;
    Ins *i;

    nrestricted = 0;
    for (i = fn->block[0]->first; i; i = i->next)
        nrestricted += i->op == O_PARAM && i->cc && nrestricted < 32;
    if (!nrestricted)
        return;
    norigins = fn->nvregs;
    may_be = ir_alloc((size_t)norigins * sizeof *may_be);
    must_be = ir_alloc((size_t)norigins * sizeof *must_be);
    for (k = 0; k < fn->nblocks; k++)
        for (i = fn->block[k]->first; i; i = i->next)
            if (i->dst >= NHARD)
                must_be[i->dst] = ~0U;
    k = 0;
    for (i = fn->block[0]->first; i; i = i->next)
        if (i->op == O_PARAM && i->cc && k < 32)
            may_be[i->dst] = must_be[i->dst] = 1U << k++;
    leaked = 0;
    do {
        again = 0;
        before = leaked;
        for (k = 0; k < fn->nblocks; k++)
            for (i = fn->block[k]->first; i; i = i->next)
                again |= find_origin(i, &leaked);
    } while (again || leaked != before);
}

static int may_overlap(int b1, long d1, long s1, int b2, long d2, long s2)
{
    Ins *p, *q;
    int k1, k2;

    if (b1 == b2)
        return d1 < d2 + s2 && d2 < d1 + s1;
    p = fn->def[b1];
    q = fn->def[b2];
    k1 = p && p->op >= O_SLOT && p->op <= O_OUTA ? p->op : 0;
    k2 = q && q->op >= O_SLOT && q->op <= O_OUTA ? q->op : 0;
    if (k1 && k2)
        return 0;                     /* different objects */
    if (k1 == O_OUTA || k2 == O_OUTA)
        return 0;
    if (k1 == O_SLOT)
        return escapes[p->slot];
    if (k2 == O_SLOT)
        return escapes[q->slot];
    if (nrestricted && b1 < norigins && b2 < norigins
        && ((must_be[b1] & ~may_be[b2]) || (must_be[b2] & ~may_be[b1])))
        return 0;
    return 1;
}

static void forget(MemVal *m, int *n, int base, long disp, long size)
{
    int k, j;

    for (k = j = 0; k < *n; k++)
        if (!may_overlap(m[k].base, m[k].disp, (long)mem_size(m[k].mt),
                         base, disp, size))
            m[j++] = m[k];
    *n = j;
}

/* After a call, only slots that nobody else can know are unchanged. */
static void forget_shared(MemVal *m, int *n)
{
    int k, j;
    Ins *d;

    for (k = j = 0; k < *n; k++) {
        d = slot_of(m[k].base);
        if (d && !escapes[d->slot])
            m[j++] = m[k];
    }
    *n = j;
}

static void remember(MemVal *m, int *n, const Ins *i, int val)
{
    if (*n == MAX_MEM) {
        memmove(m, m + 1, (MAX_MEM - 1) * sizeof *m);
        --*n;
    }
    m[*n].base = i->a;
    m[*n].disp = i->disp;
    m[*n].mt = i->mt;
    m[(*n)++].val = val;
}

static int find_mem(const MemVal *m, int n, const Ins *i)
{
    int k;

    for (k = 0; k < n; k++)
        if (m[k].base == i->a && m[k].disp == i->disp && m[k].mt == i->mt)
            return m[k].val;
    return 0;
}

static void find_escapes(void)
{
    int k, j, *u;
    Ins *i, *d;

    find_origins();

    escapes = ir_alloc((size_t)fn->nslots);
    for (k = 0; k < fn->nblocks; k++)
        for (i = fn->block[k]->first; i; i = i->next)
            for (j = 0; (u = use_of(i, j)) != NULL; j++) {
                d = slot_of(*u);
                if (d && !((i->op == O_LOAD || i->op == O_STORE) && j == 0)
                    && i->op != O_MEMCPY)
                    escapes[d->slot] = 1;
            }
}

/* ---- value numbering ---- */

static int is_pure(const Ins *i)
{
    return (i->op >= O_ADD && i->op <= O_SET);
}

static void number_values(void)
{
    enum { SIZE = 4096 };
    Ins **table, *i, *next, *e;
    MemVal *mem;
    Block *b, *s;
    int k, j, n, v, *u, keep;
    unsigned h;
    long y;

    table = ir_alloc(SIZE * sizeof *table);
    mem = ir_alloc((MAX_MEM + 1) * sizeof *mem);
    ncopy = fn->nvregs;
    copy_of = ir_alloc((size_t)ncopy * sizeof *copy_of);
    find_escapes();
    for (k = 0; k < fn->nblocks; k++) {
        b = fn->block[k];
        n = 0;
        if (b->npred == 1 && b->pred[0]->id < k) {
            n = b->pred[0]->nmem;
            if (n)
                memcpy(mem, b->pred[0]->mem, (size_t)n * sizeof *mem);
        }
        for (i = b->first; i; i = next) {
            next = i->next;
            for (j = 0; (u = use_of(i, j)) != NULL; j++)
                if (*u >= NHARD)
                    *u = final_value(*u);
            v = 0;
            if (i->op == O_PHI) {
                for (j = 0; j < i->nargs; j++) {
                    if (i->args[j] == i->dst || i->args[j] == v)
                        continue;
                    if (v)
                        break;
                    v = i->args[j];
                }
                if (j < i->nargs || i->nargs == 0)
                    v = 0;
            } else if (i->op == O_COPY) {
                v = i->a;
            } else if (is_pure(i)) {
                v = simplify(i);
                if (!v) {
                    h = (unsigned)(i->op * 37 + i->ty * 7 + i->cc)
                        + (unsigned)i->a * 101 + (unsigned)i->b * 7919;
                    h = (h ^ h >> 12) % SIZE;
                    e = table[h];
                    if (e && e->op == i->op && e->ty == i->ty
                        && e->cc == i->cc && e->imm == i->imm
                        && e->a == i->a && e->b == i->b
                        && dominates(e->block, b))
                        v = e->dst;
                    else
                        table[h] = i;
                }
            } else if (i->op == O_LOAD || i->op == O_STORE) {
                split_address(&i->a, &i->disp);
                if (i->op == O_STORE) {
                    if (!i->vol && find_mem(mem, n, i) == i->b) {
                        remove_ins(i);
                        changed = 1;
                        continue;
                    }
                    forget(mem, &n, i->a, i->disp, (long)mem_size(i->mt));
                    if (!i->vol)
                        remember(mem, &n, i, i->b);
                } else if (!i->vol) {
                    v = find_mem(mem, n, i);
                    if (!v)
                        remember(mem, &n, i, i->dst);
                }
            } else if (i->op == O_CALL || i->op == O_ASM) {
                forget_shared(mem, &n);
            } else if (i->op == O_MEMCPY) {
                j = i->a;
                y = 0;
                split_address(&j, &y);
                forget(mem, &n, j, y, i->imm);
            } else if (i->op == O_CBR) {
                j = comparison(i);
                if (j >= 0 || i->t == i->f) {
                    if (j == 0)
                        i->t = i->f;
                    i->op = O_JMP;
                    i->a = i->b = 0;
                    i->f = NULL;
                    changed = 1;
                }
            } else if (i->op == O_JTAB && is_const(i->a, &y)) {
                /* out of range only where control cannot come */
                i->t = i->targets[y >= 0 && y < i->ntargets ? y : 0];
                i->op = O_JMP;
                i->a = 0;
                i->ntargets = 0;
                i->targets = NULL;
                changed = 1;
            }
            if (v) {
                copy_of[i->dst] = v;
                remove_ins(i);
                changed = 1;
            }
        }
        keep = 0;
        for (j = 0; successors(b, &s, j); j++)
            if (s->npred == 1)
                keep = 1;
        b->nmem = keep ? n : 0;
        if (b->nmem) {
            b->mem = ir_alloc((size_t)n * sizeof *b->mem);
            memcpy(b->mem, mem, (size_t)n * sizeof *b->mem);
        }
    }
    /* values that come around loops */
    for (k = 0; k < fn->nblocks; k++)
        for (i = fn->block[k]->first; i; i = i->next)
            for (j = 0; (u = use_of(i, j)) != NULL; j++)
                if (*u >= NHARD)
                    *u = final_value(*u);
}

/* ---- dead code ---- */

static void remove_dead(void)
{
    Ins **work, *i, *next, *d;
    int n, k, j, *u;
    char *read;
    long total;

    /* stores to slots that are never read */
    find_escapes();
    read = ir_alloc((size_t)fn->nslots);
    total = 1;
    for (k = 0; k < fn->nblocks; k++)
        for (i = fn->block[k]->first; i; i = i->next) {
            total++;
            d = slot_of(i->a);
            if (d && (i->op != O_STORE || i->vol) && i->op != O_MEMCPY)
                read[d->slot] = 1;
            d = slot_of(i->b);
            if (d)
                read[d->slot] = 1;
        }
    work = ir_alloc((size_t)total * sizeof *work);
    n = 0;
    for (k = 0; k < fn->nblocks; k++)
        for (i = fn->block[k]->first; i; i = i->next) {
            i->mark = i->op >= O_STORE || i->op == O_PARAM
                || (i->op == O_LOAD && i->vol);
            if (i->op == O_STORE || i->op == O_MEMCPY) {
                d = slot_of(i->a);
                if (d && !i->vol && !escapes[d->slot] && !read[d->slot])
                    i->mark = 0;
            }
            if (i->mark)
                work[n++] = i;
        }
    while (n > 0) {
        i = work[--n];
        for (j = 0; (u = use_of(i, j)) != NULL; j++) {
            d = *u ? fn->def[*u] : NULL;
            if (d && d->block && !d->mark) {
                d->mark = 1;
                work[n++] = d;
            }
        }
    }
    for (k = 0; k < fn->nblocks; k++)
        for (i = fn->block[k]->first; i; i = next) {
            next = i->next;
            if (!i->mark) {
                remove_ins(i);
                changed = 1;
            }
        }
}

/* ---- branches ---- */

static int phi_arg(const Ins *phi, const Block *from)
{
    int k;

    for (k = 0; k < phi->nargs; k++)
        if (phi->from[k] == from)
            return phi->args[k];
    return 0;
}

static void add_phi_arg(Ins *phi, Block *from, int v)
{
    int *args, k;
    Block **f;

    for (k = 0; k < phi->nargs; k++)
        if (phi->from[k] == from) {   /* from an edge since removed */
            phi->args[k] = v;
            return;
        }
    args = ir_alloc((size_t)(phi->nargs + 1) * sizeof *args);
    f = ir_alloc((size_t)(phi->nargs + 1) * sizeof *f);
    for (k = 0; k < phi->nargs; k++) {
        args[k] = phi->args[k];
        f[k] = phi->from[k];
    }
    args[k] = v;
    f[k] = from;
    phi->args = args;
    phi->from = f;
    phi->nargs++;
}

static void redirect(Block *b, Block *from, Block *to)
{
    Ins *i;
    int k;

    i = b->last;
    if (i->t == from)
        i->t = to;
    if (i->f == from)
        i->f = to;
    for (k = 0; k < i->ntargets; k++)
        if (i->targets[k] == from)
            i->targets[k] = to;
    if (i->op == O_CBR && i->t == i->f) {
        i->op = O_JMP;
        i->a = i->b = 0;
        i->f = NULL;
    }
}

static int has_succ(const Block *b, const Block *to)
{
    Block *s;
    int k;

    for (k = 0; successors(b, &s, k); k++)
        if (s == to)
            return 1;
    return 0;
}

/* Let p, which goes to b, go to `to` instead.  The values that the PHIs of
 * `to` get from b are right for p, too, once b's own are translated. */
/* Is v the address of an object that each thread has its own of?  To have
 * it, the program reads what register fs points to, and a program without
 * threads need not have anything there: so that happens only where the
 * program says so, and not ahead of a branch or of a loop. */
static int is_thread_address(int v)
{
    const Ins *d;

    d = v ? fn->def[v] : NULL;
    return d && !d->block && d->op == O_SYM && d->sym->is_tls;
}

/* b is empty, and p, which branches, would go straight to `to`.  Then p
 * has the values for the PHIs of `to` ready before it branches, on its
 * other way as well.  That costs nothing, unless a variable is to stay as
 * it is on that other way: it stays in its register only if nothing writes
 * there, and so every way would have to copy it.
 *
 *     if (d < least) { second = least; least = d; }
 *     else if (d < second) second = d;
 *
 * in a loop is such a case.  So the empty block stays, and holds the
 * copies; if it needs none in the end, the branch skips it anyway. */
static int keeps_variable(const Block *p, const Block *b, const Block *to)
{
    const Ins *i, *d;
    int k, v;

    if (p->last->op == O_JMP || dominates(to, p))
        return 0;
    for (i = to->first; i && i->op == O_PHI; i = i->next) {
        if (!i->var)
            continue;
        v = phi_arg(i, b);
        for (k = 0; k < i->nargs; k++) {
            if (i->from[k] == b || i->args[k] == v)
                continue;
            d = fn->def[i->args[k]];
            if (d && d->block && d->op == O_PHI && d->var == i->var
                && d->block != to && dominates(d->block, p))
                return 1;
        }
    }
    return 0;
}

static int bypass(Block *p, Block *b, Block *to)
{
    Ins *i, *d;
    int v;

    if (to == b)
        return 0;
    /* p would have the values ready before it branches */
    for (i = to->first; i && i->op == O_PHI; i = i->next)
        if (is_thread_address(phi_arg(i, b)))
            return 0;
    if (has_succ(p, to)) {
        for (i = to->first; i && i->op == O_PHI; i = i->next) {
            v = phi_arg(i, b);
            d = fn->def[v];
            if (d && d->block == b && d->op == O_PHI)
                v = phi_arg(d, p);
            if (v != phi_arg(i, p))
                return 0;
        }
    } else {
        for (i = to->first; i && i->op == O_PHI; i = i->next) {
            v = phi_arg(i, b);
            d = fn->def[v];
            if (d && d->block == b && d->op == O_PHI)
                v = phi_arg(d, p);
            add_phi_arg(i, p, v);
        }
    }
    redirect(p, b, to);
    return 1;
}

/* Are b's PHIs used only by its own branch and by PHIs of its successors, as
 * values from b?  Otherwise paths that avoid b would lack them. */
static void find_private(char *private)
{
    int k, j, *u;
    Ins *i, *d;

    for (k = 0; k < fn->nblocks; k++)
        private[k] = 1;
    for (k = 0; k < fn->nblocks; k++)
        for (i = fn->block[k]->first; i; i = i->next)
            for (j = 0; (u = use_of(i, j)) != NULL; j++) {
                d = *u ? fn->def[*u] : NULL;
                if (!d || !d->block || d->op != O_PHI)
                    continue;
                if (i->op == O_PHI ? i->from[j - 2] != d->block
                    : i->block != d->block)
                    private[d->block->id] = 0;
            }
}

/* Join b with the blocks that always follow it, and it alone. */
static int join_next(Block *b)
{
    Block *s, *p;
    Ins *i, *next;
    int j, v, any;

    any = 0;
    while (b->last->op == O_JMP && b->last->t->npred == 1
           && b->last->t != b && b->last->t != fn->entry) {
        s = b->last->t;
        b->cold |= s->cold && b != fn->entry;
        remove_ins(b->last);
        for (i = s->first; i; i = next) {
            next = i->next;
            if (i->op == O_PHI) {
                i->op = O_COPY;
                i->a = i->args[0];
                i->nargs = 0;
            }
            append(b, i);
        }
        s->first = s->last = NULL;
        s->npred = 0;
        for (j = 0; successors(b, &p, j); j++) {
            for (i = p->first; i && i->op == O_PHI; i = i->next)
                for (v = 0; v < i->nargs; v++)
                    if (i->from[v] == s)
                        i->from[v] = b;
            for (v = 0; v < p->npred; v++)
                if (p->pred[v] == s)
                    p->pred[v] = b;
        }
        any = 1;
    }
    return any;
}

static void clean_branches(void)
{
    Block *b, *p;
    Ins *i, *phi, *test;
    char *private;
    int k, j, again, round, v, r;
    long x, y;

    for (round = 0; round < 8; round++) {
        again = 0;
        private = ir_alloc((size_t)fn->nblocks + 1);
        find_private(private);
        for (k = 1; k < fn->nblocks; k++) {
            b = fn->block[k];
            /* skip to the first instruction after the PHIs */
            for (i = b->first; i->op == O_PHI; i = i->next)
                ;
            if (i != b->last || !private[k] || has_succ(b, b))
                continue;
            if (i->op == O_JMP) {
                /* an empty block */
                for (j = 0; j < b->npred; j++)
                    if (has_succ(b->pred[j], b)
                        && !keeps_variable(b->pred[j], b, i->t)
                        && bypass(b->pred[j], b, i->t))
                        again = 1;
                continue;
            }
            /* a branch that some way into the block decides */
            if (i->op != O_CBR || i->ty >= F32 || !is_const(i->b, &y))
                continue;
            phi = fn->def[i->a];
            test = i;
            if (!phi || phi->op != O_PHI || phi->block != b)
                continue;
            for (j = 0; j < b->npred; j++) {
                p = b->pred[j];
                v = phi_arg(phi, p);
                if (!v || !is_const(v, &x) || !has_succ(p, b))
                    continue;
                r = compare_ints(test->cc, test->ty, x, y);
                if (bypass(p, b, r ? test->t : test->f))
                    again = 1;
            }
        }
        find_order();
        for (k = 0; k < fn->nblocks; k++)
            if (fn->block[k]->last && join_next(fn->block[k]))
                again = 1;
        find_order();
        if (!again)
            return;
        changed = 1;
    }
}

/* ---- two tests of one value ----
 *
 * `c >= '0' && c <= '9'` is two branches.  What passes both is between two
 * numbers, and c - '0' <= 9 without a sign says so with one. */

/* With which values of i->a does the branch i go to `to`?  1 if with those
 * from *bound on, 2 if with those up to it, 0 if that is not known.  The
 * bound is the place of the number among all of the type, from the lowest,
 * with a sign or without as the branch compares. */
static int side_of(const Ins *i, const Block *to, int *with_sign,
                   unsigned long *bound)
{
    unsigned long u, most;
    long c;
    int cc;

    if (i->op != O_CBR || i->ty > I64 || i->t == i->f
        || !is_const(i->b, &c))
        return 0;
    cc = to == i->t ? i->cc : invert_cc(i->cc);
    if (cc == CC_EQ || cc == CC_NE)
        return 0;
    most = i->ty == I32 ? 0xffffffffUL : ~0UL;
    *with_sign = cc < CC_ULT;
    u = (unsigned long)c;
    if (*with_sign)
        u += most / 2 + 1;            /* the lowest is first */
    u &= most;
    switch (cc) {
    case CC_LT: case CC_ULT:
        if (u == 0)
            return 0;
        *bound = u - 1;
        return 2;
    case CC_LE: case CC_ULE:
        *bound = u;
        return 2;
    case CC_GT: case CC_UGT:
        if (u == most)
            return 0;
        *bound = u + 1;
        return 1;
    }
    *bound = u;
    return 1;
}

/* The block that b only leads to, or b itself; *from is the one that the
 * PHIs there have values from. */
static Block *end_of(Block *b, Block *before, Block **from)
{
    *from = before;
    if (b->first != b->last || b->last->op != O_JMP || b->last->t == b)
        return b;
    *from = b;
    return b->last->t;
}

static void join_tests(void)
{
    Block *p, *b, *in, *out, *tp, *tb, *fp, *fb, *r;
    Ins *i, *j, *phi;
    int k, n, sp, sb, wp, wb, v, ty, joined;
    unsigned long lp, lb, lo, hi, most;

    joined = 0;
    for (k = 0; k < fn->nblocks; k++) {
        p = fn->block[k];
        i = p->last;
        if (p->npred == 0 && p != fn->entry)
            continue;                 /* it was joined */
        for (n = 0; n < 4 && i->op == O_CBR; n++) {
            /* p goes to b or, by tp, to where b goes by tb if not to in */
            b = n & 1 ? i->f : i->t;
            tp = n & 1 ? i->t : i->f;
            j = b->first;
            if (b == p || b == tp || b->npred != 1 || j != b->last
                || j->op != O_CBR || j->a != i->a || j->ty != i->ty)
                continue;
            in = n & 2 ? j->f : j->t;
            tb = n & 2 ? j->t : j->f;
            if (in == tb || in == b || in == p || tb == b || tb == p
                || tp == p)
                continue;
            r = end_of(tp, p, &fp);
            if (r != end_of(tb, b, &fb))
                continue;
            out = tb != r ? tb : tp;
            if (in == out)
                continue;
            sp = side_of(i, b, &wp, &lp);
            sb = side_of(j, in, &wb, &lb);
            if (!sp || !sb || sp == sb || wp != wb)
                continue;
            ty = i->ty;
            most = ty == I32 ? 0xffffffffUL : ~0UL;
            lo = sp == 1 ? lp : lb;
            hi = sp == 1 ? lb : lp;
            if (lo > hi || lo == 0 || hi == most)
                continue;             /* one of the two decides alone */
            for (phi = r->first; phi && phi->op == O_PHI; phi = phi->next)
                if (phi_arg(phi, fp) != phi_arg(phi, fb))
                    break;
            if (phi && phi->op == O_PHI)
                continue;
            for (phi = in->first; phi && phi->op == O_PHI; phi = phi->next)
                add_phi_arg(phi, p, phi_arg(phi, b));
            /* the number that lo is the place of */
            v = iconst(ty, (long)(wp ? most / 2 + 1 - lo : 0UL - lo));
            i->a = add_ins(i, O_ADD, ty, i->a, v);
            i->b = iconst(ty, (long)(hi - lo));
            i->cc = CC_ULE;
            i->t = in;
            i->f = out;
            b->npred = 0;
            joined = 1;
            break;
        }
    }
    if (joined) {
        find_order();
        find_dominators();
    }
}

/* A branch that only chooses between 1 and 0 is its comparison as a
 * value, which needs no branch. */
static void tests_as_values(void)
{
    Block *p, *r, *ft, *ff;
    Ins *i, *phi, *set;
    int k, n, v, x, y, done, s[2];
    long cx, cy;

    done = 0;
    for (k = 0; k < fn->nblocks; k++) {
        p = fn->block[k];
        i = p->last;
        if (i->op != O_CBR || i->ty > I64 || i->t == i->f)
            continue;
        r = end_of(i->t, p, &ft);
        if (r != end_of(i->f, p, &ff) || r == p)
            continue;
        for (phi = r->first; phi && phi->op == O_PHI; phi = phi->next) {
            x = phi_arg(phi, ft);
            y = phi_arg(phi, ff);
            if (x != y && (!is_const(x, &cx) || !is_const(y, &cy)
                           || cx < 0 || cx > 1 || cy != 1 - cx))
                break;
        }
        if (phi && phi->op == O_PHI)
            continue;
        s[0] = s[1] = 0;
        for (phi = r->first; phi && phi->op == O_PHI; phi = phi->next) {
            x = phi_arg(phi, ft);
            y = phi_arg(phi, ff);
            v = x;
            if (x != y) {
                cx = 0;
                is_const(x, &cx);
                n = cx == 0;          /* 1 if the comparison does not hold */
                if (!s[n]) {
                    set = new_ins(O_SET, i->ty, new_vreg(I32), i->a, i->b);
                    set->cc = n ? invert_cc(i->cc) : i->cc;
                    set->at = i->at;
                    insert_before(i, set);
                    s[n] = set->dst;
                }
                v = s[n];
                if (fn->type[phi->dst] == I64)
                    v = add_ins(i, O_ZEXT32, I64, v, 0);
            }
            add_phi_arg(phi, p, v);
        }
        i->op = O_JMP;
        i->t = r;
        i->f = NULL;
        i->a = i->b = 0;
        done = 1;
    }
    if (done) {
        find_order();
        find_dominators();
    }
}

/* ---- ranges ----
 *
 * An index is compared with the size of its array, which is often known to
 * be right: `i` cannot be outside in for (i = 0; i < 10; i++).  The range of a
 * value follows from the instruction that computes it, and from the branches
 * that lead to where it is used.  All of this is true for arithmetic that
 * wraps around, so that an overflow cannot get past a check. */

typedef struct Range {
    long lo, hi;              /* as signed numbers, both included */
} Range;

static char *in_progress;     /* PHIs whose range is being found */
static int effort;            /* what may still be spent on a question */

static Range range_of(int v, const Block *at, int level);

static Range whole(int ty)
{
    Range r;

    r.hi = ty == I32 ? INT_MAX : LONG_MAX;
    r.lo = -r.hi - 1;
    return r;
}

/* Set *r to a + b unless that is too large for the type. */
static int add_longs(long a, long b, int ty, long *r)
{
    Range w;

    w = whole(ty);
    if (b > 0 ? a > w.hi - b : a < w.lo - b)
        return 0;
    *r = a + b;
    return 1;
}

static int copied(int v)
{
    while (fn->def[v] && fn->def[v]->op == O_COPY)
        v = fn->def[v]->a;
    return v;
}

static void refine(Range *r, int v, const Ins *i, int taken, int level);
static Range range_of(int v, const Block *at, int level);

/* v is u + k, and the branch tests u: what it says of u says where v is,
 * if no number that u can be wraps around when k is added. */
static void refine_sum(Range *r, int v, const Ins *i, int taken, int level)
{
    const Ins *d;
    Range u;
    long k, lo, hi;

    d = fn->def[v];
    if (!d || d->op != O_ADD || !is_const(d->b, &k) || level > 8)
        return;
    u = range_of(d->a, i->block, level + 1);
    refine(&u, copied(d->a), i, taken, level + 1);
    if (!add_longs(u.lo, k, d->ty, &lo) || !add_longs(u.hi, k, d->ty, &hi))
        return;
    if (lo > r->lo)
        r->lo = lo;
    if (hi < r->hi)
        r->hi = hi;
}

/* The branch compares v + k with a number, and it is not above that as
 * numbers without a sign: then v is between two numbers.  join_tests makes
 * such branches. */
static void refine_moved(Range *r, int v, const Ins *i, int cc)
{
    const Ins *d;
    long k, m, most;
    int ty;

    d = fn->def[copied(i->a)];
    ty = i->ty;
    if ((cc != CC_ULE && cc != CC_ULT) || !d || !is_const(i->b, &m))
        return;
    if (cc == CC_ULT) {
        if (m <= 0)
            return;
        m--;
    }
    /* an int as a long that is no more than an int can be, without a
     * sign: the int is not negative, and is that number */
    if ((d->op == O_SEXT32 || d->op == O_ZEXT32) && m >= 0 && m <= INT_MAX) {
        d = fn->def[copied(d->a)];
        ty = I32;
    }
    if (!d || d->op != O_ADD || d->ty != ty || copied(d->a) != v
        || !is_const(d->b, &k))
        return;
    most = ty == I32 ? INT_MAX : LONG_MAX;
    /* v is from -k to -k + m if all of these are numbers of the type */
    if (m < 0 || k < -most || -k > most - m)
        return;
    if (-k > r->lo)
        r->lo = -k;
    if (-k + m < r->hi)
        r->hi = -k + m;
}

/* The branch tests v + k, also as a long: what it says of the sum says
 * where v is, if no number that v can be wraps around when k is added. */
static void refine_addend(Range *r, int v, const Ins *i, int taken, int level)
{
    const Ins *d;
    Range sum;
    long k;
    int side, x;

    if (level > 8)
        return;
    for (side = 0; side < 2; side++) {
        x = copied(side ? i->b : i->a);
        d = fn->def[x];
        if (d && d->op == O_SEXT32)
            d = fn->def[copied(d->a)];
        if (!d || d->op != O_ADD || d->ty != fn->type[v]
            || copied(d->a) != v || !is_const(d->b, &k))
            continue;
        if (!add_longs(r->lo, k, d->ty, &sum.lo)
            || !add_longs(r->hi, k, d->ty, &sum.hi))
            continue;
        refine(&sum, d->dst, i, taken, level + 1);
        if (sum.lo - k > r->lo)
            r->lo = sum.lo - k;
        if (sum.hi - k < r->hi)
            r->hi = sum.hi - k;
    }
}

/* Is x the number v?  1 if it is v, also as a long; 2 if it is v as a long
 * without its sign, which is the same number if v is not negative. */
static int number_of(int x, int v)
{
    const Ins *d;

    x = copied(x);
    if (x == v)
        return 1;
    d = fn->def[x];
    if (!d || (d->op != O_SEXT32 && d->op != O_ZEXT32) || copied(d->a) != v)
        return 0;
    return d->op == O_SEXT32 ? 1 : 2;
}

/* Narrow the range of v by the branch i, which was taken or not. */
static void refine(Range *r, int v, const Ins *i, int taken, int level)
{
    int cc, other, wide;
    Range o;

    if (i->op != O_CBR || i->ty > I64 || i->t == i->f)
        return;
    cc = taken ? i->cc : invert_cc(i->cc);
    if ((wide = number_of(i->a, v)) != 0) {
        other = i->b;
    } else if ((wide = number_of(i->b, v)) != 0) {
        other = i->a;
        cc = swap_cc(cc);
    } else {
        refine_moved(r, v, i, cc);
        refine_sum(r, v, i, taken, level);
        refine_addend(r, v, i, taken, level);
        return;
    }
    o = range_of(other, i->block, level + 1);
    if (cc == CC_NE) {
        /* not the number at its end: one further in */
        if (wide == 1 && o.lo == o.hi) {
            if (r->lo == o.lo && r->lo < r->hi)
                r->lo++;
            else if (r->hi == o.lo && r->lo < r->hi)
                r->hi--;
        }
        return;
    }
    /* v without its sign is only known to be v if it is no more than an
     * int can be */
    if (wide == 2 && (o.hi > INT_MAX || cc == CC_GT || cc == CC_GE
                      || cc == CC_UGT || cc == CC_UGE))
        return;
    if (cc >= CC_ULT) {
        if (o.lo < 0)
            return;
        if (cc == CC_ULT || cc == CC_ULE) {
            /* below a number that is not negative: not negative either */
            if (r->lo < 0)
                r->lo = 0;
            cc = cc == CC_ULT ? CC_LT : CC_LE;
        } else {
            /* of two that are not negative, one is above the other with
             * a sign as it is without */
            if (r->lo < 0)
                return;
            cc = cc == CC_UGT ? CC_GT : CC_GE;
        }
    }
    if (wide == 2 && r->lo < 0)
        r->lo = 0;
    if ((cc == CC_LT && o.hi == LONG_MIN) || (cc == CC_GT && o.lo == LONG_MAX))
        return;
    if (cc == CC_LT && o.hi - 1 < r->hi)
        r->hi = o.hi - 1;
    if ((cc == CC_LE || cc == CC_EQ) && o.hi < r->hi)
        r->hi = o.hi;
    if (cc == CC_GT && o.lo + 1 > r->lo)
        r->lo = o.lo + 1;
    if ((cc == CC_GE || cc == CC_EQ) && o.lo > r->lo)
        r->lo = o.lo;
}

/* Narrow the range of v by all branches that lead to the block. */
static void refine_at(Range *r, int v, const Block *at, int level)
{
    const Block *p;

    for (; at != fn->entry && effort > 0; at = at->idom) {
        effort--;
        if (at->npred != 1)
            continue;
        p = at->pred[0];
        if (p->last->op == O_CBR)
            refine(r, v, p->last, p->last->t == at, level);
    }
}

/* The same, on the way from one block to the next. */
static void refine_edge(Range *r, int v, const Block *from, const Block *to,
                        int level)
{
    refine_at(r, v, from, level);
    if (from->last->op == O_CBR)
        refine(r, v, from->last, from->last->t == to, level);
}

/* If x is v plus something, get the range of that. */
static int step_of(int x, int v, int level, Range *step)
{
    const Ins *d;
    int other;

    d = fn->def[x];
    if (!d || (d->op != O_ADD && d->op != O_SUB))
        return 0;
    if (copied(d->a) == v)
        other = d->b;
    else if (d->op == O_ADD && copied(d->b) == v)
        other = d->a;
    else
        return 0;
    *step = range_of(other, d->block, level + 1);
    if (d->op == O_SUB) {
        long lo;

        if (step->lo == LONG_MIN)
            return 0;
        lo = -step->hi;
        step->hi = -step->lo;
        step->lo = lo;
    }
    return 1;
}

/* A variable that changes in a loop: it begins with one value and gets others
 * from itself.  If these only grow, it is never less than at the start,
 * provided that something keeps it from wrapping around; and the other way
 * round. */
static Range range_of_phi(const Ins *i, int level)
{
    Range r, all, x, step, before;
    long most, least, limit, up, down, bound;
    int k, v, arg, grows, shrinks, guess;

    all = whole(i->ty);
    v = i->dst;
    r.lo = LONG_MAX;
    r.hi = LONG_MIN;
    /* what it begins with */
    for (k = 0; k < i->nargs; k++) {
        arg = copied(i->args[k]);
        if (arg == v)
            continue;
        if (!arg)
            return all;
        if (step_of(arg, v, level, &step))
            continue;
        x = range_of(arg, i->from[k], level + 1);
        refine_edge(&x, arg, i->from[k], i->block, level);
        if (x.lo < r.lo)
            r.lo = x.lo;
        if (x.hi > r.hi)
            r.hi = x.hi;
    }
    if (r.lo > r.hi)
        return all;
    /* which way the steps go */
    grows = shrinks = 0;
    for (k = 0; k < i->nargs; k++) {
        arg = copied(i->args[k]);
        if (arg == v || !step_of(arg, v, level, &step))
            continue;
        if (step.lo >= 0)
            grows = 1;
        else if (step.hi <= 0)
            shrinks = 1;
        else
            return all;
    }
    /* If it begins with a number that is not negative, and from such a
     * number every step down leads to such a number, it is never negative.
     * This is tried first, because a comparison without a sign says more
     * of a number that is not negative.  And if it begins well below the
     * largest number, and from such a number every step up leads to such a
     * number, it is always well below: then a sum with it does not wrap
     * around, and a test of the sum says where it is. */
    bound = all.hi - 0x10000;
    for (guess = shrinks ? r.lo >= 0 : r.hi <= bound;; guess = 0) {
        most = LONG_MIN;
        least = LONG_MAX;
        up = down = 0;
        for (k = 0; k < i->nargs; k++) {
            arg = copied(i->args[k]);
            if (arg == v || !step_of(arg, v, level, &step))
                continue;
            /* A step is asked for again here, and the answer may be less
             * than before, as the effort for the question runs out: then
             * nothing is known. */
            if (step.lo >= 0 ? !grows : step.hi > 0 || !shrinks)
                return all;
            /* what is known of the variable before the step, where the
             * step is taken, and after it */
            before = x = all;
            if (guess && shrinks)
                before.lo = 0;
            if (guess && grows)
                before.hi = bound;
            refine_edge(&before, v, i->from[k], i->block, level);
            if (step.lo >= 0) {
                if (add_longs(before.hi, step.hi, i->ty, &limit))
                    x.hi = limit;
                refine_edge(&x, arg, i->from[k], i->block, level);
                if (x.hi > most)
                    most = x.hi;
                if (step.hi > up)
                    up = step.hi;
            } else {
                if (add_longs(before.lo, step.lo, i->ty, &limit))
                    x.lo = limit;
                refine_edge(&x, arg, i->from[k], i->block, level);
                if (x.lo < least)
                    least = x.lo;
                if (step.lo < down)
                    down = step.lo;
            }
        }
        if (!guess || (grows && shrinks)
            || (shrinks ? least >= 0 : most <= bound))
            break;
    }
    if (grows && shrinks)
        return all;
    if (grows) {
        if (most > r.hi)
            r.hi = most;
        /* it is at most r.hi, so the next step wraps only from there */
        if (r.hi == all.hi || !add_longs(r.hi, up, i->ty, &limit))
            return all;
    }
    if (shrinks) {
        if (least < r.lo)
            r.lo = least;
        if (r.lo == all.lo || !add_longs(r.lo, down, i->ty, &limit))
            return all;
    }
    return r;
}

static Range range_of(int v, const Block *at, int level)
{
    Range r, a, b, w;
    const Ins *i;
    long c;

    v = copied(v);
    i = fn->def[v];
    r = w = whole(fn->type[v]);
    if (!i || fn->type[v] > I64 || level > 8 || effort <= 0)
        return r;
    effort--;
    switch (i->op) {
    case O_ICONST:
        r.lo = r.hi = i->ty == I32 ? (long)(int)i->imm : i->imm;
        return r;
    case O_PHI:
        if (in_progress[v])
            return r;
        in_progress[v] = 1;
        r = range_of_phi(i, level);
        in_progress[v] = 0;
        break;
    case O_ADD:
        a = range_of(i->a, at, level + 1);
        b = range_of(i->b, at, level + 1);
        if (!add_longs(a.lo, b.lo, i->ty, &r.lo)
            || !add_longs(a.hi, b.hi, i->ty, &r.hi))
            r = w;
        break;
    case O_SUB:
        a = range_of(i->a, at, level + 1);
        b = range_of(i->b, at, level + 1);
        if (b.lo == LONG_MIN || !add_longs(a.lo, -b.hi, i->ty, &r.lo)
            || !add_longs(a.hi, -b.lo, i->ty, &r.hi))
            r = w;
        break;
    case O_MUL:
        a = range_of(i->a, at, level + 1);
        b = range_of(i->b, at, level + 1);
        if (a.lo >= 0 && b.lo >= 0 && (b.hi == 0 || a.hi <= w.hi / b.hi)) {
            r.lo = a.lo * b.lo;
            r.hi = a.hi * b.hi;
        }
        break;
    case O_AND:
        a = range_of(i->a, at, level + 1);
        b = range_of(i->b, at, level + 1);
        if (a.lo >= 0 || b.lo >= 0) {
            r.lo = 0;
            if (a.lo >= 0)
                r.hi = a.hi;
            if (b.lo >= 0 && b.hi < r.hi)
                r.hi = b.hi;
        }
        break;
    case O_DIV:
    case O_UDIV:
    case O_MOD:
    case O_UMOD:
    case O_SHR:
    case O_SAR:
        b = range_of(i->b, at, level + 1);
        c = b.lo;
        if (b.lo != b.hi || c <= 0)
            break;
        a = range_of(i->a, at, level + 1);
        if (i->op == O_UMOD || (i->op == O_MOD && a.lo >= 0)) {
            r.lo = 0;
            r.hi = c - 1;
            if (a.lo >= 0 && a.hi < r.hi)
                r.hi = a.hi;
        } else if (i->op == O_MOD) {
            r.lo = 1 - c;
            r.hi = c - 1;
        } else if (i->op == O_DIV || (i->op == O_UDIV && a.lo >= 0)) {
            r.lo = a.lo / c;
            r.hi = a.hi / c;
        } else if (i->op == O_UDIV) {
            if (c > 1) {              /* the upper half cannot be reached */
                r.lo = 0;
                r.hi = i->ty == I32 ? (long)(0xffffffffUL / (unsigned long)c)
                    : (long)(~0UL / (unsigned long)c);
            }
        } else if (c < (i->ty == I32 ? 32 : 64)) {
            if (a.lo >= 0 || i->op == O_SAR) {
                r.lo = a.lo < 0 ? ~(~a.lo >> c) : a.lo >> c;
                r.hi = a.hi < 0 ? ~(~a.hi >> c) : a.hi >> c;
            } else {
                r.lo = 0;
                r.hi = i->ty == I32 ? (long)(0xffffffffUL >> c)
                    : (long)(~0UL >> c);
            }
        }
        break;
    case O_SEXT32:
        r = range_of(i->a, at, level + 1);
        break;
    case O_ZEXT32:
        r = range_of(i->a, at, level + 1);
        if (r.lo < 0) {
            r.lo = 0;
            r.hi = 0xffffffffL;
        }
        break;
    case O_ZEXT8: r.lo = 0; r.hi = 0xff; break;
    case O_ZEXT16: r.lo = 0; r.hi = 0xffff; break;
    case O_SEXT8: r.lo = -0x80; r.hi = 0x7f; break;
    case O_SEXT16: r.lo = -0x8000; r.hi = 0x7fff; break;
    case O_SET: r.lo = 0; r.hi = 1; break;
    case O_LOAD:
        switch (i->mt) {
        case T_UCHAR: r.lo = 0; r.hi = 0xff; break;
        case T_USHORT: r.lo = 0; r.hi = 0xffff; break;
        case T_SCHAR: r.lo = -0x80; r.hi = 0x7f; break;
        case T_SHORT: r.lo = -0x8000; r.hi = 0x7fff; break;
        }
        break;
    }
    refine_at(&r, v, at, level);
    return r.lo > r.hi ? w : r;       /* it is never used here */
}

static int same_value(int v, int w)
{
    long a, b;

    v = copied(v);
    w = copied(w);
    return v == w || (fn->type[v] == fn->type[w] && is_const(v, &a)
                      && is_const(w, &b) && a == b);
}

/* Which of less (1), equal (2) and greater (4) make the condition true? */
static int outcomes(int cc)
{
    switch (cc) {
    case CC_EQ: return 2;
    case CC_NE: return 5;
    case CC_LT: case CC_ULT: return 1;
    case CC_LE: case CC_ULE: return 3;
    case CC_GE: case CC_UGE: return 6;
    }
    return 4;
}

/* A question: is a cc b, both of the type ty?  What is meant is a widened by
 * the instruction wide_a, if that is not 0, and the same for b. */
typedef struct Question {
    int a, b, cc, ty;
    int wide_a, wide_b;
} Question;

/* Is v the value w, widened by `wide`? */
static int is_widened(int v, int w, int wide)
{
    const Ins *d;
    long x, y;

    if (!wide)
        return same_value(v, w);
    if (is_const(copied(v), &x) && is_const(copied(w), &y))
        return x == extend_const(wide, y);
    d = fn->def[copied(v)];
    return d && d->op == wide && same_value(d->a, w);
}

/* What a can still be to b, of outcomes(), when control goes from p to its
 * successor `to` and it was one of `can` before. */
static int learn(const Question *q, const Block *p, const Block *to, int can)
{
    const Ins *c;
    int cc, wants_order;

    c = p->last;
    wants_order = q->cc != CC_EQ && q->cc != CC_NE;
    if (c->op != O_CBR || c->ty != q->ty || c->t == c->f)
        return can;
    cc = c->t == to ? c->cc : invert_cc(c->cc);
    if (is_widened(c->a, q->b, q->wide_b) && is_widened(c->b, q->a, q->wide_a))
        cc = swap_cc(cc);
    else if (!is_widened(c->a, q->a, q->wide_a)
             || !is_widened(c->b, q->b, q->wide_b))
        return can;
    if (cc != CC_EQ && cc != CC_NE && wants_order
        && (cc >= CC_ULT) != (q->cc >= CC_ULT))
        return can;
    if (!wants_order && cc != CC_EQ && cc != CC_NE)
        return can & (outcomes(cc) == 1 || outcomes(cc) == 4 ? 5 : 7);
    return can & outcomes(cc);
}

/* 1 if all that is possible makes the answer yes, 0 if no, or -1 */
static int answer(const Question *q, int can)
{
    return !(can & outcomes(q->cc)) ? 0 : !(can & ~outcomes(q->cc)) ? 1 : -1;
}

/* Has v its value before `at` is entered, so that it is the same on each way
 * that leads there?  One that is computed after it is another in each round of
 * a loop. */
static int is_from_before(int v, const Block *at)
{
    const Ins *d;

    d = fn->def[v];
    return d && (!d->block || (d->block != at && dominates(d->block, at)));
}

static int known_in(const Block *at, const Question *q, int can, int level);

/* The answer in `at`, where a, b or both come together from the blocks that
 * lead there: the one that is the same on all ways. */
static int known_on_all(const Block *at, const Question *q, int can,
                        const Ins *a, const Ins *b, int level)
{
    Question on;
    int k, r, all;
    long x, y;

    if (level > 2 || at->npred > 8 || (!a && !is_from_before(q->a, at))
        || (!b && !is_from_before(q->b, at)))
        return -1;
    all = -1;
    for (k = 0; k < at->npred; k++) {
        on = *q;
        if (a)
            on.a = copied(phi_arg(a, at->pred[k]));
        if (b)
            on.b = copied(phi_arg(b, at->pred[k]));
        if (is_const(on.a, &x) && is_const(on.b, &y))
            r = compare_ints(on.cc, on.ty, extend_const(on.wide_a, x),
                             extend_const(on.wide_b, y));
        else
            r = known_in(at->pred[k], &on,
                         learn(&on, at->pred[k], at, can), level + 1);
        if (r < 0 || (k > 0 && r != all))
            return -1;
        all = r;
    }
    return all;
}

/* If *v is the PHI of the block `at`, or that widened, return the PHI; then
 * *v is it and *wide how it is widened. */
static const Ins *phi_in(const Block *at, int *v, int *wide)
{
    const Ins *d, *e;

    d = fn->def[*v];
    if (!d || !d->block)
        return NULL;
    if ((d->op == O_SEXT32 || d->op == O_ZEXT32) && !*wide) {
        e = fn->def[copied(d->a)];
        if (!e || e->op != O_PHI || e->block != at)
            return NULL;
        *wide = d->op;
        *v = e->dst;
        return e;
    }
    return d->op == O_PHI && d->block == at ? d : NULL;
}

/* The answer in the block `at`, by the branches that lead there. */
static int known_in(const Block *at, const Question *question, int can,
                    int level)
{
    const Ins *a, *b;
    Question asked, *q;

    asked = *question;
    q = &asked;
    for (;;) {
        if (answer(q, can) >= 0)
            return answer(q, can);
        if (at == fn->entry || effort-- <= 0)
            return -1;
        if (at->npred == 1) {
            can = learn(q, at->pred[0], at, can);
        } else {
            a = phi_in(at, &q->a, &q->wide_a);
            b = phi_in(at, &q->b, &q->wide_b);
            if (a || b)
                return known_on_all(at, q, can, a, b, level);
        }
        at = at->idom;
    }
}

/* The two values that the branch i compares were compared before, by the
 * branches that lead to it: is its outcome certain by that?  1 if it is
 * taken, 0 if not, and -1 if it is not known.  What is less with a sign may
 * be greater without one, so those two say nothing of each other. */
static int known_before(const Ins *i)
{
    Question q;

    q.a = copied(i->a);
    q.b = copied(i->b);
    q.cc = i->cc;
    q.ty = i->ty;
    q.wide_a = q.wide_b = 0;
    return known_in(i->block, &q, 7, 0);
}

/* An index is right as well if it is a number of steps below another one that
 * is, or below the length itself: v[i - 1] where i is not 0, and v[i] in
 * for (i = v.len; i-- > 0;).  The four functions below find that out.  They
 * ask at the beginning of the block `at`, or, if `to` is not NULL, on the way
 * from it to that one.  A PHI has a property if it begins with it and each
 * way round the loop keeps it; while that is being found out, in_progress has
 * the bit of the question. */
enum { LEAST = 1, NOT_MOST = 2, BELOW_LOW = 4, BELOW = 8 };
#define DEEPEST 7                     /* questions within questions */

/* The branch before the place *at, *to, which becomes the place before that
 * branch; *cc is what the branch says of its a and b.  NULL if there is none
 * any more. */
static const Ins *branch_before(const Block **at, const Block **to, int *cc)
{
    const Ins *i;

    while (effort-- > 0) {
        i = *to ? (*at)->last : NULL;
        if (i && i->op == O_CBR && i->ty <= I64 && i->t != i->f) {
            *cc = i->t == *to ? i->cc : invert_cc(i->cc);
            *to = NULL;
            return i;
        }
        *to = NULL;
        if (*at == fn->entry)
            break;
        if ((*at)->npred == 1) {
            *to = *at;
            *at = (*at)->pred[0];
        } else {
            *at = (*at)->idom;
        }
    }
    return NULL;
}

/* If v is w + c for a constant c that is not 0, return w, or else 0. */
static int moved_from(int v, long *c)
{
    const Ins *d;

    d = fn->def[v];
    if (!d || (d->op != O_ADD && d->op != O_SUB)
        || !is_const(copied(d->b), c)
        || *c == 0 || *c < (d->ty == I32 ? -INT_MAX : -LONG_MAX))
        return 0;
    if (d->op == O_SUB)
        *c = -*c;
    return copied(d->a);
}

/* Is the I64 v at least k, which is more than 0, as numbers without a sign?
 * If k is 0, the question is another one: is v not the largest number, so
 * that v + 1 does not wrap around? */
static int is_least(int v, long k, const Block *at, const Block *to,
                    int level)
{
    const Block *b, *next;
    const Ins *i;
    long c;
    int cc, other, n, arg, good, mark;

    v = copied(v);
    if (level > DEEPEST)
        return 0;
    if (is_const(v, &c))
        return k ? c >= k : c != -1;
    b = at;
    next = to;
    while ((i = branch_before(&b, &next, &cc)) != NULL) {
        if (i->ty != I64)
            continue;
        if (same_value(i->a, v)) {
            other = i->b;
        } else if (same_value(i->b, v)) {
            other = i->a;
            cc = swap_cc(cc);
        } else {
            continue;
        }
        if (k == 0) {
            if (cc == CC_ULT)
                return 1;
        } else if (!is_const(copied(other), &c)) {
            if (k == 1 && cc == CC_UGT)
                return 1;
        } else if ((cc == CC_NE && c == 0 && k == 1)
                   || (cc == CC_UGT && (unsigned long)c >= (unsigned long)k - 1)
                   || (cc == CC_UGE && (unsigned long)c >= (unsigned long)k)) {
            return 1;
        }
    }
    i = fn->def[v];
    mark = k ? LEAST : NOT_MOST;
    if (!i || i->op != O_PHI || (in_progress[v] & mark))
        return k && range_of(v, at, level).lo >= k;
    in_progress[v] |= (char)mark;
    good = 1;
    for (n = 0; n < i->nargs && good; n++) {
        arg = copied(i->args[n]);
        if (arg != v)
            good = k && moved_from(arg, &c) == v && c == 1
                ? is_least(v, 0L, i->from[n], i->block, level + 1)
                : is_least(arg, k, i->from[n], i->block, level + 1);
    }
    in_progress[v] &= (char)~mark;
    return good || (k && range_of(v, at, level).lo >= k);
}

/* Is v the lower half of the I64 len? */
static int is_low_half(int v, int len)
{
    const Ins *d;

    d = fn->def[copied(v)];
    return d && d->op == O_TRUNC && same_value(d->a, len);
}

/* Is the I32 v less than len, a number without a sign, unless it is
 * negative? */
static int is_below_low(int v, int len, const Block *at, const Block *to,
                        int level)
{
    const Block *b, *next;
    const Ins *i;
    Range r;
    long c;
    int cc, n, arg, good, base, never;    /* is it negative */

    v = copied(v);
    if (level > DEEPEST || !fn->def[v])
        return 0;
    base = moved_from(v, &c);
    if (base && c < 0
        && (is_low_half(base, len)
            || (range_of(base, at, level).lo >= 0
                && is_below_low(base, len, at, to, level + 1))))
        return 1;
    b = at;
    next = to;
    while ((i = branch_before(&b, &next, &cc)) != NULL)
        if (i->ty == I32
            && ((same_value(i->a, v) && is_low_half(i->b, len)
                 && (cc == CC_LT || cc == CC_ULT))
                || (same_value(i->b, v) && is_low_half(i->a, len)
                    && (cc == CC_GT || cc == CC_UGT))))
            return 1;
    i = fn->def[v];
    if (i->op != O_PHI || (in_progress[v] & BELOW_LOW)
        || !is_from_before(copied(len), i->block))
        return 0;
    never = range_of(v, i->block, level).lo >= 0;
    in_progress[v] |= BELOW_LOW;
    good = 1;
    for (n = 0; n < i->nargs && good; n++) {
        arg = copied(i->args[n]);
        if (arg == v)
            continue;
        if (moved_from(arg, &c) == v && c < 0) {
            r = whole(I32);
            refine_edge(&r, v, i->from[n], i->block, level);
            good = never || r.lo >= 0;
        } else {
            good = is_below_low(arg, len, i->from[n], i->block, level + 1);
        }
    }
    in_progress[v] &= ~BELOW_LOW;
    return good;
}

/* Is the I64 v less than len, both without a sign, or, if not `strict`, no
 * more than it? */
static int is_below(int v, int len, int strict, const Block *at,
                    const Block *to, int level)
{
    Question q;
    const Block *b, *next;
    const Ins *i;
    long c;
    int n, arg, good, cc;

    v = copied(v);
    if (level > DEEPEST || effort <= 0)
        return 0;
    if (same_value(v, len))
        return !strict;
    q.a = v;
    q.b = copied(len);
    q.cc = strict ? CC_ULT : CC_ULE;
    q.ty = I64;
    q.wide_a = q.wide_b = 0;
    if (known_in(at, &q, to ? learn(&q, at, to, 7) : 7, 1) == 1)
        return 1;
    /* less than something that is no more than len */
    b = at;
    next = to;
    while ((i = branch_before(&b, &next, &cc)) != NULL) {
        if (i->ty != I64)
            continue;
        if (copied(i->a) == v && cc == CC_ULT)
            arg = i->b;
        else if (copied(i->b) == v && cc == CC_UGT)
            arg = i->a;
        else
            continue;
        if (is_below(arg, len, 0, at, to, level + 1))
            return 1;
    }
    i = fn->def[v];
    if (!i)
        return 0;
    switch (i->op) {
    case O_ICONST:
        if (i->imm < 0 || i->imm == LONG_MAX)
            return 0;
        c = strict ? i->imm + 1 : i->imm;
        return !c || is_least(len, c, at, to, level + 1);
    case O_SEXT32:
    case O_ZEXT32:
        return range_of(i->a, at, level).lo >= 0
            && is_below_low(i->a, len, at, to, level + 1);
    case O_ADD:
    case O_SUB:
        arg = moved_from(v, &c);
        return arg && c < 0 && is_least(arg, -c, at, to, level + 1)
            && is_below(arg, len, 0, at, to, level + 1);
    }
    if (i->op != O_PHI || (in_progress[v] & BELOW)
        || !is_from_before(q.b, i->block))
        return 0;
    in_progress[v] |= BELOW;
    good = 1;
    for (n = 0; n < i->nargs && good; n++) {
        arg = copied(i->args[n]);
        if (arg != v)
            good = moved_from(arg, &c) == v && c < 0
                ? is_least(v, -c, i->from[n], i->block, level + 1)
                : is_below(arg, len, strict, i->from[n], i->block, level + 1);
    }
    in_progress[v] &= ~BELOW;
    return good;
}

/* The outcome of the branch i, a comparison without a sign, by all this: 1,
 * 0, or -1 if it is not known. */
static int known_by_steps(const Ins *i)
{
    int cc, a, b, side;

    if (i->ty != I64)
        return -1;
    cc = i->cc;
    a = i->a;
    b = i->b;
    for (side = 0; side < 2; side++) {
        effort = 1000;
        if (is_below(a, b, cc == CC_ULT || cc == CC_UGE, i->block, NULL, 0))
            return cc == CC_ULT || cc == CC_ULE;
        cc = swap_cc(cc);
        a = i->b;
        b = i->a;
    }
    return -1;
}

static void decide(Ins *i, int taken)
{
    i->op = O_JMP;
    if (!taken)
        i->t = i->f;
    i->f = NULL;
    i->a = i->b = 0;
}

/* Note which divisions by a constant are of numbers that are never negative:
 * those need no care for how they round. */
static void mark_divisions(Block *b)
{
    Ins *i;
    long c;

    for (i = b->first; i; i = i->next)
        if ((i->op == O_DIV || i->op == O_MOD) && is_const(i->b, &c)) {
            effort = 500;
            i->imm = range_of(i->a, b, 0).lo >= 0;
        }
}

/* Remove comparisons whose outcome is certain: of values that were compared
 * before, and unsigned ones, as checks of indexes are, by what the values can
 * be.  Returns whether there were any. */
static int remove_checks(void)
{
    Block *b;
    Ins *i;
    Range x, y;
    int k, cc, known, any;

    in_progress = ir_alloc((size_t)(fn->nvregs + 1));
    any = 0;
    for (k = 0; k < fn->nblocks; k++) {
        b = fn->block[k];
        mark_divisions(b);
        i = b->last;
        if (i->op != O_CBR || i->ty > I64 || i->t == i->f)
            continue;
        effort = 200;
        known = known_before(i);
        if (known >= 0) {
            decide(i, known);
            any = 1;
            continue;
        }
        if (i->cc < CC_ULT)
            continue;
        effort = 2000;
        x = range_of(i->a, b, 0);
        y = range_of(i->b, b, 0);
        cc = i->cc;
        if (x.lo < 0 || y.lo < 0)
            known = -1;
        else if (cc == CC_ULT || cc == CC_UGE)
            known = x.hi < y.lo ? cc == CC_ULT
                : x.lo >= y.hi ? cc == CC_UGE : -1;
        else
            known = x.hi <= y.lo ? cc == CC_ULE
                : x.lo > y.hi ? cc == CC_UGT : -1;
        if (known < 0)
            known = known_by_steps(i);
        if (known < 0)
            continue;
        decide(i, known);
        any = 1;
    }
    if (any) {
        find_order();
        find_dominators();
    }
    return any;
}

/* An index is widened to 64 bits before it is added to an address.  If it
 * cannot be negative, this can be done with zeros, which are often there
 * already.  And if i + 1 does not overflow, it is as well to widen i and add
 * 1 then, which the address does by itself. */
static void widen_indexes(void)
{
    Block *b;
    Ins *i, *d;
    Range r, sum;
    long c;
    int k;

    for (k = 0; k < fn->nblocks; k++) {
        b = fn->block[k];
        for (i = b->first; i; i = i->next) {
            if (i->op != O_SEXT32)
                continue;
            d = fn->def[copied(i->a)];
            effort = 300;
            if (d && d->op == O_ADD && is_const(d->b, &c)) {
                r = range_of(d->a, b, 0);
                sum = r;
                if (add_longs(r.lo, c, I32, &sum.lo)
                    && add_longs(r.hi, c, I32, &sum.hi)) {
                    i->a = add_ins(i, r.lo >= 0 ? O_ZEXT32 : O_SEXT32, I64,
                                   d->a, 0);
                    i->b = iconst(I64, c);
                    i->op = O_ADD;
                    changed = 1;
                    continue;
                }
            }
            if (range_of(i->a, b, 0).lo >= 0) {
                i->op = O_ZEXT32;
                changed = 1;
            }
        }
    }
}

/* ---- loops ---- */

/* The block before a loop, made if there is none. */
static Block *preheader(Block *head)
{
    Block *p, *b;
    Ins *i, *phi, *j;
    int k, n, same;

    p = NULL;
    n = 0;
    for (k = 0; k < head->npred; k++)
        if (!dominates(head, head->pred[k])) {
            p = head->pred[k];
            n++;
        }
    if (n == 1 && p->last->op == O_JMP)
        return p;
    b = new_block();
    j = new_ins(O_JMP, 0, 0, 0, 0);
    j->t = head;
    append(b, j);
    b->depth = head->depth - 1;
    for (i = head->first; i && i->op == O_PHI; i = i->next) {
        phi = new_ins(O_PHI, i->ty, new_vreg(i->ty), 0, 0);
        phi->args = ir_alloc((size_t)n * sizeof *phi->args);
        phi->from = ir_alloc((size_t)n * sizeof *phi->from);
        same = 0;
        for (k = 0; k < i->nargs; k++)
            if (!dominates(head, i->from[k])) {
                phi->args[phi->nargs] = i->args[k];
                phi->from[phi->nargs++] = i->from[k];
            } else {
                i->args[same] = i->args[k];
                i->from[same++] = i->from[k];
            }
        i->nargs = same;
        add_phi_arg(i, b, phi->dst);
        insert_before(j, phi);
    }
    for (k = 0; k < head->npred; k++)
        if (!dominates(head, head->pred[k]))
            redirect(head->pred[k], head, b);
    return b;
}

static int is_invariant(const Ins *i, const int *mark, int id)
{
    int k, v;
    Ins *d;

    for (k = 0; k < 2; k++) {
        v = k ? i->b : i->a;
        if (!v)
            continue;
        d = fn->def[v];
        if (!d)
            return 0;
        if (d->block && d->block->id < fn->nblocks
            && mark[d->block->id] == id)
            return 0;
    }
    return 1;
}

static int worth_moving(const Ins *i)
{
    long c;

    switch (i->op) {
    case O_DIV: case O_MOD: case O_UDIV: case O_UMOD:
        return 0;                     /* might trap */
    case O_TRUNC:
        return 0;
    case O_ADD:
        return !is_const(i->b, &c);   /* folds into addresses */
    }
    if (is_thread_address(i->a) || is_thread_address(i->b))
        return 0;
    return is_pure(i);
}

static void move_invariants(void)
{
    Block **list, *head, *pre, *b;
    int *mark, k, n, j, m, writes, calls, again, total;
    Ins *i, *next, *d;
    int kinds;

    find_loops();
    for (k = fn->nblocks - 1; k > 0; k--)
        if (is_loop(fn->block[k]))
            preheader(fn->block[k]);
    find_order();
    find_loops();
    find_escapes();
    total = fn->nblocks;
    list = ir_alloc((size_t)(total + 1) * sizeof *list);
    mark = ir_alloc((size_t)(total + 1) * sizeof *mark);
    /* inner loops first: their headers come later */
    for (k = total - 1; k > 0; k--) {
        head = fn->block[k];
        if (!is_loop(head))
            continue;
        n = loop_blocks(head, list, mark, k + 1);
        pre = preheader(head);
        writes = calls = 0;
        for (j = 0; j < n; j++)
            for (i = list[j]->first; i; i = i->next) {
                writes += i->op == O_STORE || i->op == O_MEMCPY;
                calls += i->op == O_CALL || i->op == O_ASM;
            }
        do {
            again = 0;
            for (j = 0; j < n; j++) {
                b = list[j];
                for (i = b->first; i; i = next) {
                    next = i->next;
                    if (!is_invariant(i, mark, k + 1))
                        continue;
                    if (i->op == O_LOAD && !i->vol) {
                        /* it must be safe to do it early, and nothing in
                         * the loop may change it */
                        d = fn->def[i->a];
                        kinds = d && !d->block ? d->op : 0;
                        if (kinds != O_SLOT && kinds != O_SYM
                            && kinds != O_ARGA && b != head)
                            continue;
                        if (calls && (kinds != O_SLOT || escapes[d->slot]))
                            continue;
                        if (writes) {
                            Ins *w;

                            for (m = 0; m < n; m++) {
                                for (w = list[m]->first; w; w = w->next) {
                                    if (w->op == O_MEMCPY)
                                        break;
                                    if (w->op == O_STORE
                                        && may_overlap(i->a, i->disp,
                                                       (long)mem_size(i->mt),
                                                       w->a, w->disp,
                                                       (long)mem_size(w->mt)))
                                        break;
                                }
                                if (w)
                                    break;
                            }
                            if (m < n)
                                continue;
                        }
                    } else if (!worth_moving(i)) {
                        continue;
                    }
                    remove_ins(i);
                    insert_before(pre->last, i);
                    again = 1;
                    changed = 1;
                }
            }
        } while (again);
    }
}

/* ---- the round before ----
 *
 * `while (a * a + b * b <= 4.0) { t = a * a - b * b; ... }` has its test
 * before the loop and at the end of each round.  The round then computes
 * a * a again, although the test before it did: only the first time, that
 * was another test.  So what a round computes from the loop's variables, and
 * the round before computed at its end from what they were going to be, is
 * taken from there, and for the first round it is computed before the loop.
 * The value numbering that follows finds it there, if the first test had it. */

/* The instruction like i with a and b, that is done whenever `end` is. */
static Ins *done_before(const Ins *i, int a, int b, Block *end, Block *head)
{
    Block *at;
    Ins *j;

    for (at = end; ; at = at->idom) {
        for (j = at->first; j; j = j->next)
            if (j->op == i->op && j->ty == i->ty && j->cc == i->cc
                && j->imm == i->imm && j != i
                && ((j->a == a && j->b == b)
                    || (is_commutative(i->op) && j->a == b && j->b == a)))
                return j;
        if (at == head)
            return NULL;
    }
}

static void use_round_before(void)
{
    Block *head, *pre, *latch;
    Ins *i, *next, *d, *j, *e;
    int k, n, v, was[2], first[2], any;

    for (k = 1; k < fn->nblocks; k++) {
        head = fn->block[k];
        if (!is_loop(head) || head->npred != 2)
            continue;
        n = dominates(head, head->pred[0]);
        pre = head->pred[n];
        latch = head->pred[!n];
        if (dominates(head, pre) || !dominates(head, latch)
            || pre->last->op != O_JMP)
            continue;
        for (i = head->first; i; i = next) {
            next = i->next;
            if (i->op == O_PHI || !worth_moving(i))
                continue;
            any = 0;
            for (n = 0; n < 2; n++) {
                v = n ? i->b : i->a;
                d = v ? fn->def[v] : NULL;
                was[n] = first[n] = v;
                if (d && d->op == O_PHI && d->block == head) {
                    was[n] = phi_arg(d, latch);
                    first[n] = phi_arg(d, pre);
                    any = 1;
                } else if (v && (!d || d->block == head)) {
                    break;            /* computed in this round */
                }
            }
            j = n == 2 && any ? done_before(i, was[0], was[1], latch, head)
                : NULL;
            if (!j)
                continue;
            e = new_ins(i->op, i->ty, new_vreg(i->ty), first[0], first[1]);
            e->cc = i->cc;
            e->imm = i->imm;
            e->at = i->at;
            insert_before(pre->last, e);
            remove_ins(i);
            i->op = O_PHI;
            i->a = i->b = i->cc = 0;
            i->imm = 0;
            i->args = ir_alloc(2 * sizeof *i->args);
            i->from = ir_alloc(2 * sizeof *i->from);
            i->nargs = 0;
            insert_before(head->first, i);
            add_phi_arg(i, pre, e->dst);
            add_phi_arg(i, latch, j->dst);
            changed = 1;
        }
    }
}

/* ---- multiples ----
 *
 * In `for (i = 0; i < n; i++) sum += a[i].count;` the place of a[i] is i times
 * the size of an element.  Instead of multiplying in each round, a value goes
 * along with i that is this product: it begins as the product for the first
 * i, and where i gets its step, it gets the step times the size.  If i is
 * widened before, this is only right if i does not wrap around.  What a
 * symbol's address is added to goes along in the same way, as no addressing
 * mode has room for both. */

typedef struct Multiple {
    Ins *at;                  /* the multiplication, or the sum */
    Ins *of;                  /* the PHI it goes along with */
    Ins *next;                /* where that gets its step */
    int wide;                 /* how it is widened first: O_SEXT32, or 0 */
    long step, by;
    long more;                /* what is added to the PHI before */
    int base;                 /* the address that this is added to, or 0 */
    int with;                 /* the PHI that was made for it */
} Multiple;

enum { MAX_MULTIPLES = 64 };

/* The step of the PHI k of a loop: k = PHI(first, k + *step).  NULL if it is
 * not of that kind. */
static Ins *step_ins(const Ins *k, long *step)
{
    Ins *d, *next;
    int j, outside;

    next = NULL;
    outside = 0;
    for (j = 0; j < k->nargs; j++) {
        if (!dominates(k->block, k->from[j])) {
            outside++;
            continue;
        }
        d = fn->def[copied(k->args[j])];
        if (!d || !d->block || d->op != O_ADD || copied(d->a) != k->dst
            || !is_const(d->b, step) || (next && next != d))
            return NULL;
        next = d;
    }
    return outside == 1 ? next : NULL;
}

/* Is v the PHI k plus a number?  If k is widened on the way, by m->wide, then
 * only if neither the sum nor the next k can wrap around. */
static int goes_along(int v, const Ins *k, const Block *head, Multiple *m)
{
    Ins *d;
    Range r;
    long c, sum, inner;
    const Block *at;

    m->wide = 0;
    m->more = inner = 0;
    at = NULL;
    for (;;) {
        v = copied(v);
        d = fn->def[v];
        if (v == k->dst)
            break;
        if (!d || !d->block)
            return 0;
        if (d->op == O_ADD && is_const(d->b, &c)) {
            if (!fold(O_ADD, d->ty, m->wide ? inner : m->more, c,
                      m->wide ? &inner : &m->more))
                return 0;
        } else if ((d->op == O_SEXT32 || d->op == O_ZEXT32) && !m->wide) {
            m->wide = d->op;
            at = d->block;
        } else {
            return 0;
        }
        v = d->a;
    }
    if (!m->wide)
        return 1;
    effort = 300;
    r = range_of(k->dst, head, 0);
    if (!add_longs(r.lo, m->step, I32, &sum)
        || !add_longs(r.hi, m->step, I32, &sum)
        || (m->wide == O_ZEXT32 && r.lo < 0))
        return 0;
    r = range_of(k->dst, at, 0);
    if (!add_longs(r.hi, inner, I32, &sum)
        || !add_longs(r.lo, inner, I32, &sum)
        || (m->wide == O_ZEXT32 && sum < 0))
        return 0;
    m->more += inner;
    return 1;
}

/* A value that begins as `first` before the loop of the PHI m->of, and gets
 * `step` more where that gets its own step. */
static int new_companion(const Multiple *m, int ty, int first, long step)
{
    const Ins *k;
    Ins *phi;
    int j, later;

    k = m->of;
    phi = new_ins(O_PHI, ty, new_vreg(ty), 0, 0);
    phi->args = ir_alloc((size_t)k->nargs * sizeof *phi->args);
    phi->from = ir_alloc((size_t)k->nargs * sizeof *phi->from);
    later = add_ins(m->next->next, O_ADD, ty, phi->dst, iconst(ty, step));
    for (j = 0; j < k->nargs; j++) {
        phi->from[j] = k->from[j];
        phi->args[j] = dominates(k->block, k->from[j]) ? later : first;
    }
    phi->nargs = k->nargs;
    insert_before(k->block->first, phi);
    return phi->dst;
}

/* The block before the loop of the PHI k. */
static Block *before_loop(const Ins *k, int *first)
{
    int j;

    for (j = 0; dominates(k->block, k->from[j]); j++)
        ;
    *first = k->args[j];
    return k->from[j];
}

/* Find the multiplications of a loop's PHIs by numbers. */
static int find_multiples(Multiple *found)
{
    Block **list, *head;
    Ins *i, *k, *d;
    Multiple m;
    int *mark, h, j, n, nfound;
    long c;

    list = ir_alloc((size_t)(fn->nblocks + 1) * sizeof *list);
    mark = ir_alloc((size_t)(fn->nblocks + 1) * sizeof *mark);
    in_progress = ir_alloc((size_t)(fn->nvregs + 1));
    c = 0;
    nfound = 0;
    for (h = 1; h < fn->nblocks; h++) {
        head = fn->block[h];
        if (!is_loop(head))
            continue;
        n = loop_blocks(head, list, mark, h + 1);
        for (j = 0; j < n; j++)
            for (i = list[j]->first; i; i = i->next) {
                if (i->ty > I64 || nfound == MAX_MULTIPLES)
                    continue;
                /* what is taken from a value of before the loop is that
                 * value and -1 times the rest */
                d = fn->def[i->a];
                m.base = i->op == O_SUB && d
                    && !(d->block && mark[d->block->id] == h + 1) ? i->a : 0;
                if (!m.base && (i->op != O_MUL || !is_const(i->b, &c)))
                    continue;
                for (k = head->first; k && k->op == O_PHI; k = k->next) {
                    m.next = k->ty <= I64 ? step_ins(k, &m.step) : NULL;
                    if (!m.next
                        || !goes_along(m.base ? i->b : i->a, k, head, &m)
                        || (!m.wide && k->ty != i->ty)
                        || (m.base && m.wide))
                        continue;
                    m.at = i;
                    m.of = k;
                    m.by = m.base ? -1 : c;
                    m.with = 0;
                    found[nfound++] = m;
                    break;
                }
            }
    }
    return nfound;
}

static void step_multiples(void)
{
    Multiple found[MAX_MULTIPLES], *m, *o;
    Block *pre;
    Ins *i, *d;
    int n, j, k, h, first, ty, v, old, *made;

    find_order();
    find_dominators();
    find_loops();
    n = find_multiples(found);
    if (!n)
        return;
    old = fn->nvregs;
    made = ir_alloc((size_t)old * sizeof *made);
    for (j = 0; j < n; j++) {
        m = &found[j];
        ty = m->at->ty;
        for (o = found; o < m; o++)
            if (o->with && o->of == m->of && o->wide == m->wide
                && o->by == m->by && o->at->ty == ty && o->base == m->base)
                break;
        if (o < m) {
            m->with = o->with;
            m->step = o->step;
        } else {
            fold(O_MUL, ty, m->step, m->by, &m->step);
            pre = before_loop(m->of, &first);
            if (m->wide)
                first = add_ins(pre->last, m->wide, I64, first, 0);
            first = add_ins(pre->last, O_MUL, ty, first, iconst(ty, m->by));
            if (m->base)
                first = add_ins(pre->last, O_ADD, ty, m->base, first);
            m->with = new_companion(m, ty, first, m->step);
        }
        fold(O_MUL, ty, m->more, m->by, &m->more);
        m->at->op = O_ADD;
        m->at->a = m->with;
        m->at->b = iconst(ty, m->more);
        made[m->at->dst] = j + 1;
        changed = 1;
    }
    /* the sums of these and the address of a symbol */
    k = n;
    for (h = 0; h < fn->nblocks; h++)
        for (i = fn->block[h]->first; i; i = i->next) {
            if (i->op != O_ADD || i->ty != I64 || k == MAX_MULTIPLES)
                continue;
            j = i->a >= NHARD && i->a < old && made[i->a] ? i->a : i->b;
            v = j == i->a ? i->b : i->a;
            d = fn->def[v];
            if (j < NHARD || j >= old || !made[j] || !d || d->block
                || d->op != O_SYM)
                continue;
            m = &found[made[j] - 1];
            for (o = found + n; o < found + k; o++)
                if (o->with && o->base == v && o->of == fn->def[m->with])
                    break;
            if (o == found + k) {
                o->of = fn->def[m->with];
                o->next = m->next;
                o->base = v;
                pre = before_loop(o->of, &first);
                first = add_ins(pre->last, O_ADD, I64, v, first);
                o->with = new_companion(o, I64, first, m->step);
                k++;
            }
            i->a = o->with;
            i->b = iconst(I64, m->more);
        }
}

/* ---- counting down ----
 *
 * `for (i = 0; i < n; i++)`, in a loop that uses i for nothing but to see
 * when it ends: the multiples have taken its place, or there never was more
 * to it.  Then n - i goes around instead, down to 0: the subtraction says
 * when that is reached, and nothing has to be compared.  It ends there only
 * if i gets to n, so i must be below n when the loop is entered: a loop
 * with its test at the end makes one round otherwise, and stops. */

/* Is a < b whenever the loop is entered, from `pre` to `head`?  By the
 * numbers, or by the test before it. */
static int enters_below(int a, int b, int ty, const Block *pre,
                        const Block *head)
{
    const Ins *g;
    long x, y;
    int cc;

    if (is_const(a, &x) && is_const(b, &y))
        return x < y;
    g = pre->last;
    if (g->op == O_JMP && pre->npred == 1) {
        g = pre->pred[0]->last;
        head = pre;
    }
    if (g->op != O_CBR || g->ty != ty || g->t == g->f)
        return 0;
    cc = g->t == head ? g->cc : invert_cc(g->cc);
    return (g->a == a && g->b == b && cc == CC_LT)
        || (g->a == b && g->b == a && cc == CC_GT);
}

static void count_down(void)
{
    Block *head, *pre, *latch;
    Ins *k, *next, *test, *i, *d;
    int b, j, *uses, *u, back, cc, limit, first;
    long step, x, y;

    uses = ir_alloc((size_t)fn->nvregs * sizeof *uses);
    for (b = 0; b < fn->nblocks; b++)
        for (i = fn->block[b]->first; i; i = i->next)
            for (j = 0; (u = use_of(i, j)) != NULL; j++)
                uses[*u]++;
    for (b = 1; b < fn->nblocks; b++) {
        head = fn->block[b];
        if (!is_loop(head) || head->npred != 2)
            continue;
        j = dominates(head, head->pred[0]);
        pre = head->pred[j];
        latch = head->pred[!j];
        test = latch->last;
        if (dominates(head, pre) || !dominates(head, latch)
            || test->op != O_CBR || test->ty > I64 || test->t == test->f)
            continue;
        back = test->t == head ? test->cc : invert_cc(test->cc);
        for (k = head->first; k && k->op == O_PHI; k = k->next) {
            next = step_ins(k, &step);
            if (!next || step != 1 || next->a != k->dst
                || phi_arg(k, latch) != next->dst || k->ty != test->ty
                || uses[k->dst] != 1 || uses[next->dst] != 2
                || (test->a == next->dst) == (test->b == next->dst))
                continue;
            cc = test->a == next->dst ? back : swap_cc(back);
            limit = test->a == next->dst ? test->b : test->a;
            first = phi_arg(k, pre);
            d = fn->def[limit];
            if (!d || (d->block && !dominates(d->block, pre))
                || (cc != CC_NE
                    && (cc != CC_LT
                        || !enters_below(first, limit, k->ty, pre, head))))
                continue;
            if (is_const(limit, &y) && is_const(first, &x)
                && fold(O_SUB, k->ty, y, x, &x)) {
                first = iconst(k->ty, x);
            } else {
                i = new_ins(O_SUB, k->ty, new_vreg(k->ty), limit, first);
                i->at = test->at;
                insert_before(pre->last, i);
                first = i->dst;
            }
            for (j = 0; j < k->nargs; j++)
                if (k->from[j] == pre)
                    k->args[j] = first;
            next->b = iconst(k->ty, -1L);
            remove_ins(next);
            insert_before(test, next);
            test->a = next->dst;
            test->b = iconst(k->ty, 0L);
            test->cc = test->t == head ? CC_NE : CC_EQ;
            break;
        }
    }
}

/* ---- steps ----
 *
 * In `n += s[i++];` the next i is computed before the present one is used, so
 * that both exist at once, need a register each, and one has to be copied to
 * the other in each round.  If the step is made after the last use of the old
 * value, both can be in the same register.  And what comes after the step and
 * uses the old value, like i + 2, can often use the new one just as well. */

typedef struct Step {
    int old;                  /* the PHI */
    Ins *next;                /* old + by, which is what the PHI gets */
    long by;
    int seen;                 /* is next above what is looked at? */
    int used;                 /* is it used already? */
    int fails;                /* are both needed at once? */
    Ins *last;                /* in the block of next: the last use of old */
    Ins *load;                /* one that has to stay above next */
} Step;

static Step *steps;
static int nsteps;
static int *old_of;           /* the step a value is the old one of, or 0 */
static int *next_of;          /* the same for the next one */
static int (*based_on)[2];    /* the steps whose old values make an address */

static void add_base(int v, int step)
{
    if (step && based_on[v][0] != step)
        based_on[v][based_on[v][0] != 0] = step;
}

/* The instruction i uses the old value of step k: by way of `load`, if that is
 * not NULL and not left where it is.  With `can_change` it can use the next
 * value too. */
static void uses_old(int k, Ins *i, Ins *load, int can_change)
{
    Step *s;

    s = &steps[k];
    if (!k || i == s->next)
        return;
    if (i->block != s->next->block) {
        if (!can_change && dominates(s->next->block, i->block))
            s->fails = 1;
    } else if (s->seen) {
        if (!s->used && i != i->block->last)
            s->last = i;
        else if (load && (!s->load || s->load == load))
            s->load = load;
        else if (!can_change)
            s->fails = 1;
    }
}

/* Can i as well use the next value instead of v, as an address or in a sum? */
static int can_use_next(const Ins *i, int v)
{
    long c;

    if (i->a != v || i->b == v)
        return 0;
    if (i->op == O_ADD)
        return is_const(i->b, &c);
    return (i->op == O_LOAD || i->op == O_STORE)
        && i->disp < 0x3effffffL && i->disp > -0x3effffffL;
}

static void look_at_uses(Ins *i, const int *uses, int n)
{
    Ins *d;
    int j, v, *u;

    /* first this: `a[i] = i + 1;` has both, and then it is too late */
    for (j = 0; i->op != O_PHI && (u = use_of(i, j)) != NULL; j++)
        if (*u >= NHARD && *u < n && next_of[*u])
            steps[next_of[*u]].used = 1;
    for (j = 0; (u = use_of(i, j)) != NULL; j++) {
        v = *u;
        if (v < NHARD || v >= n)
            continue;
        if (i->op == O_PHI) {
            if (old_of[v]
                && dominates(steps[old_of[v]].next->block, i->from[j - 2]))
                steps[old_of[v]].fails = 1;
            continue;
        }
        uses_old(old_of[v], i, NULL, can_use_next(i, v));
        /* the address may be computed only where it is used */
        d = fn->def[v];
        if (d->op == O_LOAD ? uses[v] == 1 && d->block == i->block
            : j == 0 && (i->op == O_LOAD || i->op == O_STORE)) {
            d = d->op == O_LOAD ? d : NULL;
            if (d && d->a < n)
                uses_old(old_of[d->a], i, d, 0);
            uses_old(based_on[v][0], i, d, 0);
            uses_old(based_on[v][1], i, d, 0);
        }
        if (i->op == O_LOAD || i->op == O_ADD || i->op == O_SHL
            || i->op == O_ZEXT32) {
            if (i->op != O_LOAD)
                add_base(i->dst, old_of[v]);
            if (fn->def[v]->op != O_LOAD) {
                add_base(i->dst, based_on[v][0]);
                add_base(i->dst, based_on[v][1]);
            }
        }
    }
}

/* Let i, for which can_use_next() is true, use the next value. */
static void use_next(Ins *i, const Step *s)
{
    long c;

    if (i->op != O_ADD)
        i->disp -= s->by;
    else if (is_const(i->b, &c) && fold(O_SUB, i->ty, c, s->by, &c))
        i->b = iconst(i->ty, c);
    else
        return;
    i->a = s->next->dst;
}

static void find_steps(const int *uses)
{
    Ins *i, *d;
    Step *s;
    int k, j;
    long c;

    for (k = 0; k < fn->nblocks; k++)
        for (i = fn->block[k]->first; i && i->op == O_PHI; i = i->next)
            for (j = 0; j < i->nargs && i->ty <= I64; j++) {
                d = fn->def[i->args[j]];
                if (!d || !d->block || d->op != O_ADD || d->a != i->dst
                    || next_of[d->dst] || old_of[i->dst] || uses[i->dst] < 2
                    || !is_const(d->b, &c) || c > 0xffffffL || c < -0xffffffL)
                    continue;
                s = &steps[++nsteps];
                memset(s, 0, sizeof *s);
                s->old = i->dst;
                s->next = d;
                s->by = c;
                old_of[i->dst] = next_of[d->dst] = nsteps;
            }
}

static void step_late(void)
{
    Ins *i, *after;
    Step *s;
    int k, j, n, *uses, *u;

    find_order();
    find_dominators();
    n = fn->nvregs;
    uses = ir_alloc((size_t)n * sizeof *uses);
    old_of = ir_alloc((size_t)n * sizeof *old_of);
    next_of = ir_alloc((size_t)n * sizeof *next_of);
    nsteps = 0;
    for (k = 0; k < fn->nblocks; k++)
        for (i = fn->block[k]->first; i; i = i->next) {
            nsteps += i->op == O_PHI;
            for (j = 0; (u = use_of(i, j)) != NULL; j++)
                uses[*u]++;
        }
    if (!nsteps)
        return;
    steps = ir_alloc((size_t)(nsteps + 1) * sizeof *steps);
    nsteps = 0;
    find_steps(uses);
    if (!nsteps)
        return;
    based_on = ir_alloc((size_t)n * sizeof *based_on);
    for (k = 0; k < fn->nblocks; k++)
        for (i = fn->block[k]->first; i; i = i->next) {
            look_at_uses(i, uses, n);
            if (i->dst && i->dst < n && next_of[i->dst])
                steps[next_of[i->dst]].seen = 1;
        }
    for (k = 1; k <= nsteps; k++) {
        s = &steps[k];
        s->seen = 0;
        if (s->fails)
            continue;
        s->next->imm = 1;             /* no address goes back to old */
        if (s->load)
            s->load->imm = 1;         /* not to be put into its user */
        if (!s->last)
            continue;
        after = s->last->next;
        remove_ins(s->next);
        insert_before(after, s->next);
    }
    for (k = 0; k < fn->nblocks; k++)
        for (i = fn->block[k]->first; i; i = i->next) {
            if (i->dst && i->dst < n && next_of[i->dst]) {
                steps[next_of[i->dst]].seen = 1;
                continue;
            }
            if (i->a < NHARD || i->a >= n || !old_of[i->a]
                || !can_use_next(i, i->a))
                continue;
            s = &steps[old_of[i->a]];
            if (!s->fails && s->seen
                && dominates(s->next->block, fn->block[k]))
                use_next(i, s);
        }
}

/* ---- the part with the calls ----
 *
 * What is still needed after a call has to be in a register that calls keep,
 * and the function must save that register first.  Where it can return
 * without a call, as in `if (!p) return 0;`, that is wasted.  So these values
 * are copied where the part with the calls begins, and until then are in some
 * other register.  The code generator saves registers only there. */

/* Do b and what it dominates lead only to blocks that s dominates? */
static int stays_in(const Block *b, const Block *s)
{
    Block *t;
    int j;

    for (j = 0; successors(b, &t, j); j++)
        if (!dominates(s, t))
            return 0;
    for (t = b->kid; t; t = t->sibling)
        if (!stays_in(t, s))
            return 0;
    return 1;
}

/* The nearest block that leads to s and begins a part of the function which
 * control enters once and leaves only by returning; the entry if no other. */
Block *part_of(Block *s)
{
    while (s != fn->entry && (s->depth > 0 || s->first->op == O_PHI
                              || !stays_in(s, s)))
        s = s->idom;
    return s;
}

/* The same for all blocks in `needs`, by their numbers. */
Block *part_with(const char *needs)
{
    Block *s;
    int k;

    s = NULL;
    for (k = 0; k < fn->nblocks; k++) {
        if (!needs[k])
            continue;
        if (!s)
            s = fn->block[k];
        while (!dominates(s, fn->block[k]))
            s = s->idom;
    }
    return s ? part_of(s) : fn->entry;
}

static int is_call(const Ins *i)
{
    return i->op == O_CALL || i->op == O_ASM;
}

/* Note in `after` which blocks of the part s are entered after a call. */
static void find_after_calls(const Block *s, char *after)
{
    Block *b, *t;
    Ins *i;
    int k, j, called, again;

    do {
        again = 0;
        for (k = 0; k < fn->nblocks; k++) {
            b = fn->block[k];
            if (!dominates(s, b))
                continue;
            called = after[k];
            for (i = b->first; i && !called; i = i->next)
                called = is_call(i);
            for (j = 0; called && successors(b, &t, j); j++)
                if (!after[t->id]) {
                    after[t->id] = 1;
                    again = 1;
                }
        }
    } while (again);
}

static void copy_before_calls(void)
{
    char *needs, *after, *crosses;
    Block *b, *s;
    Ins *i, *d, *c;
    int k, j, *u, *to, n, called, any;

    find_dominators();
    needs = ir_alloc((size_t)fn->nblocks + 1);
    any = 0;
    for (k = 0; k < fn->nblocks; k++)
        for (i = fn->block[k]->first; i; i = i->next)
            if (is_call(i) && !fn->block[k]->cold) {
                needs[k] = 1;
                any = 1;
            }
    if (!any)
        return;
    s = part_with(needs);
    if (s == fn->entry)
        return;
    after = ir_alloc((size_t)fn->nblocks + 1);
    find_after_calls(s, after);
    n = fn->nvregs;
    crosses = ir_alloc((size_t)n + 1);
    to = ir_alloc((size_t)(n + 1) * sizeof *to);
    for (k = 0; k < 2; k++) {         /* find the values, then replace them */
        for (j = 0; j < fn->nblocks; j++) {
            b = fn->block[j];
            called = after[j];
            for (i = b->first; i; i = i->next) {
                if (i->op == O_COPY && i->cc)
                    continue;         /* one of ours */
                for (any = 0; (u = use_of(i, any)) != NULL; any++) {
                    d = *u >= NHARD && *u < n ? fn->def[*u] : NULL;
                    if (!d || !d->block || fn->type[*u] > I64
                        || dominates(s, d->block))
                        continue;
                    /* that of a PHI is used at the end of another block */
                    if (!dominates(s, i->op == O_PHI ? i->from[any - 2] : b))
                        continue;
                    if (k == 0)
                        crosses[*u] |= called || i->op == O_PHI;
                    else if (to[*u])
                        *u = to[*u];
                }
                called |= is_call(i);
            }
        }
        for (j = NHARD; k == 0 && j < n; j++) {
            if (!crosses[j])
                continue;
            to[j] = new_vreg(fn->type[j]);
            c = new_ins(O_COPY, fn->type[j], to[j], j, 0);
            c->cc = 1;                /* not to be joined with j again */
            insert_before(s->first, c);
        }
    }
}

/* ---- choices ----
 *
 * `if (n > most) most = n;` and `x = a < b ? a : b;` jump around an
 * assignment.  The processor guesses which way such a jump goes, and a wrong
 * guess costs it more than a dozen instructions.  A conditional move does
 * without the jump: the PHI that gets one of two values becomes an O_SELECT,
 * and the few instructions that only one way had are done on both.
 *
 * This comes last, when the copy for inlining is made already, so that only
 * the code generator has to know O_SELECT. */

enum { MAX_ARM = 2, MAX_CHOICES = 2 };

/* Can i be done whether its result is needed or not, and is it cheap? */
static int is_harmless(const Ins *i)
{
    if (is_thread_address(i->a) || is_thread_address(i->b))
        return 0;
    switch (i->op) {
    case O_COPY:
        return i->ty <= I64 && !i->cc;        /* see copy_before_calls() */
    case O_ADD: case O_SUB: case O_AND: case O_OR: case O_XOR: case O_SHL:
    case O_SHR: case O_SAR: case O_NEG: case O_NOT: case O_SEXT8:
    case O_ZEXT8: case O_SEXT16: case O_ZEXT16: case O_SEXT32: case O_ZEXT32:
    case O_TRUNC: case O_SET: case O_SELECT:
        return i->ty <= I64;
    }
    return 0;
}

/* Where the way from `from` by s comes together with the other one: the
 * block after s, if s is only on this way and has little to do, which makes
 * it *arm; else s itself. */
static Block *arm_end(Block *s, const Block *from, Block **arm)
{
    Ins *i;
    int n;

    *arm = NULL;
    if (s->npred != 1 || s->pred[0] != from || s->last->op != O_JMP
        || s->cold)
        return s;
    for (n = 0, i = s->first; i != s->last; i = i->next)
        if (i->op == O_PHI || !is_harmless(i) || ++n > MAX_ARM)
            return s;
    *arm = s;
    return s->last->t;
}

void choose_values(void)
{
    Block *b, *join, *arm[2], *other;
    Ins *c, *p, *i, *next;
    int k, j, n, v[2], any;

    any = 0;
    /* from the end, so that a choice can be one of the values of another */
    for (k = fn->nblocks - 1; k >= 0; k--) {
        b = fn->block[k];
        c = b->last;
        if (!c || c->op != O_CBR || c->ty > I64 || c->t == c->f || b->cold)
            continue;
        join = arm_end(c->t, b, &arm[0]);
        other = arm_end(c->f, b, &arm[1]);
        if (join != other || join == b || (!arm[0] && !arm[1]))
            continue;
        n = 0;
        for (p = join->first; p && p->op == O_PHI; p = p->next) {
            for (j = 0; j < 2; j++)
                v[j] = phi_arg(p, arm[j] ? arm[j] : b);
            if (v[0] != v[1])
                n = p->ty > I64 || is_thread_address(v[0])
                    || is_thread_address(v[1]) ? MAX_CHOICES + 1 : n + 1;
        }
        if (n == 0 || n > MAX_CHOICES)
            continue;
        for (j = 0; j < 2; j++)
            for (i = arm[j] ? arm[j]->first : NULL; i && i != arm[j]->last;
                 i = next) {
                next = i->next;
                remove_ins(i);
                insert_before(c, i);
            }
        for (p = join->first; p && p->op == O_PHI; p = p->next) {
            for (j = 0; j < 2; j++)
                v[j] = phi_arg(p, arm[j] ? arm[j] : b);
            if (v[0] != v[1]) {
                i = new_ins(O_SELECT, p->ty, new_vreg(p->ty), v[0], v[1]);
                i->args = ir_alloc(2 * sizeof *i->args);
                i->args[0] = c->a;
                i->args[1] = c->b;
                i->nargs = 2;
                i->cc = c->cc;
                i->imm = c->ty;
                i->at = c->at;
                insert_before(c, i);
                v[0] = i->dst;
            }
            /* one way is left, from b */
            for (j = n = 0; j < p->nargs; j++)
                if (p->from[j] != b && p->from[j] != arm[0]
                    && p->from[j] != arm[1]) {
                    p->args[n] = p->args[j];
                    p->from[n++] = p->from[j];
                }
            p->nargs = n;
            add_phi_arg(p, b, v[0]);
        }
        c->op = O_JMP;
        c->t = join;
        c->f = NULL;
        c->a = c->b = 0;
        for (j = n = 0; j < join->npred; j++)
            if (join->pred[j] != b && join->pred[j] != arm[0]
                && join->pred[j] != arm[1])
                join->pred[n++] = join->pred[j];
        join->pred[n++] = b;
        join->npred = n;
        join_next(b);
        any = 1;
    }
    if (any) {
        find_order();
        find_loops();
    }
}

/* ---- everything ---- */

static void find_used_slots(void)
{
    int k, j, *u;
    Ins *i, *d;

    for (k = 1; k < fn->nslots; k++)
        fn->slot[k].used = 0;
    for (k = 0; k < fn->nblocks; k++)
        for (i = fn->block[k]->first; i; i = i->next)
            for (j = 0; (u = use_of(i, j)) != NULL; j++) {
                d = slot_of(*u);
                if (d)
                    fn->slot[d->slot].used = 1;
            }
}

void optimize(void)
{
    int round;

    find_order();
    find_dominators();
    promote_slots();
    build_ssa();
    find_dominators();
    remove_checks();
    for (round = 0; round < 6; round++) {
        changed = 0;
        find_dominators();
        number_values();
        remove_dead();
        clean_branches();
        find_dominators();
        if (round == 0) {             /* equal values are the same now */
            changed |= remove_checks();
            widen_indexes();
        }
        if (promote_slots()) {
            build_ssa();
            changed = 1;
        }
        if (!changed)
            break;
    }
    join_tests();
    tests_as_values();
    move_invariants();
    step_multiples();
    use_round_before();
    find_order();
    find_dominators();
    number_values();
    remove_dead();
    clean_branches();
    find_loops();
    find_order();
    find_loops();
    find_used_slots();
    count_down();
    step_late();
    copy_before_calls();
}
