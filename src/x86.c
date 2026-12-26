/* x86.c - instruction selection, register allocation and output.
 *
 * select_code() replaces the instructions of each block by ones that x86-64
 * has: operands may be constants or in memory, addresses are folded, and
 * most operations overwrite their first operand ("tied").  Registers that an
 * instruction or the calling convention demands are named directly.
 *
 * Registers are then allocated by graph coloring with iterated coalescing
 * (George and Appel, 1996).  The stack pointer never moves within a
 * function, so slots are addressed from it.
 *
 * Long doubles are not given registers.  Each has a slot; expressions are
 * evaluated on the x87 stack as trees (Ins.xa, Ins.xb). */
#include <stdlib.h>
#include <string.h>
#include "ir.h"

enum { MK_TABLE = 20 };       /* a jump table, label imm */
enum { MAX_USES = 40, FOREVER = 1000000000 };

typedef struct Literal {
    unsigned char bytes[16];
    int size, label;
    struct Literal *next;
} Literal;

static Literal *literals;
static Block *out;            /* the block being filled */
static const Block *taken;    /* the one that its instructions come from */
static int *nuse;             /* uses of each value in the IR */
static Ins **made;            /* the machine instruction of a load or a long
                                 double, while it can still be moved */
static char *gone;            /* values folded into their only use */
static char *is_clean;        /* I32s with zeros in the upper half */
static int nvalues;           /* size of these arrays */
static int memory_version;
static int *x87_slot;
static int x87_cap;

static int x87_slot_of(int v)
{
    int *p, n;

    if (v >= x87_cap) {
        n = fn->vregs_cap;
        p = ir_alloc((size_t)n * sizeof *p);
        if (x87_cap)
            memcpy(p, x87_slot, (size_t)x87_cap * sizeof *p);
        x87_slot = p;
        x87_cap = n;
    }
    if (!x87_slot[v])
        x87_slot[v] = new_slot(16L, 16);
    return x87_slot[v];
}

/* ---- selection ---- */

static const Token *source_of;       /* of what is being selected */

static Ins *raw(int op, int ty, int dst, int a, int b)
{
    Ins *i;

    i = ir_alloc(sizeof *i);
    i->op = op;
    i->ty = ty;
    i->dst = dst;
    i->a = a;
    i->b = b;
    i->at = source_of;
    return i;
}

static Ins *put(int op, int ty, int dst, int a, int b)
{
    Ins *i;

    i = raw(op, ty, dst, a, b);
    append(out, i);
    return i;
}

static Ins *def_of(int v)
{
    return v < nvalues ? fn->def[v] : NULL;
}

static int is_const(int v, long *c)
{
    Ins *d;

    d = def_of(v);
    if (!d || d->op != O_ICONST)
        return 0;
    *c = d->imm;
    return 1;
}

static int fits32(long v)
{
    return v >= -2147483647L - 1 && v <= 2147483647L;
}

static void take_address(Ins *m, const Ins *d)
{
    m->mk = d->op == O_SLOT ? MK_SLOT : d->op == O_SYM ? MK_SYM
        : d->op == O_ARGA ? MK_ARG : MK_OUT;
    m->slot = d->slot;
    m->sym = d->sym;
    m->disp += d->imm;
}

/* Put a constant into a register. */
static void load_constant(int to, const Ins *d)
{
    Ins *i;

    if (d->op == O_ICONST) {
        put(O_ICONST, d->ty, to, 0, 0)->imm = d->imm;
    } else if (d->op == O_FCONST) {
        put(O_FCONST, d->ty, to, 0, 0)->fnum = d->fnum;
    } else {
        i = put(O_LEA, I64, to, 0, 0);
        take_address(i, d);
    }
}

/* v in a register */
static int in_reg(int v)
{
    Ins *d;
    int t;

    d = def_of(v);
    if (!d || d->block)
        return v;
    t = new_vreg(d->ty);
    load_constant(t, d);
    return t;
}

static int is_gone(int v)
{
    return v < nvalues && gone[v];
}

/* Is v the address of a symbol that can stand in an address together with
 * registers, as in table(,%rax,4)?  Not where the program may be anywhere. */
static int is_absolute(int v, long disp)
{
    const Ins *d;

    d = def_of(v);
    disp += d ? d->imm : 0;
    return opt_absolute && d && !d->block && d->op == O_SYM && !d->sym->is_tls
        && disp >= -0x1000000 && disp <= 0x1000000;
}

/* Is the sum d of a symbol's address and something variable better computed
 * once than by each of its users?  There is no addressing mode for it, so each
 * would have to load the symbol's address. */
static int is_shared_sum(const Ins *d)
{
    const Ins *a, *b;

    if (nuse[d->dst] < 2 || is_absolute(d->a, 0L) || is_absolute(d->b, 0L))
        return 0;
    a = def_of(d->a);
    b = def_of(d->b);
    return (a && !a->block && a->op == O_SYM && !(b && !b->block))
        || (b && !b->block && b->op == O_SYM && !(a && !a->block));
}

/* Make m's memory operand address `a` + disp, using what a was computed
 * from as far as the addressing modes go. */
static void set_address(Ins *m, int a, long disp)
{
    Ins *d, *e;
    long c;
    int t, index, scale;

    m->disp = disp;
    index = 0;
    scale = 1;
    for (;;) {
        d = def_of(a);
        if (!d)
            break;
        if (!d->block) {
            if (d->op == O_ICONST || m->mk)
                break;
            if (d->op == O_SYM && index && !is_absolute(a, m->disp)) {
                t = new_vreg(I64);
                load_constant(t, d);
                a = t;
                break;
            }
            take_address(m, d);
            a = 0;
            break;
        }
        if (d->op != O_ADD || is_gone(d->a) || is_gone(d->b))
            break;
        if (a != m->dst && (d->imm || is_shared_sum(d)))
            break;                    /* d->imm: see step_late() */
        if (is_const(d->b, &c)) {
            if (!fits32(m->disp + c))
                break;
            m->disp += c;
            a = d->a;
            continue;
        }
        if (!m->mk && (is_absolute(d->a, m->disp)
                       || is_absolute(d->b, m->disp))) {
            t = is_absolute(d->a, m->disp);
            take_address(m, def_of(t ? d->a : d->b));
            a = t ? d->b : d->a;
            continue;
        }
        if (index)
            break;
        /* one operand becomes the index, preferably a scaled one */
        a = d->a;
        index = d->b;
        e = def_of(a);
        if (e && e->op == O_SHL && is_const(e->b, &c) && c >= 1 && c <= 3
            && !is_gone(e->a)) {
            t = a;
            a = index;
            index = t;
        }
        e = def_of(index);
        if (e && !e->block) {         /* only the base can be a constant */
            t = a;
            a = index;
            index = t;
            e = def_of(index);
        }
        if (e && e->op == O_SHL && is_const(e->b, &c) && c >= 1 && c <= 3
            && !is_gone(e->a)) {
            index = e->a;
            scale = 1 << (int)c;
            e = def_of(index);
        }
        if (e && e->op == O_ADD && is_const(e->b, &c) && !is_gone(e->a)
            && !e->imm && fits32(c) && fits32(m->disp + c * scale)) {
            m->disp += c * scale;
            index = e->a;
        }
    }
    d = def_of(a);
    if ((m->mk == MK_SYM || (!m->mk && m->op == O_LEA && a != m->dst))
        && a && !index && d && d->block && d->op == O_SHL
        && is_const(d->b, &c) && c >= 1 && c <= 3 && !is_gone(d->a)) {
        if (!m->mk)
            m->mk = MK_REG;           /* 1(,%rax,2) */
        index = d->a;                 /* table(,%rax,4) */
        scale = 1 << (int)c;
        a = 0;
        e = def_of(index);
        if (e && e->op == O_ADD && is_const(e->b, &c) && !is_gone(e->a)
            && !e->imm && fits32(c) && c * scale >= -0x1000000
            && c * scale <= 0x1000000) {
            m->disp += c * scale;
            index = e->a;
        }
    }
    if (a) {
        if (!m->mk)
            m->mk = MK_REG;
        m->base = in_reg(a);
    }
    if (index) {
        m->index = in_reg(index);
        m->scale = scale;
    }
}

static void copy_address(Ins *to, const Ins *from)
{
    to->mk = from->mk;
    to->base = from->base;
    to->index = from->index;
    to->scale = from->scale;
    to->disp = from->disp;
    to->slot = from->slot;
    to->sym = from->sym;
    to->imm = from->mk == MK_TABLE ? from->imm : to->imm;
    to->fnum = from->fnum;
}

/* Is v just loaded from memory of type mt, and used only here? */
static int can_fold(int v, int mt)
{
    Ins *i;

    if (v >= nvalues || !made[v] || nuse[v] != 1 || gone[v])
        return 0;
    i = made[v];
    return i->op == O_LOAD && i->mt == mt && !i->vol && i->block == out
        && i->ver == memory_version;
}

static void fold_load(Ins *m, int v)
{
    copy_address(m, made[v]);
    remove_ins(made[v]);
    gone[v] = 1;
}

static int natural_mem(int ty)
{
    static const int mt[] = {
        T_INT, T_LONG, T_FLOAT, T_DOUBLE, T_LDOUBLE, M_16
    };

    return mt[ty];
}

static int foldable(int v)
{
    return v && fn->type[v] < F80 && can_fold(v, natural_mem(fn->type[v]));
}

/* Make v the second operand of m, as a constant or in memory if possible.
 * m must not have a memory operand yet. */
static void set_operand(Ins *m, int v, int imm_ok)
{
    long c;
    Ins *d;

    if (imm_ok && is_const(v, &c) && fits32(c)) {
        m->bimm = 1;
        m->imm = c;
        return;
    }
    d = def_of(v);
    if (d && d->op == O_FCONST && d->ty != F80) {
        m->bmem = 1;
        m->mk = MK_CONST;
        m->fnum = d->fnum;
        m->cc = m->cc ? m->cc : 0;
        return;
    }
    if (foldable(v)) {
        m->bmem = 1;
        fold_load(m, v);
        return;
    }
    m->b = in_reg(v);
}

static void copy_to(int to, int ty, int v)
{
    Ins *d;

    d = def_of(v);
    if (d && !d->block)
        load_constant(to, d);
    else
        put(O_COPY, ty, to, v, 0);
}

/* Is v, which is used once, made in this block?  Then that use ends it,
 * while what comes from before a loop is still needed in the next round. */
static int ends_here(int v)
{
    const Ins *d;

    d = def_of(v);
    return d && d->block == taken;
}

/* dst = a op b on a machine that has only a op= b */
static void two_address(int op, int ty, int dst, int a, int b)
{
    Ins *m;
    int t;
    long c;

    if ((op == O_ADD || op == O_MUL || op == O_AND || op == O_OR
         || op == O_XOR || op == O_FADD || op == O_FMUL)
        && !is_const(b, &c)
        && ((foldable(a) && !foldable(b))
            || (b < nvalues && nuse[b] == 1 && a < nvalues && nuse[a] > 1
                && !foldable(b) && ends_here(b)))) {
        t = a;
        a = b;
        b = t;
    }
    m = raw(op, ty, dst, dst, 0);
    m->tied = 1;
    set_operand(m, b, 1);
    copy_to(dst, ty, a);
    append(out, m);
}

/* A long double operand: a tree to be evaluated on the spot, or NULL with v
 * to be loaded from its slot. */
static Ins *x87_operand(Ins *m, int *v)
{
    Ins *d;

    d = def_of(*v);
    if (d && d->op == O_FCONST) {
        d = raw(O_FCONST, F80, 0, 0, 0);
        d->fnum = fn->def[*v]->fnum;
        d->need = 1;
        *v = 0;
        return d;
    }
    if (*v >= nvalues || nuse[*v] != 1 || !made[*v])
        return NULL;
    d = made[*v];
    if (d->block != out || (d->ver && d->ver != memory_version)
        || d->nregs + m->nregs > 6 || d->need > 5)
        return NULL;
    remove_ins(d);
    gone[*v] = 1;
    d->dst = 0;
    m->nregs += d->nregs;
    if (d->ver)
        m->ver = d->ver;
    *v = 0;
    return d;
}

static void x87_operands(Ins *m, int a, int b)
{
    int na, nb;

    m->a = a;
    m->b = b;
    m->xa = x87_operand(m, &m->a);
    if (b)
        m->xb = x87_operand(m, &m->b);
    na = m->xa ? m->xa->need : 1;
    nb = b ? 1 + (m->xb ? m->xb->need : 1) : 0;
    m->need = na > nb ? na : nb;
}

/* A new long double value that may move into its use. */
static void x87_value(Ins *m, int v)
{
    m->dst = v;
    if (m->base)
        m->nregs++;
    if (m->index)
        m->nregs++;
    if (m->b && !m->xa && fn->type[m->b] != F80)
        m->nregs++;
    if (!m->need)
        m->need = 1;
    append(out, m);
    if (v < nvalues && !m->vol)
        made[v] = m;
}

/* Is v a number from 0 to 255, as its instruction says?  A PHI is one if
 * all are that come together in it: `far` PHIs are on the way to v, and one
 * of them that comes around again adds nothing new. */
static int is_byte(int v, int far)
{
    enum { FAR = 4 };
    static int on_way[FAR];
    const Ins *d;
    long c;
    int k;

    d = def_of(v);
    if (!d)
        return 0;
    switch (d->op) {
    case O_ICONST: return d->imm >= 0 && d->imm <= 255;
    case O_LOAD: return d->mt == T_UCHAR;
    case O_ZEXT8: return 1;
    case O_AND: return is_const(d->b, &c) && c >= 0 && c <= 255;
    case O_PHI:
        for (k = 0; k < far; k++)
            if (on_way[k] == v)
                return 1;
        if (far == FAR)
            return 0;
        on_way[far] = v;
        for (k = 0; k < d->nargs; k++)
            if (!is_byte(d->args[k], far + 1))
                return 0;
        return d->nargs > 0;
    }
    return 0;
}

