/* machine.c - what a program asks of the processor itself: asm statements,
 * and the atomic operations, which are asm statements that the compiler
 * writes. */
#include <stdio.h>
#include <string.h>
#include "cc.h"

/* The registers by number, as in ir.h, and by size: 1, 2, 4 and 8 bytes. */
const char *const reg_names[4][17] = {
    {"", "%al", "%cl", "%dl", "%bl", "%spl", "%bpl", "%sil", "%dil",
     "%r8b", "%r9b", "%r10b", "%r11b", "%r12b", "%r13b", "%r14b", "%r15b"},
    {"", "%ax", "%cx", "%dx", "%bx", "%sp", "%bp", "%si", "%di",
     "%r8w", "%r9w", "%r10w", "%r11w", "%r12w", "%r13w", "%r14w", "%r15w"},
    {"", "%eax", "%ecx", "%edx", "%ebx", "%esp", "%ebp", "%esi", "%edi",
     "%r8d", "%r9d", "%r10d", "%r11d", "%r12d", "%r13d", "%r14d", "%r15d"},
    {"", "%rax", "%rcx", "%rdx", "%rbx", "%rsp", "%rbp", "%rsi", "%rdi",
     "%r8", "%r9", "%r10", "%r11", "%r12", "%r13", "%r14", "%r15"}
};

enum { AX = 1, CX, DX, BX, SP, BP, SI, DI, X0 = 17, NREGS = 33 };

/* ---- asm statements ---- */

static int is_register(void)
{
    return tok->id == P_PERCENT && tok->next->kind == TK_IDENT;
}

/* %name at the current token; its size is 16 for an SSE register. */
static int register_name(int *size)
{
    Token *t;
    const char *s;
    int i, k;

    t = tok;
    s = t->next->name->s;
    tok = t->next->next;
    for (k = 0; k < 4; k++)
        for (i = 1; i < 17; i++)
            if (strcmp(reg_names[k][i] + 1, s) == 0) {
                if (i == SP || i == BP)
                    error_at(t, "the compiler needs '%%%s' itself", s);
                *size = 1 << k;
                return i;
            }
    for (i = 0; i < 16; i++) {
        char name[8];

        sprintf(name, "xmm%d", i);
        if (strcmp(name, s) == 0) {
            *size = 16;
            return X0 + i;
        }
    }
    error_at(t, "'%%%s' is not a register that asm can use", s);
    *size = 8;
    return AX;
}

Asm *new_asm(void)
{
    Asm *a;

    a = xalloc(sizeof *a);
    a->end = &a->line;
    return a;
}

void asm_line(Asm *a, const char *s, size_t n, Token *t)
{
    AsmLine *l;

    l = xalloc(sizeof *l);
    l->s = xalloc(n + 1);
    memcpy(l->s, s, n);
    l->tok = t;
    *a->end = l;
    a->end = &l->next;
}

/* The instructions in a string literal, which may have several lines. */
static void asm_text(Asm *a, Token *t)
{
    Buf b;
    const char *s;
    unsigned long part[4];
    int k, n;

    memset(&b, 0, sizeof b);
    s = t->name->s;
    if (*s++ != '"')
        fatal_at(t, "expected instructions in a string");
    while (*s && *s != '"') {
        n = char_escape(&s, t, 0, part);
        if (part[0] == '\n') {
            asm_line(a, b.p, b.len, t);
            b.len = 0;
        } else if (part[0] == 0) {
            fatal_at(t, "a zero byte in instructions");
        } else {
            for (k = 0; k < n; k++)
                buf_putc(&b, (int)part[k]);
        }
    }
    if (b.len)
        asm_line(a, b.p, b.len, t);
}

static int is_named(const int *list, int n, int reg)
{
    while (n > 0)
        if (list[--n] == reg)
            return 1;
    return 0;
}

void asm_in(Asm *a, Node *n, int reg)
{
    Node **end;

    for (end = &a->args; *end; end = &(*end)->next)
        ;
    *end = n;
    a->in[a->nin++] = reg;
}

/* What the register holds afterwards, in an object of its own. */
Node *asm_out(Asm *a, Type *ty, int reg, Token *t)
{
    a->to[a->nout] = new_temp(ty);
    a->out[a->nout] = reg;
    return new_var(a->to[a->nout++], t);
}

Node *asm_node(Asm *a, Token *t)
{
    Node *n;

    n = new_node(N_ASM, ty_void, t);
    n->text = a;
    n->b = a->args;
    return n;
}

static Type *integer_of(int size, int uns)
{
    return ty_basic[size == 1 ? uns ? T_UCHAR : T_SCHAR
                    : size == 2 ? uns ? T_USHORT : T_SHORT
                    : size == 4 ? uns ? T_UINT : T_INT
                    : uns ? T_ULONG : T_LONG];
}

/* value for %reg */
static void input(Asm *a, Token *t)
{
    Node *n;
    Token *r;
    int reg, size, uns;

    r = t;
    reg = register_name(&size);
    if (is_named(a->in, a->nin, reg))
        error_at(t, "'%%%s' gets two values", t->next->name->s);
    t = tok;
    tok = t->next;
    n = decay(assignment());
    if (size == 16) {
        if (n->type->kind != T_FLOAT && n->type->kind != T_DOUBLE
            && !is_vector(n->type)) {
            error_at(t, "an SSE register gets a float, a double or a vector, "
                     "not '%s'", type_name(n->type));
            return;
        }
    } else if (is_wide(n->type)
               || (!is_integer(n->type) && n->type->kind != T_PTR)) {
        error_at(t, "this register gets an integer or a pointer, not '%s'",
                 type_name(n->type));
        return;
    } else if (n->type->kind == T_PTR) {
        if (size != 8)
            error_at(t, "a pointer has 8 bytes, and '%%%s' has %d: write a "
                     "cast if its low bits are meant", r->next->name->s,
                     size);
    } else {
        /* as if it were assigned to an object of the register's size, of
         * which only the bits count: 255 and -1 both fit into %al */
        uns = is_unsigned(n->type) || (n->kind == N_NUM && n->num >= 0);
        n = assign_conv(n, integer_of(size, uns), t, "assignment");
        n = new_cast(n, size == 8 ? ty_long : ty_int, t);
    }
    asm_in(a, n, reg);
}

/* object = %reg */
static Node *output(Asm *a)
{
    Node *n, *v;
    Token *t, *r;
    Type *ty;
    int reg, size, k;

    n = conditional();
    t = expect(P_ASSIGN);
    r = tok;
    if (!is_register()) {
        error_at(r, "expected a register like '%%rax'");
        assignment();
        return NULL;
    }
    reg = register_name(&size);
    if (is_named(a->out, a->nout, reg))
        error_at(r, "'%%%s' is read twice", r->next->name->s);
    if (!modifiable(n, t))
        return NULL;
    ty = n->type;
    if (size == 16 ? ty->kind != T_FLOAT && ty->kind != T_DOUBLE
        && !is_vector(ty) : !is_integer(ty) && ty->kind != T_PTR) {
        error_at(t, "'%s' in the register '%%%s'", type_name(ty),
                 r->next->name->s);
        return NULL;
    }
    if (size != 16 && type_size(ty) != size) {
        for (k = 0; 1L << k < type_size(ty); k++)
            ;
        error_at(t, "'%%%s' has %d bytes, but the object has %ld: write "
                 "'%s'", r->next->name->s, size, type_size(ty),
                 reg_names[k][reg]);
        return NULL;
    }
    v = asm_out(a, size == 16 ? unqual(ty)
                : integer_of(size, is_unsigned(ty) || ty->kind == T_PTR),
                reg, t);
    return new_store(n, new_cast(v, unqual(ty), t), t);
}