static void compare_operands(Ins *m, const Ins *i)
{
    Ins *d;
    int a, b, t;
    long c;

    a = i->a;
    b = i->b;
    m->cc = i->cc;
    if (i->ty == F80) {
        x87_operands(m, a, b);
        return;
    }
    if (i->ty >= F32) {               /* see print_compare */
        m->a = in_reg(b);
        set_operand(m, a, 0);
        return;
    }
    d = def_of(a);
    if (is_const(b, &c) && c == 0 && (i->cc == CC_EQ || i->cc == CC_NE)
        && d && d->op == O_AND && nuse[a] == 1 && !is_gone(d->a)
        && !is_gone(d->b)) {
        m->mark = 1;                  /* test instead of cmp */
        a = d->a;
        b = d->b;
    }
    /* two bytes are compared where the one is: both have nothing above,
     * so that what is true of them as numbers with a sign is so without */
    if (!m->mark && (can_fold(a, T_UCHAR) || can_fold(b, T_UCHAR))) {
        if (can_fold(a, T_UCHAR) && is_byte(b, 0)) {
            m->bmem = 2;
            fold_load(m, a);
            if (is_const(b, &c)) {
                m->bimm = 1;
                m->imm = c;
            } else {
                m->b = in_reg(b);
            }
            m->mt = T_UCHAR;
        } else if (can_fold(b, T_UCHAR) && is_byte(a, 0)) {
            m->bmem = 1;
            fold_load(m, b);
            m->a = in_reg(a);
            m->mt = T_UCHAR;
        }
        if (m->mt) {
            if (m->cc >= CC_LT && m->cc <= CC_GT)
                m->cc += CC_ULT - CC_LT;
            return;
        }
    }
    if (foldable(a) && !foldable(b)) {
        m->bmem = 2;
        fold_load(m, a);
        if (is_const(b, &c) && fits32(c)) {
            m->bimm = 1;
            m->imm = c;
        } else {
            t = in_reg(b);
            m->b = t;
        }
        return;
    }
    set_operand(m, b, 1);
    m->a = in_reg(a);
}

static void select_binary(Ins *i)
{
    Ins *m, *d;
    long c;
    int k;

    switch (i->op) {
    case O_ADD:
        /* does it take more than one addition? */
        m = raw(O_LEA, i->ty, i->dst, 0, 0);
        d = def_of(i->a);
        k = d && d->block && !is_gone(i->a) && !is_gone(i->b)
            && (d->op == O_SHL || d->op == O_ADD);
        d = def_of(i->b);
        k |= d && d->block && !is_gone(i->a) && !is_gone(i->b)
            && (d->op == O_SHL || d->op == O_ADD);
        d = def_of(i->a);
        if (d && !d->block)
            k = 1;                    /* a slot or symbol */
        if (k) {
            set_address(m, i->dst, 0L);
            if ((m->index && (m->scale > 1 || m->disp)) || !m->base
                || m->mk == MK_SYM) {
                append(out, m);
                return;
            }
        }
        break;
    case O_MUL:
        if (!is_const(i->b, &c))
            break;
        if (c == 3 || c == 5 || c == 9) {
            m = raw(O_LEA, i->ty, i->dst, 0, 0);
            m->mk = MK_REG;
            m->base = m->index = in_reg(i->a);
            m->scale = (int)c - 1;
            append(out, m);
            return;
        }
        if (fits32(c)) {
            m = raw(O_MULI, i->ty, i->dst, 0, 0);
            set_operand(m, i->a, 0);
            m->imm = c;
            append(out, m);
            return;
        }
        break;
    case O_SHL:
    case O_SHR:
    case O_SAR:
        if (is_const(i->b, &c)) {
            copy_to(i->dst, i->ty, i->a);
            m = put(i->op, i->ty, i->dst, i->dst, 0);
            m->bimm = 1;
            m->imm = c & (i->ty == I32 ? 31 : 63);
        } else {
            copy_to(i->dst, i->ty, i->a);
            copy_to(RCX, I32, i->b);
            m = put(i->op, i->ty, i->dst, i->dst, RCX);
        }
        m->tied = 1;
        return;
    case O_DIV:
    case O_MOD:
    case O_UDIV:
    case O_UMOD:
    case O_MULHS:
    case O_MULHU:
        k = i->op;
        m = raw(k == O_DIV || k == O_MOD ? O_DIVX : k == O_MULHS ? O_MULHSX
                : k == O_MULHU ? O_MULHUX : O_UDIVX, i->ty, 0, 0, 0);
        set_operand(m, i->b, 0);
        copy_to(RAX, i->ty, i->a);
        append(out, m);
        put(O_COPY, i->ty, i->dst, k == O_DIV || k == O_UDIV ? RAX : RDX,
            0);
        return;
    }
    two_address(i->op, i->ty, i->dst, i->a, i->b);
}

/* Copy up to 128 bytes in pieces, more with rep movs. */
static void select_memcpy(Ins *i)
{
    static const int sizes[] = {16, 8, 4, 2, 1};
    static const int types[] = {M_16, T_LONG, T_INT, T_USHORT, T_UCHAR};
    Ins *m;
    long off;
    int k, t;

    memory_version++;
    if (i->imm > 128) {
        m = raw(O_REPMOVS, 0, 0, 0, 0);
        m->imm = i->imm;
        copy_to(RDI, I64, i->a);
        copy_to(RSI, I64, i->b);
        append(out, m);
        return;
    }
    k = 0;
    for (off = 0; off < i->imm; off += sizes[k]) {
        while (off + sizes[k] > i->imm)
            k++;
        t = new_vreg(k == 0 ? F64 : k == 1 ? I64 : I32);
        fn->var[t] = 1;               /* not to be spilled */
        m = raw(O_LOAD, fn->type[t], t, 0, 0);
        m->mt = types[k];
        set_address(m, i->b, off);
        append(out, m);
        m = raw(O_STORE, fn->type[t], 0, 0, t);
        m->mt = types[k];
        set_address(m, i->a, off);
        append(out, m);
    }
}

static void select_store(Ins *i)
{
    Ins *m, *d;
    int v, size;
    long c;
    float f;
    int bits;

    m = raw(O_STORE, i->ty, 0, 0, 0);
    m->mt = i->mt;
    m->vol = i->vol;
    v = i->b;
    if (i->ty == F80) {
        x87_operands(m, v, 0);
        set_address(m, i->a, i->disp);
        append(out, m);
        memory_version++;
        return;
    }
    /* a narrow store has no use for an extension */
    size = mem_size(i->mt);
    while (size < 4 && (d = def_of(v)) != NULL && d->block
           && ((d->op >= O_SEXT8 && d->op <= O_ZEXT16
                && (size == 1 || d->op >= O_SEXT16)) || d->op == O_TRUNC)
           && !is_gone(d->a))
        v = d->a;
    d = def_of(v);
    if (is_const(v, &c) && fits32(c)) {
        m->bimm = 1;
        m->imm = c;
    } else if (d && d->op == O_FCONST && i->ty == F32) {
        f = (float)d->fnum;
        memcpy(&bits, &f, 4);
        m->bimm = 1;
        m->imm = bits;
        m->mt = T_INT;
    } else {
        m->b = in_reg(v);
    }
    set_address(m, i->a, i->disp);
    append(out, m);
    memory_version++;
}

static void select_call(Ins *i)
{
    Ins *m;
    Call *c;
    int k;

    c = i->call;
    m = raw(i->op, 0, 0, i->a ? in_reg(i->a) : 0, 0);
    m->call = c;
    for (k = 0; k < c->nargs; k++)
        copy_to(c->hard[k], fn->type[c->arg[k]], c->arg[k]);
    if (c->nfp >= 0)
        put(O_ICONST, I32, RAX, 0, 0)->imm = c->nfp;
    append(out, m);
    memory_version++;
    if (c->f80)
        m->dst = i->dst;
    for (k = 0; k < c->nres; k++)
        put(O_COPY, fn->type[c->res[k]], c->res[k], c->reshard[k], 0);
}

static void select_convert(Ins *i)
{
    Ins *m;
    int from;

    from = fn->type[i->a];
    m = raw(i->op, i->ty, i->dst, 0, 0);
    m->cc = from;
    if (from == F80)
        x87_operands(m, i->a, 0);
    else
        set_operand(m, i->a, 0);
    if (i->ty == F80) {
        m->ver = m->bmem && m->mk != MK_CONST ? memory_version : 0;
        x87_value(m, i->dst);
    } else {
        append(out, m);
    }
}

static void select_ins(Ins *i, const int *phi_var)
{
    Ins *m, test;
    int t, k;

    switch (i->op) {
    case O_PHI:
        put(O_COPY, i->ty, i->dst, phi_var[i->dst], 0);
        return;
    case O_PARAM:
        put(O_COPY, i->ty, i->dst, (int)i->imm, 0);
        return;
    case O_LOAD:
        m = raw(O_LOAD, i->ty, i->dst, 0, 0);
        m->mt = i->mt;
        m->vol = i->vol;
        m->ver = memory_version;
        set_address(m, i->a, i->disp);
        if (i->ty == F80) {
            x87_value(m, i->dst);
            return;
        }
        append(out, m);
        if (!i->imm)                  /* see step_late() */
            made[i->dst] = m;
        return;
    case O_COPY:
        copy_to(i->dst, i->ty, i->a);
        out->last->mark = i->cc;
        return;
    case O_NEG:
    case O_NOT:
        copy_to(i->dst, i->ty, i->a);
        put(i->op, i->ty, i->dst, i->dst, 0)->tied = 1;
        return;
    case O_SEXT32:
    case O_ZEXT32:
        if (can_fold(i->a, T_INT)) {
            m = raw(O_LOAD, I64, i->dst, 0, 0);
            m->mt = i->op == O_SEXT32 ? T_INT : T_UINT;
            fold_load(m, i->a);
            append(out, m);
            return;
        }
        /* fall through */
    case O_SEXT8:
    case O_ZEXT8:
    case O_SEXT16:
    case O_ZEXT16:
        m = put(i->op, i->ty, i->dst, in_reg(i->a), 0);
        m->mark = i->op == O_ZEXT32 && m->a == i->a && is_clean[i->a];
        return;
    case O_TRUNC:
        copy_to(i->dst, I32, i->a);
        return;
    case O_FADD:
    case O_FSUB:
    case O_FMUL:
    case O_FDIV:
        if (i->ty != F80) {
            two_address(i->op, i->ty, i->dst, i->a, i->b);
            return;
        }
        /* fall through */
    case O_FNEG:
        if (i->ty != F80) {
            copy_to(i->dst, i->ty, i->a);
            put(O_FNEG, i->ty, i->dst, i->dst, 0)->tied = 1;
            return;
        }
        m = raw(i->op, F80, 0, 0, 0);
        x87_operands(m, i->a, i->b);
        x87_value(m, i->dst);
        return;
    case O_I2F:
    case O_F2I:
    case O_F2F:
        select_convert(i);
        return;
    case O_BITS:
        if (can_fold(i->a, i->ty == I64 ? T_DOUBLE : T_LONG)) {
            m = raw(O_LOAD, i->ty, i->dst, 0, 0);
            m->mt = i->ty == I64 ? T_LONG : T_DOUBLE;
            fold_load(m, i->a);
            append(out, m);
            return;
        }
        put(O_BITS, i->ty, i->dst, in_reg(i->a), 0);
        return;
    case O_SQRT:
        put(O_SQRT, i->ty, i->dst, in_reg(i->a), 0);
        return;
    case O_PACKED:
        if ((packed_op(i->imm)->form & ~PK_IMM) == PK_ONE) {
            m = put(O_PACKED, i->ty, i->dst, in_reg(i->a), 0);
        } else {
            m = raw(O_PACKED, i->ty, i->dst, i->dst, 0);
            m->tied = 1;
            if (i->b)
                m->b = in_reg(i->b);
            copy_to(i->dst, i->ty, i->a);
            append(out, m);
        }
        m->imm = i->imm;
        m->cc = i->cc;
        return;
    case O_SET:
        if ((i->ty == F32 || i->ty == F64)
            && (i->cc == CC_EQ || i->cc == CC_NE)) {
            t = new_vreg(i->ty);
            m = raw(O_FCMP, i->ty, t, t, 0);
            m->tied = 1;
            m->cc = i->cc;
            set_operand(m, i->b, 0);
            copy_to(t, i->ty, i->a);
            append(out, m);
            put(O_MOVMASK, i->ty, i->dst, t, 0);
            m = put(O_AND, I32, i->dst, i->dst, 0);
            m->tied = 1;
            m->bimm = 1;
            m->imm = 1;
            return;
        }
        m = raw(O_SET, i->ty, i->dst, 0, 0);
        compare_operands(m, i);
        append(out, m);
        return;
    case O_SELECT:
        /* the value for "no", then a comparison and a move if "yes".  What
         * is between these two must leave the flags alone: so a constant is
         * loaded before */
        k = in_reg(i->a);
        copy_to(i->dst, i->ty, i->b);
        m = raw(O_CMP, (int)i->imm, 0, 0, 0);
        test = *i;
        test.a = i->args[0];
        test.b = i->args[1];
        test.ty = (int)i->imm;
        compare_operands(m, &test);
        append(out, m);
        t = m->cc;
        m = put(O_CMOV, i->ty, i->dst, i->dst, k);
        m->tied = 1;
        m->cc = t;
        return;
    case O_STORE:
        select_store(i);
        return;
    case O_MEMCPY:
        select_memcpy(i);
        return;
    case O_CALL: case O_ASM:
        select_call(i);
        return;
    case O_VASAVE:
        m = raw(O_VASAVE, 0, 0, 0, 0);
        set_address(m, i->a, 0L);
        append(out, m);
        return;
    case O_JMP:
        put(O_JMP, 0, 0, 0, 0)->t = i->t;
        return;
    case O_CBR:
        m = raw(O_CBR, i->ty, 0, 0, 0);
        m->t = i->t;
        m->f = i->f;
        compare_operands(m, i);
        append(out, m);
        return;
    case O_JTAB:
        t = new_vreg(I64);
        k = in_reg(i->a);
        m = put(O_LEA, I64, t, 0, 0);
        m->mk = MK_TABLE;
        m->imm = new_label();
        i->imm = m->imm;
        m = put(O_JTAB, I64, 0, k, t);
        m->imm = i->imm;
        m->targets = i->targets;
        m->ntargets = i->ntargets;
        return;
    case O_RET:
        m = raw(O_RET, i->ty, 0, 0, 0);
        m->call = i->call;
        if (i->ty == F80 && i->a)
            x87_operands(m, i->a, 0);
        for (k = 0; k < i->call->nargs; k++)
            copy_to(i->call->hard[k], fn->type[i->call->arg[k]],
                    i->call->arg[k]);
        append(out, m);
        return;
    }
    select_binary(i);
}