/* asm("instruction", ..., %in = value, object = %out, %changed); */
Node *asm_statement(void)
{
    Token *t, *r;
    Asm *a;
    Node *n, *set, *stores;
    int size, reg;

    t = tok;
    tok = t->next;
    expect(P_LPAREN);
    a = new_asm();
    if (tok->kind != TK_STR)
        fatal_at(tok, "expected instructions in a string before '%s'",
                 tok->kind == TK_EOF ? "end of file" : tok->name->s);
    do {
        asm_text(a, tok);
        tok = tok->next;
    } while (tok->kind == TK_STR
             || (tok->next->kind == TK_STR && accept(P_COMMA)));
    stores = NULL;
    while (accept(P_COMMA)) {
        r = tok;
        if (!is_register()) {
            set = output(a);
            if (set)
                stores = stores ? new_comma(stores, set) : set;
        } else if (r->next->next->id == P_ASSIGN) {
            input(a, r);
        } else {
            reg = register_name(&size);
            if (is_named(a->changed, a->nchanged, reg)
                || is_named(a->in, a->nin, reg)
                || is_named(a->out, a->nout, reg))
                error_at(r, "'%%%s' is already named, and may change",
                         r->next->name->s);
            else
                a->changed[a->nchanged++] = reg;
        }
    }
    expect(P_RPAREN);
    expect(P_SEMI);
    n = asm_node(a, t);
    if (stores)
        n = new_comma(n, stores);
    set = new_node(N_EXPR, NULL, t);
    set->a = n;
    return set;
}

/* The registers whose values are lost, each once. */
int asm_changes(const Asm *a, int *reg)
{
    char seen[NREGS];
    int n, k;
    const int *list;

    memset(seen, 0, sizeof seen);
    n = 0;
    for (list = a->in, k = a->nin; k > 0; k--)
        seen[*list++] = 1;
    for (list = a->out, k = a->nout; k > 0; k--)
        seen[*list++] = 1;
    for (list = a->changed, k = a->nchanged; k > 0; k--)
        seen[*list++] = 1;
    for (k = 1; k < NREGS; k++)
        if (seen[k])
            reg[n++] = k;
    return n;
}

/* The line number is for messages about the instruction; for the GNU
 * assembler, too. */
void emit_asm(const Asm *a)
{
    const AsmLine *l;

    for (l = a->line; l; l = l->next) {
        emit("# %d \"%s\"\n", l->tok->line, l->tok->file);
        emit("\t%s\n", l->s);
    }
}

/* ---- atomic operations ---- */

static const char *reg_of(int reg, int size)
{
    return reg_names[size == 1 ? 0 : size == 2 ? 1 : size == 4 ? 2 : 3][reg];
}

/* Add a line, in which @a, @c and @r stand for the registers with the values,
 * and @s for the suffix of the instruction. */
static void line(Asm *a, const char *fmt, int size, Token *t)
{
    Buf b;
    int c;

    memset(&b, 0, sizeof b);
    for (; *fmt; fmt++) {
        if (*fmt != '@') {
            buf_putc(&b, *fmt);
            continue;
        }
        c = *++fmt;
        if (c == 's')
            buf_putc(&b, size == 1 ? 'b' : size == 2 ? 'w' : size == 4 ? 'l'
                     : 'q');
        else
            buf_puts(&b, reg_of(c == 'a' ? AX : c == 'c' ? CX : SI, size));
    }
    asm_line(a, b.p, b.len, t);
}

/* The argument of an atomic operation that points to the object. */
static Node *shared_object(Token *t, int only_integers, Type **ty)
{
    Node *p;
    int kind;

    p = decay(assignment());
    if (p->type->kind == T_PTR) {
        *ty = p->type->base;
        kind = (*ty)->kind;
        if (kind == T_BOOL || kind == T_PTR ? !only_integers
            : is_integer(*ty) && !is_wide(*ty))
            return p;
    }
    error_at(t, only_integers ? "'%s' needs a pointer to an integer, not '%s'"
             : "'%s' needs a pointer to an integer or a pointer, not '%s'",
             t->name->s, type_name(p->type));
    *ty = ty_int;
    return new_cast(new_num(0L, ty_long, t), ptr_to(ty_int), t);
}

/* The next argument, as a value for an object of type ty. */
static Node *operand(Type *ty, Token *t)
{
    Node *n;

    expect(P_COMMA);
    n = assign_conv(decay(assignment()), ty, t, "argument");
    return ty->kind == T_PTR || type_size(ty) == 8 ? n
        : new_cast(n, ty_int, t);
}

/* All of them are sequentially consistent.  On this processor loads and
 * stores are atomic by themselves; an exchange, which is always locked, puts
 * a store before the loads that follow it. */