static Block *successor(const Ins *i, int k)
{
    if (i->op == O_JTAB)
        return k < i->ntargets ? i->targets[k] : NULL;
    return k == 0 ? i->t : k == 1 ? i->f : NULL;
}

/* The variable whose value so far v is, if that is known. */
static int variable_of(int v)
{
    const Ins *d;

    d = v >= NHARD && v < fn->nvregs ? fn->def[v] : NULL;
    return d && d->block && d->op == O_PHI ? d->var : 0;
}

/* Hand the PHIs of the next blocks their values.  Each PHI gets a variable
 * of its own, written here and read at the start of its block, so the copies
 * cannot disturb each other; coalescing removes most of them.
 *
 * It can remove more if a variable is read before it is written: after
 * `second = least; least = d;` the PHI of `least` gets d, and that of
 * `second` what `least` was.  In this order both can stay where they are;
 * in the other one, what `least` was would have to be kept elsewhere. */
static void leave_block(const Ins *last, const Block *from, int *phi_var)
{
    enum { MOST = 64 };
    Block *s;
    Ins *i, *phi[MOST];
    int value[MOST], n, k, j, m, v, pick;

    for (k = 0; (s = successor(last, k)) != NULL; k++) {
        for (j = 0; j < k; j++)
            if (successor(last, j) == s)
                break;
        if (j < k)
            continue;
        n = 0;
        for (i = s->first; i && i->op == O_PHI; i = i->next)
            for (j = 0; j < i->nargs; j++) {
                if (i->from[j] != from)
                    continue;
                v = i->args[j];
                if (i->ty == F80) {
                    Ins *x;

                    x = raw(O_COPY, F80, phi_var[i->dst], 0, 0);
                    x87_operands(x, v, 0);
                    append(out, x);
                } else if (n < MOST) {
                    phi[n] = i;
                    value[n++] = v;
                } else {
                    copy_to(phi_var[i->dst], i->ty, v);
                }
            }
        while (n > 0) {
            /* the first one whose variable no other still reads */
            pick = 0;
            for (j = 0; j < n; j++) {
                for (m = 0; m < n; m++)
                    if (m != j && phi[j]->var
                        && variable_of(value[m]) == phi[j]->var)
                        break;
                if (m == n) {
                    pick = j;
                    break;
                }
            }
            copy_to(phi_var[phi[pick]->dst], phi[pick]->ty, value[pick]);
            n--;
            for (j = pick; j < n; j++) {
                phi[j] = phi[j + 1];
                value[j] = value[j + 1];
            }
        }
    }
}

/* Find the I32s that are computed by instructions which clear the upper half
 * of the register, as all of 32 bits do.  Only parameters, results of calls
 * and numbers that were cut may have something there. */
static void find_clean(void)
{
    Ins *i, *d;
    int k, j, again;

    is_clean = ir_alloc((size_t)nvalues);
    for (k = 0; k < fn->nblocks; k++)
        for (i = fn->block[k]->first; i; i = i->next)
            is_clean[i->dst] = i->ty == I32
                && ((i->op >= O_LOAD && i->op <= O_UMOD) || i->op == O_NEG
                    || i->op == O_NOT || i->op == O_SET || i->op == O_PHI
                    || (i->op >= O_SEXT8 && i->op <= O_ZEXT16));
    do {
        again = 0;
        for (k = 0; k < fn->nblocks; k++)
            for (i = fn->block[k]->first; i && i->op == O_PHI; i = i->next)
                for (j = 0; is_clean[i->dst] && j < i->nargs; j++) {
                    d = def_of(i->args[j]);
                    if (!is_clean[i->args[j]] && !(d && d->op == O_ICONST)) {
                        is_clean[i->dst] = 0;
                        again = 1;
                    }
                }
    } while (again);
}

static void select_code(void)
{
    Ins *i, *next, **first;
    int k, j, *u, *phi_var;

    nvalues = fn->nvregs;
    nuse = ir_alloc((size_t)nvalues * sizeof *nuse);
    made = ir_alloc((size_t)nvalues * sizeof *made);
    gone = ir_alloc((size_t)nvalues);
    phi_var = ir_alloc((size_t)nvalues * sizeof *phi_var);
    first = ir_alloc((size_t)(fn->nblocks + 1) * sizeof *first);
    x87_slot = NULL;
    x87_cap = 0;
    for (k = 0; k < fn->nblocks; k++) {
        first[k] = fn->block[k]->first;
        for (i = first[k]; i; i = i->next) {
            for (j = 0; (u = use_of(i, j)) != NULL; j++)
                if (*u >= NHARD)
                    nuse[*u]++;
            if (i->op == O_PHI)
                phi_var[i->dst] = new_vreg(i->ty);
        }
    }
    find_clean();
    /* the old lists must survive while PHIs are looked up */
    for (k = 0; k < fn->nblocks; k++) {
        Block *b;

        b = ir_alloc(sizeof *b);
        b->first = b->last = NULL;
        out = b;
        taken = fn->block[k];
        memory_version = 1;
        for (i = first[k]; i; i = next) {
            next = i->next;
            source_of = i->at;
            if (!next)
                leave_block(i, fn->block[k], phi_var);
            select_ins(i, phi_var);
        }
        fn->block[k]->front = &fn->block[k]->idom;    /* room for one */
        fn->block[k]->idom = b;
    }
    source_of = NULL;
    for (k = 0; k < fn->nblocks; k++) {
        fn->block[k]->first = fn->block[k]->idom->first;
        fn->block[k]->last = fn->block[k]->idom->last;
        for (i = fn->block[k]->first; i; i = i->next)
            i->block = fn->block[k];
    }
}

/* ---- what instructions read and write ---- */

static int add_uses(Ins *i, int **u, int n)
{
    if (i->a)
        u[n++] = &i->a;
    if (i->b)
        u[n++] = &i->b;
    if (i->base)
        u[n++] = &i->base;
    if (i->index)
        u[n++] = &i->index;
    if (i->xa)
        n = add_uses(i->xa, u, n);
    if (i->xb)
        n = add_uses(i->xb, u, n);
    return n;
}

static int hard_uses(const Ins *i, int *r)
{
    int n, k;

    n = 0;
    switch (i->op) {
    case O_CALL: case O_ASM:
        if (i->call->nfp >= 0)
            r[n++] = RAX;
        /* fall through */
    case O_RET:
        for (k = 0; k < i->call->nargs; k++)
            r[n++] = i->call->hard[k];
        break;
    case O_DIVX: case O_UDIVX: case O_MULHSX: case O_MULHUX:
        r[n++] = RAX;
        break;
    case O_REPMOVS:
        r[n++] = RDI;
        r[n++] = RSI;
        break;
    case O_VASAVE:
        r[n++] = RAX;
        r[n++] = RDI;
        r[n++] = RSI;
        r[n++] = RDX;
        r[n++] = RCX;
        r[n++] = R8;
        r[n++] = R9;
        for (k = 0; k < 8; k++)
            r[n++] = XMM0 + k;
        break;
    }
    return n;
}

static int hard_defs(const Ins *i, int *r)
{
    static const int volatile_gp[] = {
        RAX, RCX, RDX, RSI, RDI, R8, R9, R10, R11
    };
    int n, k;

    n = 0;
    switch (i->op) {
    case O_CALL:
        for (k = 0; k < 9; k++)
            r[n++] = volatile_gp[k];
        for (k = 0; k < 16; k++)
            r[n++] = XMM0 + k;
        break;
    case O_ASM:
        return asm_changes(i->call->text, r);
    case O_DIVX: case O_UDIVX: case O_MULHSX: case O_MULHUX:
        r[n++] = RAX;
        r[n++] = RDX;
        break;
    case O_REPMOVS:
        r[n++] = RDI;
        r[n++] = RSI;
        r[n++] = RCX;
        break;
    }
    return n;
}

static int has_effect(const Ins *i)
{
    switch (i->op) {
    case O_STORE: case O_CALL: case O_ASM: case O_VASAVE: case O_JMP:
    case O_CBR:
    case O_JTAB: case O_RET: case O_REPMOVS: case O_DIVX: case O_UDIVX:
    case O_MULHSX: case O_MULHUX:
        return 1;
    }
    return i->vol || i->dst < NHARD || i->bmem == 2;
}

static void remove_unused(void)
{
    int *count, k, j, n, again, *u[MAX_USES];
    Ins *i, *prev;

    count = ir_alloc((size_t)fn->nvregs * sizeof *count);
    for (k = 0; k < fn->nblocks; k++)
        for (i = fn->block[k]->first; i; i = i->next) {
            n = add_uses(i, u, 0);
            for (j = 0; j < n; j++)
                count[*u[j]] += !(i->tied && u[j] == &i->a);
        }
    do {
        again = 0;
        for (k = fn->nblocks - 1; k >= 0; k--)
            for (i = fn->block[k]->last; i; i = prev) {
                prev = i->prev;
                if (has_effect(i) || count[i->dst])
                    continue;
                n = add_uses(i, u, 0);
                for (j = 0; j < n; j++)
                    count[*u[j]] -= !(i->tied && u[j] == &i->a);
                remove_ins(i);
                again = 1;
            }
    } while (again);
}

/* ---- register allocation ---- */

enum {
    AT_START, AT_SIMPLIFY, AT_FREEZE, AT_SPILL, AT_STACK, AT_COALESCED,
    AT_COLORED, AT_SPILLED
};
enum { M_WORK, M_ACTIVE, M_DONE };

typedef struct Link {
    int to, next;
} Link;

typedef struct Move {
    int dst, src, state;
} Move;

/* A function whose graph would have more edges than this is left to the simple
 * code generator, as thousands of variables in use at once would take
 * gigabytes. */
#ifndef MAX_EDGES
#define MAX_EDGES 8000000
#endif

static int nregs_;            /* number of nodes */
static int *degree, *alias, *color, *where;
static int *adj;              /* first link of each node */
static int *moves, *moves_end;        /* the moves of a node: its first
                                       * and its last link */
static int *open, *open_end;  /* the same without those that were seen done */
static int *pending;          /* moves of a node that are not done */
static int *joined;           /* nodes that were made one with it */
static double *cost;          /* of living in memory */
static double *around;        /* of being saved around the calls instead */
static Link *links;
static int nlinks, links_cap;
static Move *move;
static int nmoves, moves_cap;
static unsigned long *pairs;  /* a hash set of edges */
static unsigned long npairs, pairs_cap;
static int *stack, nstack;
static int *todo, ntodo, todo_cap;    /* to simplify */
static int *freeze, nfreeze, freeze_cap;
static int *work_move, nwork_move, work_move_cap;
static int *stamp, stamp_now;

static void *more(void *p, int n, int *cap, size_t size)
{
    if (n < *cap)
        return p;
    *cap = *cap ? *cap * 2 : 1024;
    p = realloc(p, (size_t)*cap * size);
    if (!p)
        die("out of memory");
    return p;
}

static int is_sse(int v)
{
    return v < NHARD ? v >= XMM0 : fn->type[v] >= F32;
}

static int colors(int v)
{
    return is_sse(v) ? 16 : 15;       /* all but %rsp */
}

static unsigned long *pair_place(unsigned long key)
{
    unsigned long h;

    h = key * 0x9e3779b97f4a7c15UL >> 20;
    for (h &= pairs_cap - 1; pairs[h] && pairs[h] != key;
         h = (h + 1) & (pairs_cap - 1))
        ;
    return &pairs[h];
}

static unsigned long pair_key(int a, int b)
{
    return a < b ? (unsigned long)a << 32 | (unsigned long)b
        : (unsigned long)b << 32 | (unsigned long)a;
}

static int interfere(int a, int b)
{
    return *pair_place(pair_key(a, b)) != 0;
}

static void add_link(int *head, int to)
{
    links = more(links, nlinks + 1, &links_cap, sizeof *links);
    nlinks++;
    links[nlinks].to = to;
    links[nlinks].next = *head;
    *head = nlinks;
}

static void add_move(int v, int m)
{
    add_link(&moves[v], m);
    if (!moves_end[v])
        moves_end[v] = moves[v];
    add_link(&open[v], m);
    if (!open_end[v])
        open_end[v] = open[v];
    pending[v]++;
}

/* Put the list of v at the end of that of u. */
static void join_lists(int *head, int *end, int u, int v)
{
    if (!head[v])
        return;
    if (head[u])
        links[end[u]].next = head[v];
    else
        head[u] = head[v];
    end[u] = end[v];
}

static void add_edge(int a, int b)
{
    unsigned long *p, *old, k, n;

    if (a == b || is_sse(a) != is_sse(b) || npairs >= MAX_EDGES)
        return;
    p = pair_place(pair_key(a, b));
    if (*p)
        return;
    *p = pair_key(a, b);
    if (++npairs * 2 > pairs_cap) {
        old = pairs;
        n = pairs_cap;
        pairs_cap *= 2;
        pairs = calloc(pairs_cap, sizeof *pairs);
        if (!pairs)
            die("out of memory");
        for (k = 0; k < n; k++)
            if (old[k])
                *pair_place(old[k]) = old[k];
        free(old);
    }
    if (a >= NHARD) {
        add_link(&adj[a], b);
        degree[a]++;
    }
    if (b >= NHARD) {
        add_link(&adj[b], a);
        degree[b]++;
    }
}

static int in_graph(int v)
{
    return v && (v < NHARD || fn->type[v] != F80);
}