Node *atomic(int what, Token *t)
{
    Asm *a;
    Node *p, *v, *n, *set, *seen;
    Type *ty;
    int size, out;

    a = new_asm();
    expect(P_LPAREN);
    if (what == K_ATOMIC_FENCE) {
        expect(P_RPAREN);
        line(a, "mfence", 8, t);
        return asm_node(a, t);
    }
    p = shared_object(t, what >= K_ATOMIC_ADD, &ty);
    if (ty->quals & Q_CONST && what != K_ATOMIC_LOAD)
        error_at(t, "'%s' modifies a const object", t->name->s);
    ty = unqual(ty);
    size = (int)type_size(ty);
    asm_in(a, p, DI);
    seen = set = NULL;
    if (what == K_ATOMIC_CAS) {
        /* the pointer to the expected value is used twice */
        expect(P_COMMA);
        n = assign_conv(decay(assignment()), ptr_to(ty), t, "argument");
        seen = new_var(new_temp(ptr_to(ty)), t);
        set = new_store(seen, n, t);
        n = new_deref(seen, t);
        asm_in(a, ty->kind == T_PTR || size == 8 ? n
               : new_cast(n, ty_int, t), AX);
    }
    if (what != K_ATOMIC_LOAD) {
        v = operand(ty, t);
        if (what == K_ATOMIC_SUB)
            v = new_binary(N_SUB, new_num(0L, v->type, t), v, t);
        asm_in(a, v, SI);
    }
    expect(P_RPAREN);

    out = SI;
    switch (what) {
    case K_ATOMIC_LOAD:
        line(a, "mov@s (%rdi), @a", size, t);
        out = AX;
        break;
    case K_ATOMIC_STORE:
        line(a, "xchg@s @r, (%rdi)", size, t);
        return asm_node(a, t);
    case K_ATOMIC_EXCHANGE:
        line(a, "xchg@s @r, (%rdi)", size, t);
        break;
    case K_ATOMIC_ADD: case K_ATOMIC_SUB:
        line(a, "lock xadd@s @r, (%rdi)", size, t);
        break;
    case K_ATOMIC_CAS:
        line(a, "lock cmpxchg@s @r, (%rdi)", size, t);
        line(a, "sete %cl", size, t);
        out = AX;
        break;
    default:
        line(a, "mov@s (%rdi), @a", size, t);
        line(a, "1: mov@s @a, @c", size, t);
        line(a, what == K_ATOMIC_AND ? "and@s @r, @c"
             : what == K_ATOMIC_OR ? "or@s @r, @c" : "xor@s @r, @c", size, t);
        line(a, "lock cmpxchg@s @c, (%rdi)", size, t);
        line(a, "jne 1b", size, t);
        a->changed[a->nchanged++] = CX;
        out = AX;
        break;
    }
    v = asm_out(a, integer_of(size, is_unsigned(ty) || ty->kind == T_PTR),
                out, t);
    v = new_cast(v, ty, t);
    if (what != K_ATOMIC_CAS)
        return new_comma(asm_node(a, t), v);
    /* If it worked, others may own what `seen` points to by now. */
    n = new_node(N_COND, ty_bool, t);
    n->a = asm_out(a, ty_uchar, CX, t);
    n->b = new_num(1L, ty_bool, t);
    n->c = new_comma(new_store(new_deref(seen, t), v, t),
                     new_num(0L, ty_bool, t));
    return new_comma(set, new_comma(asm_node(a, t), n));
}

/* ---- arithmetic that notices an overflow ---- */

/* Is each value of n one of `to`, which has 64 bits? */
static int always_fits(const Node *n, const Type *to)
{
    if (is_wide(n->type))
        return 0;
    if (n->kind == N_NUM && n->num >= 0)
        return 1;
    return is_unsigned(to) ? is_unsigned(n->type)
        : !is_unsigned(n->type) || type_size(n->type) < 8;
}

/* checked_add(a, b, p) and the others: *p = a + b, but only if the sum is a
 * value of that type; the result says whether it is. */
Node *checked(int what, Token *t)
{
    Asm *a;
    Node *arg[2], *p, *before, *sum, *ok, *n;
    Sym *v;
    Type *to, *wide;
    int k, bad, small, direct;

    expect(P_LPAREN);
    before = NULL;
    bad = 0;
    small = direct = 1;
    for (k = 0; k < 2; k++) {
        n = decay(assignment());
        if (!is_integer(n->type) || n->type->kind == T_BOOL) {
            error_at(n->tok, "'%s' needs two integers, not '%s'",
                     t->name->s, type_name(n->type));
            n = new_num(0L, ty_int, t);
            bad = 1;
        }
        arg[k] = n;
        expect(P_COMMA);
    }
    p = decay(assignment());
    expect(P_RPAREN);
    to = p->type->kind == T_PTR ? unqual(p->type->base) : ty_void;
    if (!is_integer(to) || to->kind == T_BOOL || to->en) {
        error_at(p->tok, "'%s' stores its result through a pointer to an "
                 "integer, not '%s'", t->name->s, type_name(p->type));
        bad = 1;
    } else if (p->type->base->quals & Q_CONST) {
        error_at(p->tok, "'%s' modifies a const object", t->name->s);
        bad = 1;
    }
    if (bad)
        return new_num(0L, ty_bool, t);

    /* each argument is evaluated once, and before the others are */
    for (k = 0; k < 2; k++) {
        small &= type_size(arg[k]->type) < 8;
        direct &= always_fits(arg[k], to);
        if (arg[k]->kind == N_NUM)
            continue;
        v = new_temp(unqual(arg[k]->type));
        n = new_store(new_var(v, t), arg[k], t);
        before = before ? new_comma(before, n) : n;
        arg[k] = new_var(v, t);
    }
    v = new_temp(unqual(p->type));
    n = new_store(new_var(v, t), p, t);
    before = before ? new_comma(before, n) : n;
    p = new_deref(new_var(v, t), t);

    if (direct && type_size(to) == 8) {
        /* the processor says it */
        a = new_asm();
        asm_in(a, new_cast(arg[0], to, t), AX);
        asm_in(a, new_cast(arg[1], to, t), SI);
        if (what != K_CHECKED_MUL) {
            line(a, what == K_CHECKED_ADD ? "addq %rsi, %rax"
                 : "subq %rsi, %rax", 8, t);
        } else if (is_unsigned(to)) {
            line(a, "mulq %rsi", 8, t);
            a->changed[a->nchanged++] = DX;
        } else {
            line(a, "imulq %rsi, %rax", 8, t);
        }
        line(a, is_unsigned(to) ? "setnc %cl" : "setno %cl", 8, t);
        sum = asm_out(a, to, AX, t);
        ok = asm_out(a, ty_uchar, CX, t);
        before = new_comma(before, asm_node(a, t));
    } else if (is_wide(arg[0]->type) || is_wide(arg[1]->type)
               || is_wide(to)) {
        v = new_temp(ty_basic[T_U128]);
        ok = checked_wide(what, arg[0], arg[1], to, v, t);
        wide = ty_basic[is_unsigned(to) ? T_U128 : T_I128];
        sum = new_cast(new_var(v, t), to, t);
        if (!is_wide(to))
            ok = new_binary(N_ANDAND, ok,
                            new_binary(N_EQ, new_cast(new_var(v, t), wide, t),
                                       new_cast(sum, wide, t), t), t);
    } else {
        /* in a type that has room for it.  The product of two unsigned
         * longs may not fit into an __int128, but then it is not equal to
         * the part of it that is stored either, whatever that is. */
        wide = small && type_size(to) < 8 ? ty_long : ty_basic[T_I128];
        v = new_temp(wide);
        may_wrap = 1;
        n = new_binary(what == K_CHECKED_ADD ? N_ADD : what == K_CHECKED_SUB
                       ? N_SUB : N_MUL, new_cast(arg[0], wide, t),
                       new_cast(arg[1], wide, t), t);
        may_wrap = 0;
        before = new_comma(before, new_store(new_var(v, t), n, t));
        sum = new_cast(new_var(v, t), to, t);
        ok = new_binary(N_EQ, new_var(v, t), new_cast(sum, wide, t), t);
    }
    n = new_node(N_COND, ty_bool, t);
    n->a = ok;
    n->b = new_comma(new_store(p, sum, t), new_num(1L, ty_bool, t));
    n->c = new_num(0L, ty_bool, t);
    n = new_comma(before, n);
    n->num = 1;
    return n;
}