static void find_liveness(unsigned long *sets, size_t words)
{
    Block *b, *s;
    Ins *i;
    int k, j, n, *u[MAX_USES], again;
    size_t w;
    unsigned long x;

    for (k = 0; k < fn->nblocks; k++) {
        b = fn->block[k];
        b->in = sets + 4 * words * (size_t)k;
        b->out = b->in + words;
        b->use = b->out + words;
        b->def = b->use + words;
        for (i = b->first; i; i = i->next) {
            n = add_uses(i, u, 0);
            for (j = 0; j < n; j++)
                if (*u[j] >= NHARD && !(b->def[*u[j] / 64] >> *u[j] % 64 & 1))
                    b->use[*u[j] / 64] |= 1UL << *u[j] % 64;
            if (i->dst >= NHARD)
                b->def[i->dst / 64] |= 1UL << i->dst % 64;
        }
    }
    do {
        again = 0;
        for (k = fn->nblocks - 1; k >= 0; k--) {
            b = fn->block[k];
            for (j = 0; (s = successor(b->last, j)) != NULL; j++)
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

/* the set of live registers while walking through a block */
static int *live, *live_at, nlive;

static void live_add(int v)
{
    if (!live_at[v]) {
        live[nlive++] = v;
        live_at[v] = nlive;
    }
}

static void live_remove(int v)
{
    int last;

    if (live_at[v]) {
        last = live[--nlive];
        live[live_at[v] - 1] = last;
        live_at[last] = live_at[v];
        live_at[v] = 0;
    }
}

/* A ZEXT32 with a mark needs no instruction if it gets the register of its
 * operand; and a COPY with one is there to get another. */
static int is_move(const Ins *i)
{
    return (i->op == O_COPY ? !i->mark : i->op == O_ZEXT32 && i->mark)
        && in_graph(i->dst) && in_graph(i->a)
        && is_sse(i->dst) == is_sse(i->a);
}

/* After `x <- s` and `y <- s`, x and y are the same value, for as long as
 * none of the three is written again.  So the second copy does not disturb
 * x, as it does not disturb s, and the two can have one register.  A loop
 * hands what it has computed to two places in this way: to its next round
 * and to what follows it.
 *
 * This finds, for the copies of a block, the variables that have the value
 * copied: twin[] has them in the order of the instructions. */
typedef struct {
    const Ins *at;
    int with;
} Twin;

static Twin *twin;
static int ntwins, twins_cap;

/* Do the two put the same constant into their registers? */
static int same_constant(const Ins *a, const Ins *b)
{
    if (a->op != b->op || a->ty != b->ty || a->ty == F80)
        return 0;
    if (a->op == O_ICONST)
        return a->imm == b->imm;
    /* 0.0 and -0.0 are equal and not the same */
    return a->op == O_FCONST && memcmp(&a->fnum, &b->fnum, 10) == 0;
}

static void find_twins(const Block *b)
{
    enum { MOST = 24 };
    int var[MOST], number[MOST], type[MOST], n, next, k, j, nd, d[40];
    const Ins *i, *loaded[MOST];

    ntwins = n = 0;
    next = 1;
    for (i = b->first; i; i = i->next) {
        if ((i->op == O_ICONST || i->op == O_FCONST) && in_graph(i->dst)
            && i->ty != F80) {
            /* a constant: those that have it are the same value too */
            k = 0;
            for (j = 0; j < n; j++)
                if (var[j] != i->dst && type[j] == i->ty && loaded[j]
                    && same_constant(loaded[j], i)) {
                    twin = more(twin, ntwins, &twins_cap, sizeof *twin);
                    twin[ntwins].at = i;
                    twin[ntwins++].with = var[j];
                    k = number[j];
                }
            for (j = 0; j < n && var[j] != i->dst; j++)
                ;
            if (j == n && n < MOST)
                var[n++] = i->dst;
            if (j < n) {
                number[j] = k ? k : next++;
                type[j] = i->ty;
                loaded[j] = i;
            }
            continue;
        }
        if (is_move(i) && i->dst != i->a) {
            /* the number of the value, which the target has from now on */
            for (k = 0; k < n && var[k] != i->a; k++)
                ;
            if (k == n && n < MOST) {
                var[n] = i->a;
                type[n] = -1;         /* by no copy */
                loaded[n] = NULL;
                number[n++] = next++;
            }
            for (j = 0; j < n; j++)
                if (k < n && j != k && number[j] == number[k]
                    && type[j] == i->ty && var[j] != i->dst) {
                    twin = more(twin, ntwins, &twins_cap, sizeof *twin);
                    twin[ntwins].at = i;
                    twin[ntwins++].with = var[j];
                }
            for (j = 0; j < n && var[j] != i->dst; j++)
                ;
            if (j == n && k < n && n < MOST)
                var[n++] = i->dst;
            if (j < n) {
                number[j] = k < n ? number[k] : next++;
                type[j] = k < n ? i->ty : -1;
                loaded[j] = k < n ? loaded[k] : NULL;
            }
            continue;
        }
        nd = hard_defs(i, d);
        if (i->dst)
            d[nd++] = i->dst;
        for (k = 0; k < nd; k++)
            for (j = 0; j < n; j++)
                if (var[j] == d[k]) {
                    number[j] = next++;
                    type[j] = -1;
                    loaded[j] = NULL;
                }
    }
}

static int is_twin(const Ins *i, int v, int last)
{
    for (; last >= 0 && twin[last].at == i; last--)
        if (twin[last].with == v)
            return 1;
    return 0;
}

static void build_graph(void)
{
    unsigned long *sets, x;
    size_t words, w;
    Block *b;
    Ins *i;
    int k, j, n, nd, d[40], r[40], nr, *u[MAX_USES], v, t;
    double weight;

    words = (size_t)nregs_ / 64 + 1;
    sets = calloc((size_t)fn->nblocks * 4 * words, sizeof *sets);
    live = calloc((size_t)nregs_ + 1, sizeof *live);
    live_at = calloc((size_t)nregs_ + 1, sizeof *live_at);
    if (!sets || !live || !live_at)
        die("out of memory");
    find_liveness(sets, words);
    for (k = 0; k < fn->nblocks; k++) {
        b = fn->block[k];
        weight = b->runs;
        for (w = 0; w < words; w++)
            for (x = b->out[w], v = (int)w * 64; x; x >>= 1, v++)
                if (x & 1 && in_graph(v))
                    live_add(v);
        find_twins(b);
        t = ntwins - 1;
        for (i = b->last; i; i = i->prev) {
            n = add_uses(i, u, 0);
            if (is_move(i)) {
                live_remove(i->a);
                move = more(move, nmoves, &moves_cap, sizeof *move);
                move[nmoves].dst = i->dst;
                move[nmoves].src = i->a;
                move[nmoves].state = M_WORK;
                add_move(i->dst, nmoves);
                add_move(i->a, nmoves);
                work_move = more(work_move, nwork_move, &work_move_cap,
                                 sizeof *work_move);
                work_move[nwork_move++] = nmoves++;
            }
            for (v = 0; i->op == O_CALL && v < nlive; v++)
                if (live[v] >= NHARD && live[v] != i->dst
                    && !is_sse(live[v]))
                    around[live[v]] += 2 * weight;
            nd = hard_defs(i, d);
            if (in_graph(i->dst))
                d[nd++] = i->dst;
            for (j = 0; j < nd; j++)
                live_add(d[j]);
            for (j = 0; j < nd; j++) {
                for (v = 0; v < nlive; v++)
                    if (t < 0 || twin[t].at != i || d[j] != i->dst
                        || !is_twin(i, live[v], t))
                        add_edge(live[v], d[j]);
                if (d[j] >= NHARD)
                    cost[d[j]] += weight;
            }
            while (t >= 0 && twin[t].at == i)
                t--;
            for (j = 0; j < nd; j++)
                live_remove(d[j]);
            nr = hard_uses(i, r);
            for (j = 0; j < nr; j++)
                live_add(r[j]);
            for (j = 0; j < n; j++) {
                if (!in_graph(*u[j]))
                    continue;
                live_add(*u[j]);
                if (*u[j] >= NHARD)
                    cost[*u[j]] += weight;
                /* these write %rdx before they read the divisor */
                if (i->op == O_DIVX || i->op == O_UDIVX) {
                    add_edge(*u[j], RAX);
                    add_edge(*u[j], RDX);
                }
            }
        }
        while (nlive > 0)
            live_remove(live[nlive - 1]);
    }
    free(sets);
    free(live);
    free(live_at);
}

/* Has v, a node that stands for itself, moves that are not done? */
static int has_moves(int v)
{
    return pending[v] > 0;
}

/* The moves of v that waited are tried again.  Those that are done leave
 * the list here, so that it is not walked for nothing the next time. */
static void enable_moves(int v)
{
    int l, m, last, *at;

    last = 0;
    for (at = &open[v]; (l = *at) != 0;) {
        m = links[l].to;
        if (move[m].state == M_DONE) {
            *at = links[l].next;
            continue;
        }
        if (move[m].state == M_ACTIVE) {
            move[m].state = M_WORK;
            work_move = more(work_move, nwork_move, &work_move_cap,
                             sizeof *work_move);
            work_move[nwork_move++] = m;
        }
        last = l;
        at = &links[l].next;
    }
    open_end[v] = last;
}

static void set_todo(int v)
{
    where[v] = AT_SIMPLIFY;
    todo = more(todo, ntodo, &todo_cap, sizeof *todo);
    todo[ntodo++] = v;
}

static void set_freeze(int v)
{
    where[v] = AT_FREEZE;
    freeze = more(freeze, nfreeze, &freeze_cap, sizeof *freeze);
    freeze[nfreeze++] = v;
}

static int is_removed(int v)
{
    return where[v] == AT_STACK || where[v] == AT_COALESCED;
}

static void lower_degree(int v)
{
    int l;

    if (v < NHARD)
        return;
    if (degree[v]-- != colors(v))
        return;
    enable_moves(v);
    for (l = adj[v]; l; l = links[l].next)
        if (!is_removed(links[l].to) && links[l].to >= NHARD)
            enable_moves(links[l].to);
    if (where[v] == AT_SPILL) {
        if (has_moves(v))
            set_freeze(v);
        else
            set_todo(v);
    }
}

/* The node that v is a part of.  The way there is made short for the
 * next time. */
static int representative(int v)
{
    int r, next;

    for (r = v; where[r] == AT_COALESCED; r = alias[r])
        ;
    for (; where[v] == AT_COALESCED; v = next) {
        next = alias[v];
        alias[v] = r;
    }
    return r;
}

static void move_done(int m)
{
    move[m].state = M_DONE;
    pending[representative(move[m].dst)]--;
    pending[representative(move[m].src)]--;
}

static void maybe_todo(int v)
{
    if (v >= NHARD && !has_moves(v) && degree[v] < colors(v)
        && where[v] == AT_FREEZE)
        set_todo(v);
}

static int can_coalesce(int u, int v)
{
    int l, t, n, k;

    if (u < NHARD) {                  /* George's test */
        for (l = adj[v]; l; l = links[l].next) {
            t = links[l].to;
            if (!is_removed(t) && t >= NHARD && degree[t] >= colors(t)
                && !interfere(t, u))
                return 0;
            if (t < NHARD && t == u)
                return 0;
        }
        return 1;
    }
    /* the same test for two that are not hard: the neighbors of v, the
     * smaller one, that matter are neighbors of u already */
    for (l = adj[v]; l; l = links[l].next) {
        t = links[l].to;
        if (!is_removed(t) && (t < NHARD || degree[t] >= colors(t))
            && !interfere(t, u))
            break;
    }
    if (!l)
        return 1;
    /* Briggs's: the result has few neighbors that matter */
    stamp_now++;
    n = 0;
    for (k = 0; k < 2; k++)
        for (l = adj[k ? v : u]; l; l = links[l].next) {
            t = links[l].to;
            if (is_removed(t) || stamp[t] == stamp_now)
                continue;
            stamp[t] = stamp_now;
            if ((t < NHARD || degree[t] >= colors(t)) && ++n >= colors(u))
                return 0;
        }
    return 1;
}

static void coalesce(int m)
{
    int u, v, t, l;

    u = representative(move[m].dst);
    v = representative(move[m].src);
    if (v < NHARD) {
        t = u;
        u = v;
        v = t;
    }
    if (u == v) {
        move_done(m);
        maybe_todo(u);
        return;
    }
    if (v < NHARD || interfere(u, v)) {
        move_done(m);
        maybe_todo(u);
        maybe_todo(v);
        return;
    }
    /* the smaller one becomes a part of the other, so that a long row of
     * moves does not walk its growing lists again and again */
    if (u >= NHARD && joined[u] < joined[v]) {
        t = u;
        u = v;
        v = t;
    }
    if (!can_coalesce(u, v)) {
        move[m].state = M_ACTIVE;
        return;
    }
    move_done(m);
    where[v] = AT_COALESCED;
    alias[v] = u;
    pending[u] += pending[v];
    joined[u] += joined[v] + 1;
    cost[u] += cost[v];
    around[u] += around[v];
    if (fn->var[v] && u >= NHARD)
        fn->var[u] = 1;
    enable_moves(v);
    join_lists(moves, moves_end, u, v);
    join_lists(open, open_end, u, v);
    for (l = adj[v]; l; l = links[l].next) {
        t = links[l].to;
        if (is_removed(t))
            continue;
        add_edge(t, u);
        lower_degree(t);
    }
    if (u >= NHARD && degree[u] >= colors(u) && where[u] == AT_FREEZE)
        where[u] = AT_SPILL;
    maybe_todo(u);
}

static void freeze_moves(int v)
{
    int l, m, other;

    for (l = open[v]; l; l = links[l].next) {
        m = links[l].to;
        if (move[m].state == M_DONE)
            continue;
        move_done(m);
        other = representative(move[m].dst);
        if (other == representative(v))
            other = representative(move[m].src);
        maybe_todo(other);
    }
}

/* Is v, which is needed after calls, cheaper to save around them than to
 * keep in memory? */
static int is_saved(int v)
{
    return around[v] > 0.0 && around[v] < cost[v] && !fn->var[v];
}

static int choose_spill(void)
{
    int v, best;
    double c, least;

    best = 0;
    least = 0.0;
    for (v = NHARD; v < nregs_; v++) {
        if (where[v] != AT_SPILL)
            continue;
        c = fn->var[v] ? 1e30
            : (is_saved(v) ? around[v] : cost[v]) / degree[v];
        if (!best || c < least) {
            best = v;
            least = c;
        }
    }
    return best;
}

static void simplify_graph(void)
{
    int v, l;

    for (v = NHARD; v < nregs_; v++) {
        if (!in_graph(v) || (!adj[v] && !moves[v] && cost[v] == 0.0))
            continue;
        if (degree[v] >= colors(v))
            where[v] = AT_SPILL;
        else if (has_moves(v))
            set_freeze(v);
        else
            set_todo(v);
    }
    for (;;) {
        if (ntodo > 0) {
            v = todo[--ntodo];
            if (where[v] != AT_SIMPLIFY)
                continue;
            where[v] = AT_STACK;
            stack[nstack++] = v;
            for (l = adj[v]; l; l = links[l].next)
                if (!is_removed(links[l].to))
                    lower_degree(links[l].to);
        } else if (nwork_move > 0) {
            l = work_move[--nwork_move];
            if (move[l].state == M_WORK)
                coalesce(l);
        } else if (nfreeze > 0) {
            v = freeze[--nfreeze];
            if (where[v] != AT_FREEZE)
                continue;
            set_todo(v);
            freeze_moves(v);
        } else {
            v = choose_spill();
            if (!v)
                break;
            set_todo(v);
            freeze_moves(v);
        }
    }
}

/* Returns the number of registers that must be spilled. */
static int assign_colors(void)
{
    static const int order[] = {
        RAX, RCX, RDX, RSI, RDI, R8, R9, R10, R11, RBX, RBP, R12, R13, R14,
        R15
    };
    char used[NHARD], taken[NHARD];
    int v, l, k, c, t, spilled;

    memset(used, 0, sizeof used);
    for (v = 1; v < NHARD; v++) {
        color[v] = v;
        where[v] = AT_COLORED;
    }
    spilled = 0;
    while (nstack > 0) {
        v = stack[--nstack];
        memset(taken, 0, sizeof taken);
        for (l = adj[v]; l; l = links[l].next) {
            t = representative(links[l].to);
            if (where[t] == AT_COLORED)
                taken[color[t]] = 1;
        }
        c = 0;
        /* a register that saves a move */
        for (l = moves[v]; l && !c; l = links[l].next) {
            t = representative(move[links[l].to].dst);
            if (t == v)
                t = representative(move[links[l].to].src);
            if (t != v && where[t] == AT_COLORED && color[t] != RSP
                && !taken[color[t]])
                c = color[t];
        }
        if (!c && is_sse(v)) {
            for (k = 0; k < 16 && !c; k++)
                if (!taken[XMM0 + k])
                    c = XMM0 + k;
        } else if (!c) {
            for (k = 0; k < 15 && !c; k++)
                if (!taken[order[k]] && (k < 9 || used[order[k]]))
                    c = order[k];
            for (k = 9; k < 15 && !c; k++)
                if (!taken[order[k]])
                    c = order[k];
        }
        if (!c) {
            where[v] = AT_SPILLED;
            spilled++;
            continue;
        }
        used[c] = 1;
        where[v] = AT_COLORED;
        color[v] = c;
    }
    return spilled;
}

/* ---- spilling ---- */

static int *spill_slot;       /* by representative */
static int *save_slot;        /* where a value is saved around calls */
static int nsave;

static int slot_if_spilled(int v)
{
    int r;

    if (v < NHARD || v >= nregs_ || fn->type[v] == F80)
        return 0;
    r = representative(v);
    if (where[r] != AT_SPILLED)
        return 0;
    if (!spill_slot[r])
        spill_slot[r] = r < nsave && save_slot[r] ? save_slot[r]
            : fn->type[r] == V128 ? new_slot(16L, 16) : new_slot(8L, 8);
    return spill_slot[r];
}

static int spill_temp(int ty)
{
    int t;

    t = new_vreg(ty);
    fn->var[t] = 1;
    return t;
}

static Ins *slot_access(int op, int ty, int v, int slot)
{
    Ins *m;

    m = raw(op, ty, op == O_LOAD ? v : 0, 0, op == O_STORE ? v : 0);
    m->mt = natural_mem(ty);
    m->mk = MK_SLOT;
    m->slot = slot;
    return m;
}

static void insert_after(Ins *at, Ins *i)
{
    if (at->next)
        insert_before(at->next, i);
    else
        append(at->block, i);
}

static int takes_memory(const Ins *i)
{
    if (i->bimm || i->bmem || i->xa)
        return 0;
    switch (i->op) {
    case O_ADD: case O_SUB: case O_AND: case O_OR: case O_XOR: case O_MUL:
    case O_FADD: case O_FSUB: case O_FMUL: case O_FDIV: case O_FCMP:
    case O_SET: case O_CBR: case O_DIVX: case O_UDIVX: case O_MULHSX:
    case O_MULHUX: case O_MULI: case O_I2F: case O_F2I: case O_F2F:
    case O_CMP: case O_CMOV:
        return 1;
    }
    return 0;
}

static void use_slot(Ins *i, int slot, int bmem)
{
    i->bmem = bmem;
    i->mk = MK_SLOT;
    i->slot = slot;
    i->disp = 0;
}

static int operand_slot(int v, int ty)
{
    /* the operand must have the size of the operation */
    return fn->type[v] == ty ? slot_if_spilled(v) : 0;
}

static void spill_leaves(Ins *i)
{
    int s;

    if (i->b && (i->op == O_I2F || i->op == O_F2F) && takes_memory(i)
        && (s = slot_if_spilled(i->b)) != 0) {
        i->b = 0;
        use_slot(i, s, 1);
    }
    if (i->xa)
        spill_leaves(i->xa);
    if (i->xb)
        spill_leaves(i->xb);
}

static void rewrite(Ins *i)
{
    int s, d, *u[MAX_USES], n, k, j, t, v, from[MAX_USES], to[MAX_USES], nt;
    Ins *m;

    /* what was saved around a call, and lives in that place now */
    if (i->mk == MK_SLOT && !i->xa && !i->xb
        && ((i->op == O_STORE && slot_if_spilled(i->b) == i->slot)
            || (i->op == O_LOAD && slot_if_spilled(i->dst) == i->slot))) {
        remove_ins(i);
        return;
    }
    if (i->op == O_COPY && i->ty != F80) {
        s = slot_if_spilled(i->a);
        d = slot_if_spilled(i->dst);
        if (!s && !d)
            return;
        if (s && d) {
            if (s != d) {
                t = spill_temp(i->ty);
                insert_before(i, slot_access(O_LOAD, i->ty, t, s));
                insert_before(i, slot_access(O_STORE, i->ty, t, d));
            }
        } else if (s) {
            insert_before(i, slot_access(O_LOAD, i->ty, i->dst, s));
        } else {
            insert_before(i, slot_access(O_STORE, i->ty, i->a, d));
        }
        remove_ins(i);
        return;
    }
    if (i->op == O_ICONST && fits32(i->imm)
        && (d = slot_if_spilled(i->dst)) != 0) {
        m = slot_access(O_STORE, i->ty, 0, d);
        m->bimm = 1;
        m->imm = i->imm;
        insert_before(i, m);
        remove_ins(i);
        return;
    }
    spill_leaves(i);
    /* use slots directly where the instruction can */
    if (i->b && takes_memory(i)) {
        t = i->op == O_I2F || i->op == O_F2I || i->op == O_F2F ? i->cc
            : i->ty;
        s = operand_slot(i->b, t);
        if (s) {
            i->b = 0;
            use_slot(i, s, 1);
        }
    }
    if (!i->bmem && i->ty < F32
        && (i->op == O_SET || i->op == O_CBR || i->op == O_CMP)
        && i->a && (s = operand_slot(i->a, i->ty)) != 0) {
        i->a = 0;
        use_slot(i, s, 2);
    }
    if (i->tied && !i->bmem && i->ty < F32 && i->op != O_MUL
        && i->op != O_CMOV && (s = operand_slot(i->dst, i->ty)) != 0) {
        i->a = i->dst = 0;
        use_slot(i, s, 2);
    }
    /* everything else goes through new registers with short lives */
    nt = 0;
    n = add_uses(i, u, 0);
    for (k = 0; k < n; k++) {
        v = *u[k];
        s = slot_if_spilled(v);
        if (!s)
            continue;
        for (j = 0; j < nt && from[j] != v; j++)
            ;
        if (j == nt) {
            from[nt] = v;
            to[nt] = spill_temp(fn->type[v]);
            insert_before(i, slot_access(O_LOAD, fn->type[v], to[nt], s));
            nt++;
        }
        *u[k] = to[j];
    }
    s = i->dst ? slot_if_spilled(i->dst) : 0;
    if (s) {
        v = i->dst;
        for (j = 0; j < nt && from[j] != v; j++)
            ;
        i->dst = i->tied && j < nt ? to[j] : spill_temp(fn->type[v]);
        insert_after(i, slot_access(O_STORE, fn->type[v], i->dst, s));
    }
}

static void *zeroed(size_t n, size_t size);

/* ---- registers that calls change ----
 *
 * A call changes all registers of floating numbers, so a number that is
 * needed after a call cannot stay in one.  It can live in memory, and cost
 * something wherever it is used, or it is kept in a register, saved before
 * each such call and restored after it.  That is chosen here where it is
 * cheaper, as in a loop that only calls where it fails.  Integers have
 * registers that calls keep; the same choice is made for those that get
 * none of these, when the registers are given out. */

/* Walk through the calls with the registers that are needed after them.  The
 * first time, add up what either way costs; then save those of `chosen`. */
static void across_calls(double *in_memory, double *saved, const char *chosen,
                         int *slot)
{
    Block *b;
    Ins *i, *prev;
    size_t words, w;
    unsigned long x;
    double weight;
    int k, j, n, v, t, *u[MAX_USES];

    words = (size_t)nregs_ / 64 + 1;
    for (k = 0; k < fn->nblocks; k++) {
        b = fn->block[k];
        weight = b->runs;
        for (w = 0; w < words; w++)
            for (x = b->out[w], v = (int)w * 64; x; x >>= 1, v++)
                if (x & 1 && v >= NHARD && in_graph(v))
                    live_add(v);
        for (i = b->last; i; i = prev) {
            prev = i->prev;
            if (i->op == O_CALL) {
                for (j = 0; j < nlive; j++) {
                    v = live[j];
                    if (v == i->dst || (chosen ? !chosen[v] : !is_sse(v)))
                        continue;
                    if (!chosen) {
                        saved[v] += 2 * weight;
                        continue;
                    }
                    t = fn->type[v];
                    if (!slot[v])
                        slot[v] = t == V128 ? new_slot(16L, 16)
                            : new_slot(8L, 8);
                    insert_before(i, slot_access(O_STORE, t, v, slot[v]));
                    insert_after(i, slot_access(O_LOAD, t, v, slot[v]));
                }
            }
            if (i->dst >= NHARD && in_graph(i->dst)) {
                live_remove(i->dst);
                if (!chosen)
                    in_memory[i->dst] += weight;
            }
            n = add_uses(i, u, 0);
            for (j = 0; j < n; j++) {
                if (*u[j] < NHARD || !in_graph(*u[j]))
                    continue;
                live_add(*u[j]);
                if (!chosen)
                    in_memory[*u[j]] += weight;
            }
        }
        while (nlive > 0)
            live_remove(live[nlive - 1]);
    }
}

static void save_across_calls(void)
{
    unsigned long *sets;
    double *in_memory, *saved;
    char *chosen;
    int *slot, v, any;
    size_t size, words;

    nregs_ = fn->nvregs;
    size = (size_t)nregs_ + 1;
    words = (size_t)nregs_ / 64 + 1;
    sets = zeroed((size_t)fn->nblocks * 4 * words, sizeof *sets);
    live = zeroed(size, sizeof *live);
    live_at = zeroed(size, sizeof *live_at);
    in_memory = zeroed(size, sizeof *in_memory);
    saved = zeroed(size, sizeof *saved);
    chosen = zeroed(size, 1);
    slot = zeroed(size, sizeof *slot);
    find_liveness(sets, words);
    across_calls(in_memory, saved, NULL, slot);
    any = 0;
    for (v = NHARD; v < nregs_; v++)
        if (saved[v] > 0 && saved[v] < in_memory[v] && !fn->var[v])
            any = chosen[v] = 1;
    if (any)
        across_calls(in_memory, saved, chosen, slot);
    free(sets);
    free(live);
    free(live_at);
    free(in_memory);
    free(saved);
    free(chosen);
    free(slot);
}

static void *zeroed(size_t n, size_t size)
{
    void *p;

    p = calloc(n, size);
    if (!p)
        die("out of memory");
    return p;
}

/* The integers that got no register: save those around the calls that are
 * cheaper so.  They are no longer needed after a call then, and the next
 * round finds them another register. */
static void save_instead(void)
{
    unsigned long *sets;
    char *chosen;
    int v, any;
    size_t size, words;

    size = (size_t)nregs_ + 1;
    chosen = zeroed(size, 1);
    any = 0;
    for (v = NHARD; v < nsave; v++)
        if (in_graph(v) && !is_sse(v)
            && where[representative(v)] == AT_SPILLED
            && is_saved(representative(v)))
            any = chosen[v] = 1;
    if (any) {
        words = (size_t)nregs_ / 64 + 1;
        sets = zeroed((size_t)fn->nblocks * 4 * words, sizeof *sets);
        live = zeroed(size, sizeof *live);
        live_at = zeroed(size, sizeof *live_at);
        find_liveness(sets, words);
        across_calls(NULL, NULL, chosen, save_slot);
        for (v = NHARD; v < nsave; v++)
            if (chosen[v] && where[v] == AT_SPILLED)
                where[v] = AT_START;
        free(sets);
        free(live);
        free(live_at);
    }
    free(chosen);
}

static int allocate(void)
{
    int round, spilled, k, v, j, n, *u[MAX_USES];
    size_t size;
    Ins *i, *next;
    char *temps;

    spilled = 1;
    nsave = fn->nvregs;
    save_slot = zeroed((size_t)nsave + 1, sizeof *save_slot);
    for (round = 0; spilled && round < 30; round++) {
        nregs_ = fn->nvregs;
        size = (size_t)nregs_ + 1;
        degree = zeroed(size, sizeof *degree);
        alias = zeroed(size, sizeof *alias);
        color = zeroed(size, sizeof *color);
        where = zeroed(size, sizeof *where);
        adj = zeroed(size, sizeof *adj);
        moves = zeroed(size, sizeof *moves);
        moves_end = zeroed(size, sizeof *moves_end);
        open = zeroed(size, sizeof *open);
        open_end = zeroed(size, sizeof *open_end);
        pending = zeroed(size, sizeof *pending);
        joined = zeroed(size, sizeof *joined);
        cost = zeroed(size, sizeof *cost);
        around = zeroed(size, sizeof *around);
        stack = zeroed(size, sizeof *stack);
        stamp = zeroed(size, sizeof *stamp);
        spill_slot = zeroed(size, sizeof *spill_slot);
        temps = zeroed(size, 1);
        memcpy(temps, fn->var, size - 1);
        pairs_cap = 4096;
        pairs = zeroed((size_t)pairs_cap, sizeof *pairs);
        npairs = 0;
        nlinks = nmoves = nstack = ntodo = nfreeze = nwork_move = 0;
        stamp_now = 0;
        for (v = 1; v < NHARD; v++)
            degree[v] = FOREVER;
        build_graph();
        if (npairs < MAX_EDGES) {
            simplify_graph();
            spilled = assign_colors();
        }
        if (npairs >= MAX_EDGES) {
            /* edges are missing, perhaps only since registers were joined */
            spilled = 1;
            round = 100;              /* give up */
        }
        memcpy(fn->var, temps, size - 1);
        for (v = NHARD; v < nregs_ && spilled; v++)
            if (where[v] == AT_SPILLED && fn->var[v])
                round = 100;          /* no use trying again */
        if (spilled && round < 100)
            save_instead();
        for (k = 0; k < fn->nblocks && round < 100; k++)
            for (i = fn->block[k]->first; i; i = next) {
                next = i->next;
                if (spilled) {
                    rewrite(i);
                    continue;
                }
                n = add_uses(i, u, 0);
                for (j = 0; j < n; j++)
                    if (*u[j] >= NHARD && in_graph(*u[j]))
                        *u[j] = color[representative(*u[j])];
                if (i->dst >= NHARD && in_graph(i->dst))
                    i->dst = color[representative(i->dst)];
            }
        free(degree);
        free(alias);
        free(color);
        free(where);
        free(adj);
        free(moves);
        free(moves_end);
        free(open);
        free(open_end);
        free(pending);
        free(joined);
        free(cost);
        free(around);
        free(stack);
        free(stamp);
        free(spill_slot);
        free(temps);
        free(pairs);
    }
    free(save_slot);
    return !spilled;
}

/* ---- output ---- */


static const int saved[] = {RBX, RBP, R12, R13, R14, R15};
static const int dwarf[] = {3, 6, 12, 13, 14, 15};    /* their numbers */
static long frame, args_at;
static int return_label;
static int has_frame;         /* here: it is made where it is first needed */

static int literal(const void *bytes, int size)
{
    Literal *l;

    for (l = literals; l; l = l->next)
        if (l->size == size && memcmp(l->bytes, bytes, (size_t)size) == 0)
            return l->label;
    l = xalloc(sizeof *l);
    memcpy(l->bytes, bytes, (size_t)size);
    l->size = size;
    l->label = new_label();
    l->next = literals;
    literals = l;
    return l->label;
}

static int float_literal(int ty, long double v)
{
    float f;
    double d;
    char b[16];

    if (ty == F32) {
        f = (float)v;
        return literal(&f, 4);
    }
    if (ty == F64) {
        d = (double)v;
        return literal(&d, 8);
    }
    memset(b, 0, sizeof b);
    memcpy(b, &v, 10);
    return literal(b, 16);
}

void generate_literals(void)
{
    Literal *l, *list, *next;
    int k;

    list = NULL;
    for (l = literals; l; l = next) {
        next = l->next;
        l->next = list;
        list = l;
    }
    literals = NULL;
    if (list)
        emit("\t.section .rodata\n");
    for (l = list; l; l = l->next) {
        emit("\t.align %d\n.L%d:\t.byte ", l->size, l->label);
        for (k = 0; k < l->size; k++)
            emit(k ? ",%d" : "%d", l->bytes[k]);
        emit("\n");
    }
}

static void reg(int r, int size)
{
    if (r >= XMM0)
        emit("%%xmm%d", r - XMM0);
    else
        emit("%s", reg_names[size == 1 ? 0 : size == 2 ? 1 : size == 4 ? 2 : 3]
             [r]);
}

static int type_bytes(int ty)
{
    return ty == I32 || ty == F32 ? 4 : 8;
}

static void memory(const Ins *i, int ty)
{
    long off;

    switch (i->mk) {
    case MK_SYM:
        mention(i->sym);
        emit(i->sym->is_tls ? "%%fs:%s@tpoff" : "%s", i->sym->label);
        if (i->disp)
            emit("%+ld", i->disp);
        if (!i->base && !i->index) {
            if (!i->sym->is_tls)
                emit("(%%rip)");
            return;
        }
        emit("(%s", i->base ? reg_names[3][i->base] : "");
        if (i->index)
            emit(",%s,%d", reg_names[3][i->index], i->scale);
        emit(")");
        return;
    case MK_CONST:
        emit(".L%d(%%rip)", float_literal(ty, i->fnum));
        return;
    case MK_TABLE:
        emit(".L%d(%%rip)", (int)i->imm);
        return;
    case MK_SLOT: off = i->disp + fn->slot[i->slot].offset; break;
    case MK_ARG: off = i->disp + args_at; break;
    default: off = i->disp;
    }
    if (off)
        emit("%ld", off);
    emit("(%s", i->mk != MK_REG ? "%rsp"
         : i->base ? reg_names[3][i->base] : "");
    if (i->index) {
        emit(",%s", reg_names[3][i->index]);
        if (i->scale > 1)
            emit(",%d", i->scale);
    }
    emit(")");
}

/* the operand b, with the size of type ty */
static void source(const Ins *i, int ty)
{
    if (i->bimm)
        emit("$%ld", i->imm);
    else if (i->bmem == 1)
        memory(i, ty);
    else
        reg(i->b, type_bytes(ty));
}

static void target(const Ins *i)
{
    if (i->bmem == 2)
        memory(i, i->ty);
    else
        reg(i->dst, type_bytes(i->ty));
    emit("\n");
}

static long x87_offset(int v)
{
    int s;

    s = x87_slot_of(v);
    return fn->slot[s].offset;
}

static void use_x87_slot(int v)
{
    int s;

    s = x87_slot_of(v);               /* may move the table */
    fn->slot[s].used = 1;
}

static const char *suffix(int ty)
{
    static const char *const s[] = {"l", "q", "ss", "sd", "t", ""};

    return s[ty];
}

/* %rax by the operand, signed.  The smallest number by -1 wraps, as the
 * language says of all its integers: idiv would trap. */
static void divide(const Ins *i)
{
    int by, done;

    by = new_label();
    done = new_label();
    emit("\tcmp%s $-1, ", suffix(i->ty));
    source(i, i->ty);
    emit("\n");
    emit_line("jne .L%d", by);
    emit_line(i->ty == I64 ? "negq %%rax" : "negl %%eax");
    emit_line("xorl %%edx, %%edx");
    emit_line("jmp .L%d", done);
    emit_label(by);
    emit_line(i->ty == I64 ? "cqto" : "cltd");
    emit("\tidiv%s ", suffix(i->ty));
    source(i, i->ty);
    emit("\n");
    emit_label(done);
}

/* name source, target */
static void operation(const char *name, const Ins *i)
{
    emit("\t%s%s ", name, suffix(i->ty));
    source(i, i->ty);
    emit(", ");
    target(i);
}

/* Evaluate a long double onto the x87 stack. */
static void x87(const Ins *i);

static void x87_push(const Ins *child, int v)
{
    if (child)
        x87(child);
    else
        emit("\tfldt %ld(%%rsp)\n", x87_offset(v));
}

static void x87_const(long double v)
{
    double d;
    float f;
    const char *op;

    op = NULL;
    if (v == 1.0L)
        op = "fld1";
    else if (v == 0.0L && 1.0L / v > 0.0L)
        op = "fldz";
    if (op) {
        emit_line("%s", op);
        return;
    }
    f = 0.0F;
    if (v < 1e30L && v > -1e30L && (v > 1e-30L || v < -1e-30L))
        f = (float)v;
    if (f == v && f != 0.0F) {        /* not -0.0L */
        emit("\tflds .L%d(%%rip)\n", literal(&f, 4));
        return;
    }
    d = 0.0;
    if (v < 1e300L && v > -1e300L && (v > 1e-300L || v < -1e-300L))
        d = (double)v;
    if (d == v && d != 0.0)
        emit("\tfldl .L%d(%%rip)\n", literal(&d, 8));
    else
        emit("\tfldt .L%d(%%rip)\n", float_literal(F80, v));
}

static void x87(const Ins *i)
{
    static const char *const from_reg[] = {
        "movl", "movq", "movss", "movsd"
    };
    static const char *const push[] = {"fildl", "fildq", "flds", "fldl"};

    switch (i->op) {
    case O_FCONST:
        x87_const(i->fnum);
        return;
    case O_LOAD:
        emit("\tfldt ");
        memory(i, F80);
        emit("\n");
        return;
    case O_I2F:
    case O_F2F:
        if (i->bmem) {
            emit("\t%s ", push[i->cc]);
            memory(i, i->cc);
            emit("\n");
        } else {
            /* by way of memory, and not below the stack pointer, where
             * an interrupt of a freestanding program may write */
            emit_line("leaq -16(%%rsp), %%rsp");
            emit("\t%s ", from_reg[i->cc]);
            reg(i->b, type_bytes(i->cc));
            emit(", (%%rsp)\n\t%s (%%rsp)\n", push[i->cc]);
            emit_line("leaq 16(%%rsp), %%rsp");
        }
        return;
    }
    x87_push(i->xa, i->a);
    if (i->op == O_FNEG) {
        emit_line("fchs");
        return;
    }
    if (i->op == O_COPY)
        return;
    x87_push(i->xb, i->b);
    emit_line(i->op == O_FADD ? "faddp" : i->op == O_FSUB ? "fsubrp"
              : i->op == O_FMUL ? "fmulp" : "fdivrp");
}

static void x87_to_int(const Ins *i)
{
    const char *r;

    x87_push(i->xa, i->a);
    r = reg_names[3][i->dst];
    emit_line("leaq -16(%%rsp), %%rsp");
    emit_line("fnstcw 14(%%rsp)");
    emit_line("movzwl 14(%%rsp), %s", reg_names[2][i->dst]);
    emit_line("orl $0xc00, %s", reg_names[2][i->dst]);
    emit_line("movw %s, 12(%%rsp)", reg_names[1][i->dst]);
    emit_line("fldcw 12(%%rsp)");
    emit_line("fistpq (%%rsp)");
    emit_line("fldcw 14(%%rsp)");
    emit_line("movq (%%rsp), %s", r);
    emit_line("leaq 16(%%rsp), %%rsp");
}

static void load_ins(const Ins *i)
{
    const char *op;
    int size;

    size = 4;
    switch (i->mt) {
    case T_SCHAR: op = "movsbl"; break;
    case T_UCHAR: op = "movzbl"; break;
    case T_SHORT: op = "movswl"; break;
    case T_USHORT: op = "movzwl"; break;
    case T_INT:
        op = "movl";
        if (i->ty == I64) {
            op = "movslq";
            size = 8;
        }
        break;
    case T_UINT: op = "movl"; break;
    case T_FLOAT: op = "movss"; break;
    case T_DOUBLE: op = "movsd"; break;
    case M_16: op = "movups"; break;
    default:
        op = "movq";
        size = 8;
    }
    emit("\t%s ", op);
    memory(i, i->ty);
    emit(", ");
    reg(i->dst, size);
    emit("\n");
}

static void store_ins(const Ins *i)
{
    const char *op;
    int size;
    long v;

    size = mem_size(i->mt);
    if (i->ty == F80) {
        x87_push(i->xa, i->a);
        emit("\tfstpt ");
        memory(i, F80);
        emit("\n");
        return;
    }
    switch (i->mt) {
    case T_FLOAT: op = "movss"; break;
    case T_DOUBLE: op = "movsd"; break;
    case M_16: op = "movups"; break;
    default:
        op = size == 1 ? "movb" : size == 2 ? "movw" : size == 4 ? "movl"
            : "movq";
    }
    emit("\t%s ", op);
    if (i->bimm) {
        v = i->imm;
        if (size == 1)
            v &= 255;
        else if (size == 2)
            v &= 65535;
        emit("$%ld", v);
    } else {
        reg(i->b, size);
    }
    emit(", ");
    memory(i, i->ty);
    emit("\n");
}

static void constant_ins(const Ins *i)
{
    long v;

    v = i->ty == I32 ? i->imm & 0xffffffffL : i->imm;
    if (v == 0)
        emit("\txorl %s, %s\n", reg_names[2][i->dst], reg_names[2][i->dst]);
    else if (v > 0 && v <= 0xffffffffL)
        emit("\tmovl $%ld, %s\n", v, reg_names[2][i->dst]);
    else if (fits32(v))
        emit("\tmovq $%ld, %s\n", v, reg_names[3][i->dst]);
    else
        emit("\tmovabsq $%ld, %s\n", v, reg_names[3][i->dst]);
}

/* copy d <- a followed by d += b makes a lea */
static int makes_lea(const Ins *i)
{
    const Ins *n;

    n = i->next;
    return i->op == O_COPY && i->a != i->dst && i->ty < F32
        && n && n->op == O_ADD && n->ty == i->ty && !n->bmem
        && n->dst == i->dst && (n->bimm || n->b != i->dst);
}

/* i compares a register with 0.  Has the instruction before it computed what
 * is there?  Then the flags say it already: all of them after `and`, `or` and
 * `xor`, which leave no carry and no overflow, as `test` does; and whether it
 * is 0 after `add` and `sub`. */
static int flags_are_set(const Ins *i)
{
    const Ins *p;

    for (p = i->prev; p && p->op == O_COPY && p->a == p->dst; p = p->prev)
        ;                             /* nothing is written for these */
    if (!p || p->ty != i->ty || p->dst != i->a || p->bmem == 2)
        return 0;
    switch (p->op) {
    case O_AND: case O_OR: case O_XOR:
        return 1;
    case O_ADD: case O_SUB:
        return (i->cc == CC_EQ || i->cc == CC_NE)
            && !(p->prev && makes_lea(p->prev));       /* no flags */
    }
    return 0;
}

/* Compare.  Floating operands are swapped, b with a, because then "above"
 * means a < b and is false for unordered ones. */
static void print_compare(const Ins *i)
{
    if (i->ty == F80) {
        x87_push(i->xa, i->a);
        x87_push(i->xb, i->b);
        emit_line("fucomip %%st(1), %%st");
        emit_line("fstp %%st(0)");
        return;
    }
    if (i->ty >= F32) {
        emit("\tucomi%s ", suffix(i->ty));
        source(i, i->ty);
        emit(", ");
        reg(i->a, 8);
        emit("\n");
        return;
    }
    if (i->bimm && i->imm == 0 && !i->bmem && !i->mark) {
        if (flags_are_set(i))
            return;
        emit("\ttest%s ", suffix(i->ty));
        reg(i->a, type_bytes(i->ty));
        emit(", ");
        reg(i->a, type_bytes(i->ty));
        emit("\n");
        return;
    }
    if (i->mark && i->bmem == 1) {    /* test has it the other way */
        emit("\ttest%s ", suffix(i->ty));
        reg(i->a, type_bytes(i->ty));
        emit(", ");
        memory(i, i->ty);
        emit("\n");
        return;
    }
    if (i->mt == T_UCHAR) {           /* see compare_operands() */
        emit("\tcmpb ");
        if (i->bimm)
            emit("$%ld", i->imm);
        else if (i->bmem == 1)
            memory(i, i->ty);
        else
            reg(i->b, 1);
        emit(", ");
        if (i->bmem == 2)
            memory(i, i->ty);
        else
            reg(i->a, 1);
        emit("\n");
        return;
    }
    emit("\t%s%s ", i->mark ? "test" : "cmp", suffix(i->ty));
    source(i, i->ty);
    emit(", ");
    if (i->bmem == 2)
        memory(i, i->ty);
    else
        reg(i->a, type_bytes(i->ty));
    emit("\n");
}

static const char *cc_name(int cc)
{
    static const char *const s[] = {
        "e", "ne", "l", "ge", "le", "g", "b", "ae", "be", "a"
    };

    return s[cc];
}

static void set_ins(const Ins *i)
{
    int l;

    print_compare(i);
    if (i->ty >= F32 && (i->cc == CC_EQ || i->cc == CC_NE)) {
        l = new_label();              /* moves leave the flags alone */
        emit_line("movl $%d, %s", i->cc == CC_NE, reg_names[2][i->dst]);
        emit_line("jne .L%d", l);
        emit_line("jp .L%d", l);
        emit_line("movl $%d, %s", i->cc == CC_EQ, reg_names[2][i->dst]);
        emit_label(l);
        return;
    }
    emit_line("set%s %s", i->ty < F32 ? cc_name(i->cc)
              : i->cc == CC_LT ? "a" : "ae", reg_names[0][i->dst]);
    emit_line("movzbl %s, %s", reg_names[0][i->dst], reg_names[2][i->dst]);
}

static void repmovs_ins(const Ins *i)
{
    emit_line("movl $%ld, %%ecx", i->imm / 8);
    emit_line("rep movsq");
    if (i->imm % 8) {
        emit_line("movl $%ld, %%ecx", i->imm % 8);
        emit_line("rep movsb");
    }
}

static void vasave_ins(const Ins *i)
{
    static const int regs[] = {RDI, RSI, RDX, RCX, R8, R9};
    long at;
    int k, l;

    at = fn->slot[i->slot].offset;
    for (k = 0; k < 6; k++)
        emit_line("movq %s, %ld(%%rsp)", reg_names[3][regs[k]], at + k * 8);
    l = new_label();
    emit_line("testb %%al, %%al");
    emit_line("je .L%d", l);
    for (k = 0; k < 8; k++)
        emit_line("movups %%xmm%d, %ld(%%rsp)", k, at + 48 + k * 16);
    emit_label(l);
}

static void leave_function(const char *used)
{
    int k;
    long top;

    debug_frame(FRAME_KEEP, 0, -1);
    top = args_at;
    if (frame) {
        emit_line("addq $%ld, %%rsp", frame);
        debug_frame(top -= frame, 0, -1);
    }
    for (k = 5; k >= 0; k--)
        if (used[saved[k]]) {
            emit_line("popq %s", reg_names[3][saved[k]]);
            debug_frame(top -= 8, 0, -1);
        }
    emit_line("ret");
    debug_frame(FRAME_BACK, 0, -1);
}

/* Where a jump to b really leads: past blocks that do nothing. */
static Block *destination(Block *b)
{
    int n;
    Ins *i;

    for (n = 0; n < 100; n++) {
        for (i = b->first; i->op == O_COPY && i->dst == i->a && i->ty != F80;
             i = i->next)
            ;
        if (i->op != O_JMP)
            break;
        b = i->t;
    }
    return b;
}

static int three_operand_add(const Ins *i)
{
    const Ins *n;

    if (!makes_lea(i))
        return 0;
    n = i->next;
    emit("\tlea%s ", suffix(i->ty));
    if (n->bimm)
        emit("%ld(%s), ", n->imm, reg_names[3][i->a]);
    else
        emit("(%s,%s), ", reg_names[3][i->a], reg_names[3][n->b]);
    target(i);
    return 1;
}

static void branch_ins(const Ins *i, const Block *next, const int *label)
{
    Block *t, *f;

    t = i->t;
    f = i->f;
    print_compare(i);
    if (i->ty >= F32 && (i->cc == CC_EQ || i->cc == CC_NE)) {
        if (i->cc == CC_NE) {
            emit_line("jne .L%d", label[t->id]);
            emit_line("jp .L%d", label[t->id]);
        } else {
            emit_line("jne .L%d", label[f->id]);
            emit_line("jp .L%d", label[f->id]);
            f = t;
        }
        if (f != next)
            emit_line("jmp .L%d", label[f->id]);
        return;
    }
    /* if both are elsewhere, the first jump is for the usual way */
    if (t == next || (f != next && f->runs > t->runs)) {
        if (i->ty >= F32)
            emit_line("j%s .L%d", i->cc == CC_LT ? "be" : "b",
                      label[f->id]);
        else
            emit_line("j%s .L%d", cc_name(invert_cc(i->cc)),
                      label[f->id]);
        if (t != next)
            emit_line("jmp .L%d", label[t->id]);
        return;
    }
    if (i->ty >= F32)
        emit_line("j%s .L%d", i->cc == CC_LT ? "a" : "ae", label[t->id]);
    else
        emit_line("j%s .L%d", cc_name(i->cc), label[t->id]);
    if (f != next)
        emit_line("jmp .L%d", label[f->id]);
}

static void print_ins(Ins *i, const char *used, const Block *next,
                      const int *label)
{
    static const char *const float_ops[] = {"add", "sub", "mul", "div"};
    const Packed *p;
    unsigned long mask[2];
    unsigned m4[4];
    const char *op;
    int k;

    if (i->ty == F80 && i->op >= O_COPY && i->op <= O_F2F
        && i->op != O_F2I) {          /* a value */
        x87(i);
        emit("\tfstpt %ld(%%rsp)\n", x87_offset(i->dst));
        return;
    }
    op = NULL;
    switch (i->op) {
    case O_ICONST:
        constant_ins(i);
        return;
    case O_FCONST:
        if (i->fnum == 0.0L && 1.0L / i->fnum > 0.0L)
            emit_line("xorps %%xmm%d, %%xmm%d", i->dst - XMM0,
                      i->dst - XMM0);
        else
            emit("\tmov%s .L%d(%%rip), %%xmm%d\n", suffix(i->ty),
                 float_literal(i->ty, i->fnum), i->dst - XMM0);
        return;
    case O_COPY:
        if (i->a != i->dst) {
            emit(i->ty >= F32 ? "\tmovaps " : "\tmov%s ", suffix(i->ty));
            reg(i->a, type_bytes(i->ty));
            emit(", ");
            target(i);
        }
        return;
    case O_LEA:
        if (i->mk == MK_REG && !i->index && !i->disp) {
            emit("\tmov%s ", suffix(i->ty));
            reg(i->base, type_bytes(i->ty));
        } else if (i->mk == MK_SYM && i->sym->is_tls) {
            mention(i->sym);          /* %fs:0 has the address of that */
            emit_line("movq %%fs:0, %s", reg_names[3][i->dst]);
            emit("\tleaq %s@tpoff%+ld(%s)", i->sym->label, i->disp,
                 reg_names[3][i->dst]);
        } else {
            emit("\tlea%s ", suffix(i->ty));
            memory(i, i->ty);
        }
        emit(", ");
        target(i);
        return;
    case O_LOAD:
        load_ins(i);
        return;
    case O_STORE:
        store_ins(i);
        return;
    case O_ADD: op = "add"; break;
    case O_SUB: op = "sub"; break;
    case O_AND: op = "and"; break;
    case O_OR: op = "or"; break;
    case O_XOR: op = "xor"; break;
    case O_MUL: op = "imul"; break;
    case O_SHL: op = "shl"; break;
    case O_SHR: op = "shr"; break;
    case O_SAR: op = "sar"; break;
    case O_MULI:
        emit("\timul%s $%ld, ", suffix(i->ty), i->imm);
        source(i, i->ty);
        emit(", ");
        target(i);
        return;
    case O_NEG:
    case O_NOT:
        emit("\t%s%s ", i->op == O_NEG ? "neg" : "not", suffix(i->ty));
        target(i);
        return;
    case O_SEXT8:
    case O_ZEXT8:
        emit_line("mov%sbl %s, %s", i->op == O_SEXT8 ? "s" : "z",
                  reg_names[0][i->a], reg_names[2][i->dst]);
        return;
    case O_SEXT16:
    case O_ZEXT16:
        emit_line("mov%swl %s, %s", i->op == O_SEXT16 ? "s" : "z",
                  reg_names[1][i->a], reg_names[2][i->dst]);
        return;
    case O_SEXT32:
        if (i->a == RAX && i->dst == RAX)
            emit_line("cltq");
        else
            emit_line("movslq %s, %s", reg_names[2][i->a],
                      reg_names[3][i->dst]);
        return;
    case O_ZEXT32:
        if (i->mark && i->a == i->dst)
            return;
        emit_line("movl %s, %s", reg_names[2][i->a], reg_names[2][i->dst]);
        return;
    case O_BITS:
        if (i->ty == I64)
            emit_line("movq %%xmm%d, %s", i->a - XMM0, reg_names[3][i->dst]);
        else
            emit_line("movq %s, %%xmm%d", reg_names[3][i->a], i->dst - XMM0);
        return;
    case O_SQRT:
        emit_line("sqrts%s %%xmm%d, %%xmm%d", i->ty == F32 ? "s" : "d",
                  i->a - XMM0, i->dst - XMM0);
        return;
    case O_PACKED:
        p = packed_op(i->imm);
        emit("\t%s ", p->name);
        if (p->form == PK_SELF || (p->form & PK_IMM))
            emit("$%ld, ", i->imm >> 8);
        if ((p->form & ~PK_IMM) == PK_TWO)
            reg(i->b, 8);
        else if (p->form != PK_SELF)
            reg(i->a, type_bytes(i->cc));
        if (p->form != PK_SELF)
            emit(", ");
        target(i);
        return;
    case O_FADD:
    case O_FSUB:
    case O_FMUL:
    case O_FDIV:
        op = float_ops[i->op - O_FADD];
        break;
    case O_FNEG:
        if (i->ty == F32) {
            for (k = 0; k < 4; k++)
                m4[k] = 0x80000000U;
            k = literal(m4, 16);
        } else {
            mask[0] = mask[1] = 1UL << 63;
            k = literal(mask, 16);
        }
        emit_line("xorps .L%d(%%rip), %%xmm%d", k, i->dst - XMM0);
        return;
    case O_I2F:
        emit("\txorps %%xmm%d, %%xmm%d\n", i->dst - XMM0, i->dst - XMM0);
        emit("\tcvtsi2%s%s ", suffix(i->ty), suffix(i->cc));
        source(i, i->cc);
        emit(", ");
        target(i);
        return;
    case O_F2I:
        if (i->cc == F80) {
            x87_to_int(i);
            return;
        }
        emit("\tcvtt%s2siq ", suffix(i->cc));
        source(i, i->cc);
        emit(", %s\n", reg_names[3][i->dst]);
        return;
    case O_F2F:
        if (i->cc == F80) {
            x87_push(i->xa, i->a);
            emit_line("leaq -16(%%rsp), %%rsp");
            emit_line("fstp%s (%%rsp)", i->ty == F32 ? "s" : "l");
            emit("\tmov%s (%%rsp), ", suffix(i->ty));
            target(i);        /* a register */
            emit_line("leaq 16(%%rsp), %%rsp");
            return;
        }
        emit("\tcvt%s2%s ", suffix(i->cc), suffix(i->ty));
        source(i, i->cc);
        emit(", ");
        target(i);
        return;
    case O_FCMP:
        op = i->cc == CC_EQ ? "cmpeq" : "cmpneq";
        break;
    case O_MOVMASK:
        emit_line("movd %%xmm%d, %s", i->a - XMM0, reg_names[2][i->dst]);
        return;
    case O_SET:
        set_ins(i);
        return;
    case O_CMP:
        print_compare(i);
        return;
    case O_CMOV:
        emit("\tcmov%s%s ", cc_name(i->cc), suffix(i->ty));
        source(i, i->ty);
        emit(", ");
        target(i);
        return;
    case O_DIVX:
        divide(i);
        return;
    case O_MULHSX:
        emit("\timul%s ", suffix(i->ty));
        source(i, i->ty);
        emit("\n");
        return;
    case O_UDIVX:
    case O_MULHUX:
        if (i->op == O_UDIVX)
            emit_line("xorl %%edx, %%edx");
        emit("\t%s%s ", i->op == O_UDIVX ? "div" : "mul", suffix(i->ty));
        source(i, i->ty);
        emit("\n");
        return;
    case O_REPMOVS:
        repmovs_ins(i);
        return;
    case O_VASAVE:
        vasave_ins(i);
        return;
    case O_ASM:
        emit_asm(i->call->text);
        return;
    case O_CALL:
        if (i->call->fn) {
            mention(i->call->fn);
            emit_line("call %s", i->call->fn->label);
        } else {
            emit_line("call *%s", reg_names[3][i->a]);
        }
        if (i->dst)
            emit_line("fstpt %ld(%%rsp)",
                      x87_offset(i->dst));
        else if (i->call->f80)
            emit_line("fstp %%st(0)");
        return;
    case O_JMP:
        if (i->t != next)
            emit_line("jmp .L%d", label[i->t->id]);
        return;
    case O_CBR:
        branch_ins(i, next, label);
        return;
    case O_JTAB:
        emit_line("jmp *(%s,%s,8)", reg_names[3][i->b], reg_names[3][i->a]);
        return;
    case O_RET:
        if (i->ty == F80 && (i->xa || i->a))
            x87_push(i->xa, i->a);
        if (!has_frame)
            emit_line("ret");
        else if (!return_label)
            leave_function(used);
        else if (i->block->cold || (next && !next->cold))
            emit_line("jmp .L%d", return_label);
        return;
    }
    if (i->op >= O_SHL && i->op <= O_SAR && !i->bimm) {
        emit("\t%s%s %%cl, ", op, suffix(i->ty));
        target(i);
        return;
    }
    if (i->op == O_ADD && i->bimm && (i->imm == 1 || i->imm == -1)) {
        emit("\t%s%s $1, ", i->imm == 1 ? "add" : "sub", suffix(i->ty));
        target(i);
        return;
    }
    operation(op, i);
}

static void note_registers(const Ins *i, char *used, int *calls, int *nret)
{
    int k, regs[NHARD];

    if (i->dst > 0 && i->dst < NHARD)
        used[i->dst] = 1;
    if (i->op == O_CALL || i->op == O_ASM)
        *calls = 1;
    if (i->op == O_ASM)
        for (k = asm_changes(i->call->text, regs) - 1; k >= 0; k--)
            used[regs[k]] = 1;
    if (i->op == O_RET)
        ++*nret;
    if (i->mk == MK_SLOT)
        fn->slot[i->slot].used = 1;
    for (k = 0; k < 2; k++)
        if (k ? i->xb != NULL : i->xa != NULL)
            note_registers(k ? i->xb : i->xa, used, calls, nret);
}

static void note_x87_slots(const Ins *i)
{
    if (i->dst >= NHARD)
        use_x87_slot(i->dst);
    if (i->a >= NHARD)
        use_x87_slot(i->a);
    if (i->b >= NHARD)
        use_x87_slot(i->b);
    if (i->xa)
        note_x87_slots(i->xa);
    if (i->xb)
        note_x87_slots(i->xb);
}

/* Does i only put a register or a constant into a register? */
static int is_plain(const Ins *i)
{
    if (i->ty == F80 || i->bmem || i->mk || i->xa || i->xb || !i->dst)
        return 0;
    return (i->op == O_COPY && i->a) || i->op == O_ICONST
        || i->op == O_FCONST;
}

/* Variables that are the same value got one register, so what gave each of
 * them the value now does so twice.  In a row of copies, the second of two
 * that are equal goes, if nothing between them writes what they read or
 * write. */
static void drop_repeated(Block *b)
{
    Ins *i, *j, *next;

    for (i = b->first; i; i = next) {
        next = i->next;
        if (!is_plain(i))
            continue;
        for (j = i->prev; j && is_plain(j); j = j->prev) {
            if (j->op == i->op && j->ty == i->ty && j->dst == i->dst
                && (i->op == O_COPY ? j->a == i->a : same_constant(i, j))) {
                remove_ins(i);
                break;
            }
            if (j->dst == i->dst || (i->op == O_COPY && j->dst == i->a))
                break;
        }
    }
}

/* Does a loop begin with block k of n, as they are printed, that has no other
 * loop in it, and is it run often? */
static int is_inner_loop(Block **list, int k, int n)
{
    int depth;

    depth = list[k]->depth;
    if (depth <= list[k - 1]->depth || list[k]->cold)
        return 0;
    do
        k++;
    while (k < n && list[k]->depth == depth);
    return k == n || list[k]->depth < depth;
}

/* The blocks from k up to end are an inner loop.  Where does the part begin
 * in which all ways through it meet, and that goes on to the head?  Returns 0
 * if there is none, or if it is only what follows an `if` without an `else`:
 * as likely as not, that jumps as often either way. */
static int meeting_part(Block **list, int k, int end)
{
    const Ins *i;
    int m, j, n;

    n = 0;
    i = list[end - 1]->last;
    if (i->op == O_JTAB || (i->t != list[k] && i->f != list[k]))
        return 0;
    for (m = end - 1; m > k; m--) {
        n = 0;
        for (j = 0; j < list[m]->npred; j++)
            n += !list[m]->pred[j]->cold;
        if (n > 1)
            break;
        if (n < 1 || list[m]->pred[0] != list[m - 1])
            return 0;
    }
    if (m == k)
        return 0;
    for (j = 0; n == 2 && j < list[m]->npred; j++)
        if (list[m]->pred[j] != list[m - 1] && !list[m]->pred[j]->cold
            && dominates(list[m]->pred[j], list[m - 1]))
            return 0;
    return m;
}

/* Put that part of each inner loop before the head, which it then runs into.
 * A round that only comes to it by a jump, as after `continue`, has one jump
 * instead of two; the others have as many as before.  In a loop around
 * another one that gains nothing, as was measured. */
static void turn_loops(Block **list, int n)
{
    Block *b;
    int k, end, m, j;

    for (k = 1; k < n; k = end) {
        end = k + 1;
        if (!is_inner_loop(list, k, n))
            continue;
        while (end < n && list[end]->depth == list[k]->depth
               && !list[end]->cold)
            end++;
        m = meeting_part(list, k, end);
        for (; m && m < end; m++) {
            b = list[m];
            for (j = m; j > k; j--)
                list[j] = list[j - 1];
            list[k++] = b;
        }
    }
}

/* The blocks that rarely run go to the end, out of the way of the others. */
static void cold_last(void)
{
    Block **list;
    int k, n, cold;

    list = ir_alloc((size_t)fn->nblocks * sizeof *list);
    n = 0;
    for (cold = 0; cold < 2; cold++)
        for (k = 0; k < fn->nblocks; k++)
            if (cold == (fn->block[k]->cold && k > 0))
                list[n++] = fn->block[k];
    turn_loops(list, n);
    fn->entry->cold = 0;
    for (k = 0; k < n; k++) {
        fn->block[k] = list[k];
        list[k]->id = k;
    }
}

/* Does i need the function's frame, or a register that must be saved? */
static int needs_frame(const Ins *i)
{
    int k;

    if (i->op == O_CALL || i->op == O_ASM || i->op == O_VASAVE || i->ty == F80
        || i->mk == MK_SLOT || i->mk == MK_ARG || i->mk == MK_OUT)
        return 1;
    for (k = 0; k < 6; k++)
        if (i->dst == saved[k])
            return 1;
    return (i->xa && needs_frame(i->xa)) || (i->xb && needs_frame(i->xb));
}

/* How the blocks of a function are with its frame. */
enum {
    PART_NONE,                /* they have none */
    PART_FRAME,               /* it is made before */
    PART_BEGIN,               /* it is made here */
    PART_FAILS,               /* it only calls, and does not come back */
    PART_FAILS_FIRST          /* and begins here */
};

/* Can the part that begins with s do without the frame, though not without
 * a call?  It must not return then, or use what the frame has. */
static int only_fails(const Block *s, const char *part)
{
    const Block *t;
    const Ins *i;

    if (part[s->id])
        return 0;
    for (i = s->first; i; i = i->next)
        if (i->op == O_RET || (i->op != O_CALL && needs_frame(i))
            || (i->op == O_CALL && i->ty == F80))
            return 0;
    for (t = s->kid; t; t = t->sibling)
        if (!only_fails(t, part))
            return 0;
    return 1;
}

static void set_part(const Block *s, char *part, int what)
{
    const Block *t;

    part[s->id] = (char)what;
    for (t = s->kid; t; t = t->sibling)
        set_part(t, part, what);
}

/* Find the parts that need the frame: what the function does otherwise has
 * one, and each block that fails begins its own. */
static char *find_parts(void)
{
    char *part, *needs, *often;
    Block *s;
    Ins *i;
    int k, any;

    part = ir_alloc((size_t)fn->nblocks + 1);
    needs = ir_alloc((size_t)fn->nblocks + 1);
    often = ir_alloc((size_t)fn->nblocks + 1);
    any = 0;
    for (k = 0; k < fn->nblocks; k++) {
        for (i = fn->block[k]->first; i && !needs[k]; i = i->next)
            needs[k] = (char)needs_frame(i);
        if (needs[k] && !fn->block[k]->cold) {
            often[k] = 1;
            any = 1;
        }
    }
    if (any) {
        s = part_with(often);
        set_part(s, part, PART_FRAME);
        part[s->id] = PART_BEGIN;
    }
    for (k = 0; k < fn->nblocks; k++) {
        if (!needs[k] || part[k])
            continue;
        s = part_of(fn->block[k]);
        if (s->cold && only_fails(s, part)) {
            set_part(s, part, PART_FAILS);
            part[s->id] = PART_FAILS_FIRST;
        } else {
            set_part(s, part, PART_FRAME);
            part[s->id] = PART_BEGIN;
        }
    }
    return part;
}

/* The same for the debugger, where blocks of different kinds meet. */
static void debug_part(int part, int before, const char *used)
{
    long top;
    int k;

    if (part >= PART_FAILS) {
        debug_frame(16L, 0, -1);
        return;
    }
    if (before >= PART_FAILS)
        debug_frame(8L, 0, -1);
    top = 8;
    for (k = 0; k < 6; k++)
        if (used[saved[k]] && part == PART_NONE)
            debug_frame(8L, -1, dwarf[k]);
        else if (used[saved[k]])
            debug_frame(top += 8, 0, dwarf[k]);
    if (part != PART_NONE)
        debug_frame(top + frame, 0, -1);
}

/* Save registers and make the frame. */
static void enter_frame(const char *used)
{
    long top;
    int k;

    top = 8;
    for (k = 0; k < 6; k++)
        if (used[saved[k]]) {
            emit_line("pushq %s", reg_names[3][saved[k]]);
            debug_frame(top += 8, 0, dwarf[k]);
        }
    if (frame) {
        make_frame(frame);
        debug_frame(top + frame, 0, -1);
    }
}

/* Tell the table of places how to leave a block of this kind. */
static void place_part(int part, const char *used, int pushes)
{
    if (part == PART_NONE)
        place_frame(0L, -1);
    else if (part >= PART_FAILS)
        place_frame(8L, -1);
    else
        place_frame(frame + pushes * 8L, used[RBP] ? used[RBX] : -1);
}

static void print_function(void)
{
    char used[NHARD];
    int *label, k, j, pushes, calls, nret, n, returned, differs;
    char *part;
    Block **list, *b;
    Ins *i;
    Slot *s;

    for (k = 0; k < fn->nblocks; k++)
        drop_repeated(fn->block[k]);
    /* jump past empty blocks and drop what cannot be reached any more */
    for (k = 0; k < fn->nblocks; k++) {
        i = fn->block[k]->last;
        if (i->t)
            i->t = destination(i->t);
        if (i->f)
            i->f = destination(i->f);
        if (i->op == O_CBR && i->t == i->f) {
            i = raw(O_JMP, 0, 0, 0, 0);
            i->t = fn->block[k]->last->t;
            remove_ins(fn->block[k]->last);
            append(fn->block[k], i);
        }
        for (j = 0; j < i->ntargets; j++)
            i->targets[j] = destination(i->targets[j]);
    }
    find_order();
    find_dominators();
    cold_last();
    part = find_parts();
    list = fn->block;
    n = fn->nblocks;

    memset(used, 0, sizeof used);
    calls = nret = 0;
    for (k = 1; k < fn->nslots; k++)
        fn->slot[k].used = 0;
    for (k = 0; k < n; k++)
        for (i = list[k]->first; i; i = i->next) {
            note_registers(i, used, &calls, part[k] ? &nret : &j);
            note_x87_slots(i);
        }
    frame = (fn->outgoing + 15) / 16 * 16;
    for (j = 16; j >= 8; j -= 8)
        for (k = 1; k < fn->nslots; k++) {
            s = &fn->slot[k];
            if (!s->used || s->align != j)
                continue;
            frame = (frame + j - 1) / j * j;
            s->offset = frame;
            frame += s->size;
        }
    pushes = 0;
    for (k = 0; k < 6; k++)
        pushes += used[saved[k]];
    if (frame || calls)
        while ((8 + pushes * 8 + frame) % 16)
            frame++;
    args_at = frame + pushes * 8 + 8;
    return_label = nret > 1 && pushes + (frame > 0) > 1 ? new_label() : 0;

    label = ir_alloc((size_t)(n + 1) * sizeof *label);
    for (k = 0; k < n; k++)
        label[k] = new_label();
    debug_function(fn->src, 0);
    debug_locals(fn->src->body);
    /* how fast a loop is depends on where it is, which should not change
     * with the code before the function (std is rather kept small) */
    k = 0;
    while (k < n && (list[k]->cold || !list[k]->depth))
        k++;
    function_header(fn->src->sym, k < n && !std_file ? 32 : 1);
    has_frame = part[0] != PART_NONE;
    place_part(part[0], used, pushes);
    debug_start(fn->src);
    returned = !return_label;
    for (k = 0; k < n; k++) {
        b = k + 1 < n ? list[k + 1] : NULL;
        if (list[k]->cold && !returned) {
            emit_label(return_label);
            leave_function(used);
            returned = 1;
        }
        if (k > 0 && !std_file && is_inner_loop(list, k, n))
            emit_line(".align 16");
        if (k > 0)
            emit_label(label[k]);
        differs = k > 0 && part[k] != part[k - 1]
            && !(part[k] == PART_FRAME && part[k - 1] == PART_BEGIN);
        if (part[k] == PART_BEGIN) {
            if (k > 0 && part[k - 1] != PART_NONE)
                debug_part(PART_NONE, part[k - 1], used);
            enter_frame(used);
        } else {
            if (part[k] == PART_FAILS_FIRST)
                emit_line("pushq %%rax");       /* calls want 16 bytes */
            if (differs)
                debug_part(part[k], part[k - 1], used);
        }
        has_frame = part[k] != PART_NONE;
        if (differs) {
            place_part(part[k], used, pushes);
            for (i = list[k]->first; i && !i->at; i = i->next)
                ;
            place_row(i ? i->at : fn->src->sym->tok);
        }
        for (i = list[k]->first; i; i = i->next) {
            if (three_operand_add(i)) {
                i = i->next;
                continue;
            }
            debug_line(i->at);
            print_ins(i, used, b, label);
        }
    }
    if (!returned) {
        emit_label(return_label);
        leave_function(used);
    }
    debug_code_end();
    function_end(fn->src->sym);
    for (k = 0; k < n; k++) {
        i = list[k]->last;
        if (i->op != O_JTAB)
            continue;
        function_section(fn->src->sym, 1);
        emit("\t.align 8\n.L%d:\n", (int)i->imm);
        for (j = 0; j < i->ntargets; j++)
            emit_line(".quad .L%d", label[i->targets[j]->id]);
        function_section(fn->src->sym, 0);
    }
}

int generate(void)
{
    select_code();
    remove_unused();
    find_runs();
    save_across_calls();
    if (!allocate())
        return 0;
    print_function();
    return 1;
}
