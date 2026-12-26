/* gen.c - the calling convention, data, and simple code generation.
 *
 * Functions normally go through the optimizer (ir.c); this file translates
 * those that it cannot handle, and all with -O0.
 *
 * The simple generator is a stack machine with a few shortcuts.  The value
 * of an expression ends up in %rax (integers and pointers), %xmm0 (float,
 * double) or %st(0) (long double); a struct or union is represented by its address in %rax.
 * Integers narrower than int are kept extended to 32 bits; the upper half
 * of %rax is garbage for 32-bit types.  Nothing is kept below %rsp (in the
 * red zone), where an interrupt of a freestanding program may write. */
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include "ir.h"

typedef char Operand[320];

/* The text of a static function is held back until it is known whether
 * anything refers to it. */
typedef struct FnText {
    Sym *sym;
    Buf text;
    Buf places;               /* the lines of its code, for .rinka.lines */
    struct FnDebug *debug;
    Sym **needs;              /* static functions it refers to */
    int nneeds, cap;
    int queued;               /* put_functions: its needs are looked at */
    struct FnText *next;
} FnText;

int opt_level = 1;
int opt_absolute;
int opt_expand_std = 1;
int check_only;               /* --check: no code is wanted */

static Buf *unit, *out;
static FnText *functions, **functions_end, *cur_text;
static int depth;             /* 8-byte words pushed */
static int ret_label;
static long hidden_ret;       /* frame slot of the struct return pointer */
static long save_area;        /* frame slot of the varargs register area */
static int named_gp, named_fp;
static long named_stack;

static const char *const arg64[] = {
    "%rdi", "%rsi", "%rdx", "%rcx", "%r8", "%r9"
};

static void gen(Node *n);
static void branch(Node *n, int sense, int label);

static void number(unsigned long v, int neg)
{
    char s[24];
    int i;

    i = (int)sizeof s;
    do
        s[--i] = (char)('0' + v % 10);
    while ((v /= 10) != 0);
    if (neg)
        s[--i] = '-';
    buf_put(out, s + i, sizeof s - (size_t)i);
}

/* A printf for just %s, %c, %d, %u, %ld, %+ld, %lu and %%; names can be of
 * any length, and most of the compiler's time is spent here. */
static void vemit(const char *fmt, va_list ap)
{
    const char *p;
    long v;

    for (;;) {
        for (p = fmt; *fmt && *fmt != '%'; fmt++)
            ;
        buf_put(out, p, (size_t)(fmt - p));
        if (!*fmt)
            return;
        fmt++;
        p = fmt;
        if (*fmt == '+')
            fmt++;
        if (*fmt == 'l')
            fmt++;
        switch (*fmt++) {
        case '%': buf_putc(out, '%'); break;
        case 's': buf_puts(out, va_arg(ap, const char *)); break;
        case 'c': buf_putc(out, va_arg(ap, int)); break;
        case 'u':
            if (*p == 'l')
                number(va_arg(ap, unsigned long), 0);
            else
                number(va_arg(ap, unsigned), 0);
            break;
        case 'd':
            v = fmt - p > 1 ? va_arg(ap, long) : va_arg(ap, int);
            if (*p == '+' && v >= 0)
                buf_putc(out, '+');
            number(v < 0 ? -(unsigned long)v : (unsigned long)v, v < 0);
            break;
        }
    }
}

Buf *emit_to(Buf *b)
{
    Buf *before;

    before = out;
    out = b;
    return before;
}

void emit_buf(const Buf *b)
{
    if (b->len)
        buf_put(out, b->p, b->len);
}

void emit(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vemit(fmt, ap);
    va_end(ap);
}

/* one line, indented */
void emit_line(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    buf_putc(out, '\t');
    vemit(fmt, ap);
    buf_putc(out, '\n');
    va_end(ap);
}

void emit_label(int l)
{
    emit(".L%d:\n", l);
}

/* Make room for the objects of a function.  Where the stack ends lies
 * memory that cannot be used, so that a full stack is noticed: a large
 * frame is entered page by page, or it would step over that into what lies
 * below.  %r11 holds nothing when a function begins. */
void make_frame(long frame)
{
    int again, done;

    if (frame < PROBED_FRAME) {
        emit_line("subq $%ld, %%rsp", frame);
        return;
    }
    again = new_label();
    done = new_label();
    emit_line("leaq -%ld(%%rsp), %%r11", frame);
    emit_label(again);
    emit_line("subq $4096, %%rsp");
    emit_line("cmpq %%r11, %%rsp");
    emit_line("jbe .L%d", done);
    emit_line("orq $0, (%%rsp)");
    emit_line("jmp .L%d", again);
    emit_label(done);
    emit_line("movq %%r11, %%rsp");
}

/* ---- the lines of the code ----
 *
 * A program that is linked with std can say where the processor stopped it:
 * std::runtime::faults looks the address up in the section .rinka.lines.
 * That is a list of pairs of 32 bits:
 *
 *   how to find the caller, -2    before the first pair of each function
 *   the address of a file's name, -1    for the lines that follow
 *   the address of some code, the line it comes from
 *   the address where a function ends, or begins without lines, 0
 *
 * The first is 1 if the function keeps the caller's %rbp at (%rbp) and
 * returns to 8(%rbp).  Otherwise its bits 8 and up are how far above %rsp
 * the address is that it returns to, and bits 4 to 7 say which of the
 * registers that it pushed first is %rbp, 15 if none.  With opt_places 1
 * there are no lines, only functions: that is for std. */

typedef struct PlaceFile {
    const char *name;
    int label;
    struct PlaceFile *next;
} PlaceFile;

int opt_places;
static PlaceFile *place_files;
static const char *place_file;
static int place_line;
static long place_caller = -1;

static int file_label(const char *name)
{
    PlaceFile *f;

    for (f = place_files; f; f = f->next)
        if (f->name == name || strcmp(f->name, name) == 0)
            return f->label;
    f = xalloc(sizeof *f);
    f->name = name;
    f->label = new_label();
    f->next = place_files;
    place_files = f;
    return f->label;
}

/* The function that begins finds its caller this way: by %rbp if size is
 * negative, or else size bytes above %rsp, with %rbp the pushed-th register
 * that it has pushed, if any. */
void place_frame(long size, int pushed)
{
    place_caller = size < 0 ? 1 : size << 8 | (pushed < 0 ? 15 : pushed) << 4;
}

/* What follows is the code of t, or of nothing known if t is NULL. */
void place_row(const Token *t)
{
    Buf *code;
    int l, first;

    first = place_caller >= 0;
    if (opt_places < 2 && !first && t)
        return;
    if (opt_places < 2 || (t && !t->file))
        t = NULL;
    if (!opt_places || !cur_text
        || (!first && t && t->line == place_line && t->file == place_file))
        return;
    l = new_label();
    emit_label(l);
    code = emit_to(&cur_text->places);
    if (first)
        emit_line(".long %ld, -2", place_caller);
    place_caller = -1;
    if (t && t->file != place_file)
        emit_line(".long .L%d, -1", file_label(t->file));
    emit_line(".long .L%d, %d", l, t ? t->line : 0);
    emit_to(code);
    place_file = t ? t->file : NULL;
    place_line = t ? t->line : 0;
}

static void put_places(void)
{
    PlaceFile *f;
    const char *c;

    if (!opt_places)
        return;
    for (f = place_files; f; f = f->next) {
        emit_line(".section .rodata..L%d,\"a\",@progbits", f->label);
        emit_label(f->label);
        for (c = f->name; *c; c++)
            emit_line(".byte %d", (unsigned char)*c);
        emit_line(".byte 0");
    }
}

static void push(void)
{
    emit_line("pushq %%rax");
    depth++;
}

static void pop(const char *reg)
{
    emit_line("popq %s", reg);
    depth--;
}

static void push_fp(void)
{
    emit_line("subq $8, %%rsp");
    emit_line("movsd %%xmm0, (%%rsp)");
    depth++;
}

static void push_vector(void)
{
    emit_line("subq $16, %%rsp");
    emit_line("movups %%xmm0, (%%rsp)");
    depth += 2;
}

static void pop_vector(int reg)
{
    emit_line("movups (%%rsp), %%xmm%d", reg);
    emit_line("addq $16, %%rsp");
    depth -= 2;
}

static void pop_fp(int reg)
{
    emit_line("movsd (%%rsp), %%xmm%d", reg);
    emit_line("addq $8, %%rsp");
    depth--;
}

/* Is a value of the type t the address of its bytes here? */
static int is_object(const Type *t)
{
    return is_block(t) || is_vector(t);
}

static int is_quad(const Type *t)
{
    return t->kind == T_LONG || t->kind == T_ULONG || t->kind == T_PTR;
}

static int fits32(long v)
{
    return v >= -2147483647L - 1 && v <= 2147483647L;
}

void mention(Sym *s)
{
    FnText *f;
    Sym **p;

    if (s->kind != S_FUNC || !s->is_static)
        return;
    f = cur_text;
    if (!f) {
        s->needed = 1;                /* from an initializer */
        return;
    }
    if (f->nneeds && f->needs[f->nneeds - 1] == s)
        return;
    if (f->nneeds == f->cap) {
        f->cap = f->cap ? f->cap * 2 : 8;
        p = xalloc((size_t)f->cap * sizeof *p);
        if (f->nneeds)
            memcpy(p, f->needs, (size_t)f->nneeds * sizeof *p);
        f->needs = p;
    }
    f->needs[f->nneeds++] = s;
}

/* ---- addresses ---- */

static int place(Node *n, Sym **s, long *off);

/* Is n a pointer to a fixed place in the frame or in static storage? */
static int place_ptr(Node *n, Sym **s, long *off)
{
    if (n->kind == N_ADDR)
        return place(n->a, s, off);
    if (n->kind == N_ADD && n->b->kind == N_NUM
        && place_ptr(n->a, s, off)) {
        *off += n->b->num;
        return 1;
    }
    return 0;
}

static int place(Node *n, Sym **s, long *off)
{
    switch (n->kind) {
    case N_VAR:
        *s = n->sym;
        *off = 0;
        return 1;
    case N_MEMBER:
        if (!place(n->a, s, off))
            return 0;
        *off += n->mem->offset;
        return 1;
    case N_DEREF:
        return place_ptr(n->a, s, off);
    }
    return 0;
}

/* leaq, which knows nothing of segments; %fs:0 has the address of that. */
static void lea(const char *m, const char *reg)
{
    if (strncmp(m, "%fs:", 4) == 0) {
        emit_line("movq %%fs:0, %s", reg);
        emit_line("leaq %s(%s), %s", m + 4, reg, reg);
    } else {
        emit_line("leaq %s, %s", m, reg);
    }
}

static int fixed_operand(Node *n, char *buf)
{
    Sym *s;
    long off;

    if (!place(n, &s, &off))
        return 0;
    if (!s->is_local)
        mention(s);
    if (s->is_local)
        off += s->offset;
    if (!fits32(off))
        return 0;
    if (s->is_local)
        sprintf(buf, "%ld(%%rbp)", off);
    else if (strlen(s->label) > 200)
        return 0;
    else if (s->is_tls)
        sprintf(buf, "%%fs:%s@tpoff%+ld", s->label, off);
    else if (off)
        sprintf(buf, "%s%+ld(%%rip)", s->label, off);
    else
        sprintf(buf, "%s(%%rip)", s->label);
    return 1;
}

/* Make buf an operand for lvalue n, computing into %rax if necessary. */
static void address(Node *n, char *buf)
{
    long off, total;

    if (fixed_operand(n, buf))
        return;
    if (n->kind == N_VAR && !n->sym->is_local) {
        if (n->sym->is_tls) {
            emit_line("movq %%fs:0, %%rax");
            emit_line("leaq %s@tpoff(%%rax), %%rax", n->sym->label);
        } else {
            emit_line("leaq %s(%%rip), %%rax", n->sym->label);
        }
        strcpy(buf, "(%rax)");
        return;
    }
    off = 0;
    while (n->kind == N_MEMBER) {
        off += n->mem->offset;
        n = n->a;
    }
    if (n->kind == N_DEREF) {
        n = n->a;
        while (n->kind == N_ADD && n->b->kind == N_NUM) {
            total = off + n->b->num;
            if (!fits32(total) || !fits32(n->b->num))
                break;
            off = total;
            n = n->a;
        }
    } else if (fixed_operand(n, buf)) {
        lea(buf, "%rax");
        n = NULL;
    }
    if (n)
        gen(n);        /* a pointer, or a struct value's address */
    if (!fits32(off)) {
        emit_line("movabsq $%ld, %%rcx", off);
        emit_line("addq %%rcx, %%rax");
        off = 0;
    }
    if (off)
        sprintf(buf, "%ld(%%rax)", off);
    else
        strcpy(buf, "(%rax)");
}

static void load_address(Node *n)
{
    Operand m;

    address(n, m);
    if (strcmp(m, "(%rax)") != 0)
        lea(m, "%rax");
}

/* An integer that can be used directly as an instruction's source. */
static int operand(Node *n, char *buf)
{
    if (n->kind == N_NUM && fits32(n->num)) {
        sprintf(buf, "$%ld", n->num);
        return 1;
    }
    if (n->kind == N_NUM && n->type->kind == T_UINT) {
        sprintf(buf, "$%ld", (long)(int)n->num);
        return 1;
    }
    if (n->type->kind != T_INT && n->type->kind != T_UINT
        && !is_quad(n->type))
        return 0;
    if (n->kind == N_MEMBER && n->mem->is_bits)
        return 0;
    return (n->kind == N_VAR || n->kind == N_MEMBER || n->kind == N_DEREF)
        && fixed_operand(n, buf);
}

/* If lvalue n is reached through a pointer that sits in memory, load that
 * pointer into %rcx, leaving %rax alone. */
static int via_rcx(Node *n, char *buf)
{
    long off;
    Operand p;

    off = 0;
    while (n->kind == N_MEMBER) {
        off += n->mem->offset;
        n = n->a;
    }
    if (n->kind != N_DEREF)
        return 0;
    n = n->a;
    if (n->kind == N_ADD && n->b->kind == N_NUM && fits32(n->b->num)) {
        off += n->b->num;
        n = n->a;
    }
    if (!fits32(off) || n->kind == N_NUM || !operand(n, p))
        return 0;
    emit_line("movq %s, %%rcx", p);
    sprintf(buf, "%ld(%%rcx)", off);
    return 1;
}

/* ---- loads and stores ---- */

static void load(const Type *t, const char *m)
{
    switch (t->kind) {
    case T_VOID: break;
    case T_SCHAR: emit_line("movsbl %s, %%eax", m); break;
    case T_BOOL:
    case T_UCHAR: emit_line("movzbl %s, %%eax", m); break;
    case T_SHORT: emit_line("movswl %s, %%eax", m); break;
    case T_USHORT: emit_line("movzwl %s, %%eax", m); break;
    case T_INT:
    case T_UINT: emit_line("movl %s, %%eax", m); break;
    case T_LONG:
    case T_ULONG:
    case T_PTR: emit_line("movq %s, %%rax", m); break;
    case T_FLOAT: emit_line("movss %s, %%xmm0", m); break;
    case T_DOUBLE: emit_line("movsd %s, %%xmm0", m); break;
    case T_LDOUBLE: emit_line("fldt %s", m); break;
    default:
        if (strcmp(m, "(%rax)") != 0)
            lea(m, "%rax");
    }
}

/* Store a scalar; integers come from %rax. */
static void store(const Type *t, const char *m)
{
    switch (type_size(t)) {
    case 1: emit_line("movb %%al, %s", m); break;
    case 2: emit_line("movw %%ax, %s", m); break;
    case 4:
        emit_line(t->kind == T_FLOAT ? "movss %%xmm0, %s"
                  : "movl %%eax, %s", m);
        break;
    case 8:
        emit_line(t->kind == T_DOUBLE ? "movsd %%xmm0, %s"
                  : "movq %%rax, %s", m);
        break;
    case 16:
        emit_line("fstpt %s", m);
        emit_line("fldt %s", m);
        break;
    }
}

/* Copy size bytes from (%rax) to (%rcx); keeps both when small. */
static void copy_bytes(long size)
{
    long i;

    if (size > 64) {
        emit_line("movq %%rax, %%rsi");
        emit_line("movq %%rcx, %%rdi");
        emit_line("movq $%ld, %%rcx", size / 8);
        emit_line("rep movsq");
        i = size / 8 * 8;
        if (i < size) {
            emit_line("movl $%ld, %%ecx", size - i);
            emit_line("rep movsb");
        }
        return;
    }
    for (i = 0; i + 8 <= size; i += 8) {
        emit_line("movq %ld(%%rax), %%rdx", i);
        emit_line("movq %%rdx, %ld(%%rcx)", i);
    }
    if (i + 4 <= size) {
        emit_line("movl %ld(%%rax), %%edx", i);
        emit_line("movl %%edx, %ld(%%rcx)", i);
        i += 4;
    }
    if (i + 2 <= size) {
        emit_line("movw %ld(%%rax), %%dx", i);
        emit_line("movw %%dx, %ld(%%rcx)", i);
        i += 2;
    }
    if (i < size) {
        emit_line("movb %ld(%%rax), %%dl", i);
        emit_line("movb %%dl, %ld(%%rcx)", i);
    }
}

/* Extend the low m->bit_width bits of %eax or %rax. */
static void extend_bits(const Member *m, const Type *t, int skip)
{
    int all, up;
    const char *a;

    all = type_size(t) == 8 ? 64 : 32;
    a = all == 64 ? "q" : "l";
    up = all - m->bit_width - skip;
    if (up)
        emit_line("shl%s $%d, %%%s", a, up, all == 64 ? "rax" : "eax");
    if (all - m->bit_width)
        emit_line("%s%s $%d, %%%s", is_unsigned(t) ? "shr" : "sar", a,
                  all - m->bit_width, all == 64 ? "rax" : "eax");
}

/* Insert %eax into the bit-field at operand s (not based on %rax); the
 * result is the field's new value. */
static void store_bits(const Member *m, const Type *t, const char *s)
{
    unsigned mask;
    int size;

    size = (int)type_size(t);
    if (m->bit_width == size * 8) {
        store(t, s);
        return;
    }
    if (size == 8) {
        emit_line("movq %%rax, %%rdx");
        emit_line("shlq $%d, %%rdx", 64 - m->bit_width);
        if (64 - m->bit_width - m->bit_off)
            emit_line("shrq $%d, %%rdx", 64 - m->bit_width - m->bit_off);
        emit_line("movabsq $%ld, %%rsi", (long)~(~0UL >> (64 - m->bit_width)
                                                 << m->bit_off));
        emit_line("andq %s, %%rsi", s);
        emit_line("orq %%rsi, %%rdx");
        emit_line("movq %%rdx, %s", s);
        extend_bits(m, t, 0);
        return;
    }
    mask = (1U << m->bit_width) - 1;
    emit_line("movl %%eax, %%edx");
    emit_line("andl $%u, %%edx", mask);
    if (m->bit_off)
        emit_line("shll $%d, %%edx", m->bit_off);
    emit_line("%s %s, %%esi", size == 1 ? "movzbl" : size == 2 ? "movzwl"
              : "movl", s);
    emit_line("andl $%d, %%esi", (int)~(mask << m->bit_off));
    emit_line("orl %%esi, %%edx");
    emit_line(size == 1 ? "movb %%dl, %s" : size == 2 ? "movw %%dx, %s"
              : "movl %%edx, %s", s);
    extend_bits(m, t, 0);
}

static void gen_assign(Node *n)
{
    Node *lhs, *rhs;
    Type *t;
    Operand m, r;
    int k;

    lhs = n->a;
    rhs = n->b;
    t = lhs->type;
    if (!fixed_operand(lhs, m) && (has_effects(lhs) || has_effects(rhs))) {
        /* the place first, then the value: left to right */
        load_address(lhs);
        push();
        gen(rhs);
        pop("%rcx");
        if (is_object(t) || t->kind == T_ARRAY) {
            if (type_size(t) > 64) {
                emit_line("movq %%rcx, %%rdx");
                copy_bytes(type_size(t));
                emit_line("movq %%rdx, %%rax");
            } else {
                copy_bytes(type_size(t));
                emit_line("movq %%rcx, %%rax");
            }
        } else if (lhs->kind == N_MEMBER && lhs->mem->is_bits) {
            store_bits(lhs->mem, t, "(%rcx)");
        } else {
            store(t, "(%rcx)");
        }
        return;
    }
    if (is_object(t) || t->kind == T_ARRAY) {
        gen(rhs);
        if (fixed_operand(lhs, m)) {
            lea(m, "%rcx");
        } else {
            push();
            load_address(lhs);
            emit_line("movq %%rax, %%rcx");
            pop("%rax");
        }
        if (type_size(t) > 64) {
            emit_line("movq %%rcx, %%rdx");
            copy_bytes(type_size(t));
            emit_line("movq %%rdx, %%rax");
        } else {
            copy_bytes(type_size(t));
            emit_line("movq %%rcx, %%rax");
        }
        return;
    }
    if (lhs->kind == N_MEMBER && lhs->mem->is_bits) {
        gen(rhs);
        if (!fixed_operand(lhs, m) && !via_rcx(lhs, m)) {
            push();
            load_address(lhs);
            emit_line("movq %%rax, %%rcx");
            pop("%rax");
            strcpy(m, "(%rcx)");
        }
        store_bits(lhs->mem, t, m);
        return;
    }
    if (fixed_operand(lhs, m)) {
        gen(rhs);
        store(t, m);
        return;
    }
    if (is_floating(t)) {
        gen(rhs);
        if (via_rcx(lhs, m)) {
            store(t, m);
            return;
        }
        k = t->kind == T_LDOUBLE;
        if (k) {
            emit_line("subq $16, %%rsp");
            emit_line("fstpt (%%rsp)");
            depth += 2;
        } else {
            push_fp();
        }
        load_address(lhs);
        emit_line("movq %%rax, %%rcx");
        if (k) {
            emit_line("fldt (%%rsp)");
            emit_line("addq $16, %%rsp");
            depth -= 2;
        } else {
            pop_fp(0);
        }
        store(t, "(%rcx)");
        return;
    }
    if (rhs->kind == N_NUM && operand(rhs, r)) {
        load_address(lhs);
        emit_line("movq %%rax, %%rcx");
        gen(rhs);
        store(t, "(%rcx)");
        return;
    }
    gen(rhs);
    if (!via_rcx(lhs, m)) {
        push();
        load_address(lhs);
        emit_line("movq %%rax, %%rcx");
        pop("%rax");
        strcpy(m, "(%rcx)");
    }
    store(t, m);
}

/* ---- conversions ---- */

static void extend(const Type *t)
{
    switch (t->kind) {
    case T_SCHAR: emit_line("movsbl %%al, %%eax"); break;
    case T_BOOL:
    case T_UCHAR: emit_line("movzbl %%al, %%eax"); break;
    case T_SHORT: emit_line("movswl %%ax, %%eax"); break;
    case T_USHORT: emit_line("movzwl %%ax, %%eax"); break;
    }
}

/* Sixteen bytes of scratch space at (%rsp), and their end.  Neither changes
 * the flags. */
static void scratch(void)
{
    emit_line("leaq -16(%%rsp), %%rsp");
}

static void scratch_end(void)
{
    emit_line("leaq 16(%%rsp), %%rsp");
}

static void int_to_float(const Type *from, const Type *to)
{
    char s;
    int l1, l2;

    if (!is_quad(from)) {
        if (from->kind == T_UINT)
            emit_line("movl %%eax, %%eax");
        else
            emit_line("cltq");
    }
    if (to->kind == T_LDOUBLE) {
        scratch();
        emit_line("movq %%rax, (%%rsp)");
        emit_line("fildq (%%rsp)");
        if (from->kind == T_ULONG) {
            l1 = new_label();
            emit_line("testq %%rax, %%rax");
            emit_line("jns .L%d", l1);
            emit_line("movl $0x5f800000, (%%rsp)");        /* 2^64 */
            emit_line("fadds (%%rsp)");
            emit_label(l1);
        }
        scratch_end();
        return;
    }
    s = to->kind == T_FLOAT ? 's' : 'd';
    if (from->kind != T_ULONG) {
        emit_line("cvtsi2s%cq %%rax, %%xmm0", s);
        return;
    }
    l1 = new_label();
    l2 = new_label();
    emit_line("testq %%rax, %%rax");
    emit_line("js .L%d", l1);
    emit_line("cvtsi2s%cq %%rax, %%xmm0", s);
    emit_line("jmp .L%d", l2);
    emit_label(l1);
    emit_line("movq %%rax, %%rcx");           /* halve, keeping a sticky bit */
    emit_line("shrq %%rax");
    emit_line("andl $1, %%ecx");
    emit_line("orq %%rcx, %%rax");
    emit_line("cvtsi2s%cq %%rax, %%xmm0", s);
    emit_line("adds%c %%xmm0, %%xmm0", s);
    emit_label(l2);
}

/* st(0) to a signed 64-bit integer in %rax, truncating */
static void x87_to_long(void)
{
    scratch();
    emit_line("fnstcw 14(%%rsp)");
    emit_line("movzwl 14(%%rsp), %%eax");
    emit_line("orl $0xc00, %%eax");
    emit_line("movw %%ax, 12(%%rsp)");
    emit_line("fldcw 12(%%rsp)");
    emit_line("fistpq (%%rsp)");
    emit_line("fldcw 14(%%rsp)");
    emit_line("movq (%%rsp), %%rax");
    scratch_end();
}

static void float_to_int(const Type *from, const Type *to)
{
    int l1, l2;
    char s;

    if (from->kind == T_LDOUBLE) {
        if (to->kind != T_ULONG) {
            x87_to_long();
        } else {
            l1 = new_label();
            l2 = new_label();
            scratch();
            emit_line("movl $0x5f000000, (%%rsp)");        /* 2^63 */
            emit_line("flds (%%rsp)");
            emit_line("fucomip %%st(1), %%st");
            emit_line("jbe .L%d", l1);
            x87_to_long();
            emit_line("jmp .L%d", l2);
            emit_label(l1);
            emit_line("fsubs (%%rsp)");
            x87_to_long();
            emit_line("btcq $63, %%rax");
            emit_label(l2);
            scratch_end();
        }
    } else {
        s = from->kind == T_FLOAT ? 's' : 'd';
        if (to->kind != T_ULONG) {
            emit_line("cvtts%c2siq %%xmm0, %%rax", s);
        } else {
            l1 = new_label();
            l2 = new_label();
            if (s == 's') {
                emit_line("movl $0x5f000000, %%eax");
                emit_line("movd %%eax, %%xmm1");
            } else {
                emit_line("movabsq $0x43e0000000000000, %%rax");
                emit_line("movq %%rax, %%xmm1");
            }
            emit_line("comis%c %%xmm1, %%xmm0", s);
            emit_line("jae .L%d", l1);
            emit_line("cvtts%c2siq %%xmm0, %%rax", s);
            emit_line("jmp .L%d", l2);
            emit_label(l1);
            emit_line("subs%c %%xmm1, %%xmm0", s);
            emit_line("cvtts%c2siq %%xmm0, %%rax", s);
            emit_line("btcq $63, %%rax");
            emit_label(l2);
        }
    }
    extend(to);
}

static void convert(const Type *from, const Type *to)
{
    if (is_vector(to))
        return;                       /* the same bits */
    if (to->kind == T_VOID) {
        if (from->kind == T_LDOUBLE)
            emit_line("fstp %%st(0)");
        return;
    }
    if (is_floating(from)) {
        if (!is_floating(to)) {
            float_to_int(from, to);
        } else if (from->kind == to->kind) {
            ;
        } else if (to->kind == T_LDOUBLE) {
            scratch();
            if (from->kind == T_FLOAT) {
                emit_line("movss %%xmm0, (%%rsp)");
                emit_line("flds (%%rsp)");
            } else {
                emit_line("movsd %%xmm0, (%%rsp)");
                emit_line("fldl (%%rsp)");
            }
            scratch_end();
        } else if (from->kind == T_LDOUBLE) {
            scratch();
            if (to->kind == T_FLOAT) {
                emit_line("fstps (%%rsp)");
                emit_line("movss (%%rsp), %%xmm0");
            } else {
                emit_line("fstpl (%%rsp)");
                emit_line("movsd (%%rsp), %%xmm0");
            }
            scratch_end();
        } else if (to->kind == T_FLOAT) {
            emit_line("cvtsd2ss %%xmm0, %%xmm0");
        } else {
            emit_line("cvtss2sd %%xmm0, %%xmm0");
        }
        return;
    }
    if (is_floating(to)) {
        int_to_float(from, to);
        return;
    }
    if (!is_quad(to)) {
        if (from->kind != to->kind)
            extend(to);
    } else if (!is_quad(from)) {
        if (from->kind == T_UINT)
            emit_line("movl %%eax, %%eax");
        else
            emit_line("cltq");
    }
}

/* ---- arithmetic ---- */

static void load_int(long v, const Type *t)
{
    if (!is_quad(t))
        v = (long)(unsigned)v;
    if (v == 0)
        emit_line("xorl %%eax, %%eax");
    else if (v > 0 && v <= 0xffffffffL)
        emit_line("movl $%ld, %%eax", v);
    else if (fits32(v))
        emit_line("movq $%ld, %%rax", v);
    else
        emit_line("movabsq $%ld, %%rax", v);
}

static void load_float(Node *n)
{
    float f;
    double d;
    unsigned u;
    unsigned long v;
    unsigned short e;
    char b[16];

    if (n->type->kind == T_FLOAT) {
        f = (float)n->fnum;
        memcpy(&u, &f, 4);
        if (u == 0) {
            emit_line("xorps %%xmm0, %%xmm0");
            return;
        }
        emit_line("movl $%u, %%eax", u);
        emit_line("movd %%eax, %%xmm0");
    } else if (n->type->kind == T_DOUBLE) {
        d = (double)n->fnum;
        memcpy(&v, &d, 8);
        if (v == 0) {
            emit_line("xorps %%xmm0, %%xmm0");
            return;
        }
        emit_line("movabsq $%lu, %%rax", v);
        emit_line("movq %%rax, %%xmm0");
    } else {
        memcpy(b, &n->fnum, 10);
        memcpy(&v, b, 8);
        memcpy(&e, b + 8, 2);
        emit_line("movabsq $%lu, %%rax", v);
        scratch();
        emit_line("movq %%rax, (%%rsp)");
        emit_line("movw $%u, 8(%%rsp)", (unsigned)e);
        emit_line("fldt (%%rsp)");
        scratch_end();
    }
}

/* a in %st(1) and b in %st(0), or a in %xmm0 and b in %xmm1 */
static void gen_float_binary(Node *n)
{
    int k;
    char s;

    k = n->a->type->kind;
    if (k == T_LDOUBLE) {
        gen(n->a);
        emit_line("subq $16, %%rsp");
        emit_line("fstpt (%%rsp)");
        depth += 2;
        gen(n->b);
        emit_line("fldt (%%rsp)");
        emit_line("fxch %%st(1)");
        emit_line("addq $16, %%rsp");
        depth -= 2;
        switch (n->kind) {
        case N_ADD: emit_line("faddp"); return;
        case N_SUB: emit_line("fsubrp"); return;
        case N_MUL: emit_line("fmulp"); return;
        case N_DIV: emit_line("fdivrp"); return;
        }
        emit_line("fucomip %%st(1), %%st");
        emit_line("fstp %%st(0)");
    } else {
        s = k == T_FLOAT ? 's' : 'd';
        gen(n->a);
        push_fp();
        gen(n->b);
        emit_line("movaps %%xmm0, %%xmm1");
        pop_fp(0);
        switch (n->kind) {
        case N_ADD: emit_line("adds%c %%xmm1, %%xmm0", s); return;
        case N_SUB: emit_line("subs%c %%xmm1, %%xmm0", s); return;
        case N_MUL: emit_line("muls%c %%xmm1, %%xmm0", s); return;
        case N_DIV: emit_line("divs%c %%xmm1, %%xmm0", s); return;
        }
        emit_line("ucomis%c %%xmm0, %%xmm1", s);
    }
    /* the flags compare b with a; unordered sets ZF, PF and CF */
    switch (n->kind) {
    case N_LT: emit_line("seta %%al"); break;
    case N_LE: emit_line("setae %%al"); break;
    case N_EQ:
        emit_line("sete %%al");
        emit_line("setnp %%cl");
        emit_line("andb %%cl, %%al");
        break;
    case N_NE:
        emit_line("setne %%al");
        emit_line("setp %%cl");
        emit_line("orb %%cl, %%al");
        break;
    }
    emit_line("movzbl %%al, %%eax");
}

static int log2_of(long v)
{
    int i;

    if (v <= 0 || (v & (v - 1)))
        return -1;
    for (i = 0; v > 1; v >>= 1)
        i++;
    return i;
}

/* Evaluate a into %rax and make r an operand for b.  The left operand is
 * evaluated first: the language says so (language.md, section 5.7). */
static void two_operands(Node *a, Node *b, char *r)
{
    if (operand(b, r)) {
        gen(a);
        return;
    }
    gen(a);
    push();
    gen(b);
    emit_line("movq %%rax, %%rcx");
    pop("%rax");
    strcpy(r, is_quad(b->type) ? "%rcx" : "%ecx");
}

/* Compare; returns the condition code suffix that means true. */
static const char *compare(Node *n)
{
    Operand r;
    int w, u;

    two_operands(n->a, n->b, r);
    w = is_quad(n->a->type);
    u = is_unsigned(n->a->type);
    if (strcmp(r, "$0") == 0 && (n->kind == N_EQ || n->kind == N_NE))
        emit_line(w ? "testq %%rax, %%rax" : "testl %%eax, %%eax");
    else
        emit_line(w ? "cmpq %s, %%rax" : "cmpl %s, %%eax", r);
    switch (n->kind) {
    case N_LT: return u ? "b" : "l";
    case N_LE: return u ? "be" : "le";
    case N_EQ: return "e";
    }
    return "ne";
}

static const char *negated(const char *cc)
{
    static const char *const pairs[][2] = {
        {"b", "ae"}, {"l", "ge"}, {"be", "a"}, {"le", "g"}, {"e", "ne"},
        {"ne", "e"}
    };
    int i;

    for (i = 0; strcmp(pairs[i][0], cc) != 0; i++)
        ;
    return pairs[i][1];
}

static void gen_binary(Node *n)
{
    Operand r;
    const char *a, *cc;
    int w, u, k, by, done;
    char s;

    if (is_floating(n->a->type)) {
        gen_float_binary(n);
        return;
    }
    if (n->kind >= N_LT && n->kind <= N_NE) {
        cc = compare(n);
        emit_line("set%s %%al", cc);
        emit_line("movzbl %%al, %%eax");
        return;
    }
    w = is_quad(n->type);
    u = is_unsigned(n->type);
    s = w ? 'q' : 'l';
    a = w ? "%rax" : "%eax";
    k = n->b->kind == N_NUM ? log2_of(n->b->num) : -1;
    if (n->kind == N_SHL || n->kind == N_SHR) {
        two_operands(n->a, n->b, r);
        if (r[0] != '$') {
            if (r[0] != '%')
                emit_line("movl %s, %%ecx", r);
            strcpy(r, "%cl");
        }
        emit_line("%s%c %s, %s",
                  n->kind == N_SHL ? "shl" : u ? "shr" : "sar", s,
          r, a);
        return;
    }
    if (n->kind == N_MUL && k >= 0) {
        gen(n->a);
        if (k)
            emit_line("shl%c $%d, %s", s, k, a);
        return;
    }
    if (n->kind == N_DIV && u && k >= 0) {
        gen(n->a);
        if (k)
            emit_line("shr%c $%d, %s", s, k, a);
        return;
    }
    two_operands(n->a, n->b, r);
    switch (n->kind) {
    case N_ADD: emit_line("add%c %s, %s", s, r, a); break;
    case N_SUB: emit_line("sub%c %s, %s", s, r, a); break;
    case N_MUL: emit_line("imul%c %s, %s", s, r, a); break;
    case N_AND: emit_line("and%c %s, %s", s, r, a); break;
    case N_OR: emit_line("or%c %s, %s", s, r, a); break;
    case N_XOR: emit_line("xor%c %s, %s", s, r, a); break;
    case N_DIV:
    case N_MOD:
        if (r[0] != '%')
            emit_line("mov%c %s, %s", s, r, w ? "%rcx" : "%ecx");
        if (u) {
            emit_line("xorl %%edx, %%edx");
            emit_line("div%c %s", s, w ? "%rcx" : "%ecx");
        } else {
            /* the smallest number by -1 wraps: idiv would trap */
            by = new_label();
            done = new_label();
            emit_line("cmp%c $-1, %s", s, w ? "%rcx" : "%ecx");
            emit_line("jne .L%d", by);
            emit_line("neg%c %s", s, a);
            emit_line("xorl %%edx, %%edx");
            emit_line("jmp .L%d", done);
            emit_label(by);
            emit_line(w ? "cqto" : "cltd");
            emit_line("idiv%c %s", s, w ? "%rcx" : "%ecx");
            emit_label(done);
        }
        if (n->kind == N_MOD)
            emit_line("movq %%rdx, %%rax");
        break;
    }
}

/* Set the zero flag if the value of type t is zero. */
static void test_value(const Type *t)
{
    switch (t->kind) {
    case T_LDOUBLE:
        emit_line("fldz");
        emit_line("fucomip %%st(1), %%st");
        emit_line("fstp %%st(0)");
        break;
    case T_FLOAT:
        emit_line("xorps %%xmm1, %%xmm1");
        emit_line("ucomiss %%xmm1, %%xmm0");
        break;
    case T_DOUBLE:
        emit_line("xorps %%xmm1, %%xmm1");
        emit_line("ucomisd %%xmm1, %%xmm0");
        break;
    default:
        emit_line(is_quad(t) ? "testq %%rax, %%rax" : "testl %%eax, %%eax");
        return;
    }
    emit_line("setne %%al");
    emit_line("setp %%cl");
    emit_line("orb %%cl, %%al");              /* a NaN is not zero */
}

/* Jump to label if the truth value of n equals sense. */
static void branch(Node *n, int sense, int label)
{
    int skip;
    const char *cc;

    switch (n->kind) {
    case N_NUM:
        if ((n->num != 0) == sense)
            emit_line("jmp .L%d", label);
        return;
    case N_NOT:
        branch(n->a, !sense, label);
        return;
    case N_ANDAND:
    case N_OROR:
        if ((n->kind == N_OROR) == sense) {
            branch(n->a, sense, label);
            branch(n->b, sense, label);
        } else {
            skip = new_label();
            branch(n->a, !sense, skip);
            branch(n->b, sense, label);
            emit_label(skip);
        }
        return;
    case N_LT:
    case N_LE:
    case N_EQ:
    case N_NE:
        if (!is_floating(n->a->type)) {
            cc = compare(n);
            emit_line("j%s .L%d", sense ? cc : negated(cc), label);
            return;
        }
    }
    gen(n);
    test_value(n->type);
    emit_line("j%s .L%d", sense ? "ne" : "e", label);
}

/* ---- calls ---- */

static int merge(int a, int b)
{
    if (a == b || b == C_NONE)
        return a;
    if (a == C_NONE)
        return b;
    if (a == C_MEM || b == C_MEM)
        return C_MEM;
    if (a == C_INT || b == C_INT)
        return C_INT;
    return C_MEM;                     /* x87 mixed with SSE */
}

static void classify_part(const Type *t, long off, int *cls)
{
    Member *m;
    long i;
    int w;

    if (is_record(t)) {
        for (m = t->rec->members; m; m = m->next) {
            if (m->is_bits) {
                if (m->name) {
                    w = (int)((off + m->offset) * 8 + m->bit_off) / 64;
                    cls[w] = merge(cls[w], C_INT);
                }
            } else if ((off + m->offset) % type_align(m->type)) {
                cls[0] = C_MEM;           /* of a packed struct */
            } else {
                classify_part(m->type, off + m->offset, cls);
            }
        }
    } else if (is_vector(t)) {
        cls[0] = C_MEM;
    } else if (t->kind == T_ARRAY) {
        for (i = 0; i < t->len; i++)
            classify_part(t->base, off + i * type_size(t->base), cls);
    } else if (is_wide(t)) {
        cls[off / 8] = merge(cls[off / 8], C_INT);
        cls[off / 8 + 1] = merge(cls[off / 8 + 1], C_INT);
    } else if (t->kind == T_LDOUBLE) {
        cls[0] = merge(cls[0], C_X87);
        cls[1] = merge(cls[1], C_X87);
    } else {
        cls[off / 8] = merge(cls[off / 8], is_floating(t) ? C_SSE : C_INT);
    }
}

/* Classify a type by the ABI.  Returns the number of eightbytes; *gp and
 * *fp count registers.  C_MEM in cls[0] means memory. */
int classify(const Type *t, int *cls, int *gp, int *fp)
{
    int i, n;

    cls[0] = cls[1] = C_NONE;
    *gp = *fp = 0;
    if (is_vector(t)) {               /* all of it in one register */
        cls[0] = C_SSE;
        *fp = 1;
        return 1;
    }
    n = (int)((type_size(t) + 7) / 8);
    if (type_size(t) > 16) {
        cls[0] = C_MEM;
        return n;
    }
    classify_part(t, 0, cls);
    if (cls[0] == C_MEM || cls[1] == C_MEM
        || (cls[1] == C_X87 && cls[0] != C_X87)) {
        cls[0] = C_MEM;
        return n;
    }
    for (i = 0; i < n; i++) {
        if (cls[i] == C_NONE)
            cls[i] = C_SSE;           /* only padding */
        if (cls[i] == C_INT)
            ++*gp;
        else if (cls[i] == C_SSE)
            ++*fp;
    }
    return n;
}

/* Assign the next argument its place. */
void locate(const Type *t, ArgState *st, ArgLoc *loc)
{
    int gp, fp, n;
    long align;

    n = classify(t, loc->cls, &gp, &fp);
    if (loc->cls[0] != C_MEM && loc->cls[0] != C_X87
        && st->gp + gp <= 6 && st->fp + fp <= 8) {
        st->gp += gp;
        st->fp += fp;
        loc->n = n;
        return;
    }
    align = type_align(t) > 8 ? 16 : 8;
    st->stack = (st->stack + align - 1) / align * align;
    loc->n = 0;
    loc->off = st->stack;
    st->stack += (type_size(t) + 7) / 8 * 8;
}

/* Put a struct whose address is in %rax into its return registers. */
static void load_return(const Type *t)
{
    int cls[2], gp, fp, n, i;
    static const char *const regs[] = {"%rax", "%rdx"};

    if (is_vector(t)) {
        emit_line("movups (%%rax), %%xmm0");
        return;
    }
    n = classify(t, cls, &gp, &fp);
    if (cls[0] == C_MEM) {
        emit_line("movq %ld(%%rbp), %%rcx", hidden_ret);
        copy_bytes(type_size(t));
        emit_line("movq %ld(%%rbp), %%rax", hidden_ret);
        return;
    }
    if (cls[0] == C_X87) {
        emit_line("fldt (%%rax)");
        return;
    }
    /* not below the stack pointer, where an interrupt of a freestanding
     * program may write */
    emit_line("subq $16, %%rsp");
    emit_line("movq %%rsp, %%rcx");
    copy_bytes(type_size(t));
    gp = fp = 0;
    for (i = 0; i < n; i++)
        if (cls[i] == C_INT)
            emit_line("movq %d(%%rsp), %s", i * 8, regs[gp++]);
        else
            emit_line("movsd %d(%%rsp), %%xmm%d", i * 8, fp++);
    emit_line("addq $16, %%rsp");
}

/* Store a struct returned in registers to the frame at off. */
static void save_return(const Type *t, long off)
{
    int cls[2], gp, fp, n, i;
    static const char *const regs[] = {"%rax", "%rdx"};

    n = classify(t, cls, &gp, &fp);
    if (is_vector(t))
        emit_line("movups %%xmm0, %ld(%%rbp)", off);
    else if (cls[0] == C_X87)
        emit_line("fstpt %ld(%%rbp)", off);
    else if (cls[0] != C_MEM) {
        gp = fp = 0;
        for (i = 0; i < n; i++)
            if (cls[i] == C_INT)
                emit_line("movq %s, %ld(%%rbp)", regs[gp++], off + i * 8);
            else
                emit_line("movsd %%xmm%d, %ld(%%rbp)", fp++, off + i * 8);
    }
    emit_line("leaq %ld(%%rbp), %%rax", off);
}

int returns_in_memory(const Type *t)
{
    int cls[2], gp, fp;

    if (!is_object(t))
        return 0;
    classify(t, cls, &gp, &fp);
    return cls[0] == C_MEM;
}

/* One instruction on vectors: see vector.c.  A vector goes through %xmm0,
 * and the second one through %xmm1. */
static void gen_packed(Node *n)
{
    const Packed *p;
    const char *from, *to;

    p = packed_op(n->num);
    gen(n->a);
    if (is_vector(n->a->type))
        emit_line("movups (%%rax), %%xmm0");
    if (n->b) {
        push_vector();
        gen(n->b);
        if (is_vector(n->b->type))
            emit_line("movups (%%rax), %%xmm1");
        else
            emit_line("movaps %%xmm0, %%xmm1");
        pop_vector(0);
    }
    from = is_integer(n->a->type) ? is_quad(n->a->type) ? "%rax" : "%eax"
        : "%xmm0";
    to = is_integer(n->type) ? is_quad(n->type) ? "%rax" : "%eax" : "%xmm0";
    emit("\t%s ", p->name);
    if (p->form == PK_SELF || (p->form & PK_IMM))
        emit("$%ld, ", n->num >> 8);
    if ((p->form & ~PK_IMM) == PK_TWO)
        emit("%%xmm1, ");
    else if (p->form != PK_SELF)
        emit("%s, ", from);
    emit("%s\n", to);
    if (is_vector(n->type)) {
        emit_line("movups %%xmm0, %ld(%%rbp)", n->sym->offset);
        emit_line("leaq %ld(%%rbp), %%rax", n->sym->offset);
    }
}

/* The stack is aligned as for a call. */
static void gen_asm(Node *n)
{
    const Asm *a;
    Node *arg;
    Operand m;
    int k, count, reg[NHARD], pushed, start;
    static const char preserved[] = {RBX, R12, R13, R14, R15};
    int saved[5];

    a = n->text;
    start = depth;
    count = asm_changes(a, reg);
    pushed = 0;
    while (count > 0)
        if (reg[--count] < NHARD
            && memchr(preserved, reg[count], sizeof preserved))
            saved[pushed++] = reg[count];
    for (k = 0; k < pushed; k++)
        emit_line("pushq %s", reg_names[3][saved[k]]);
    depth += pushed;
    if (depth % 2) {
        emit_line("subq $8, %%rsp");
        depth++;
    }
    for (arg = n->b; arg; arg = arg->next) {
        gen(arg);
        if (is_vector(arg->type))
            emit_line("movups (%%rax), %%xmm0");
        if (is_floating(arg->type) || is_vector(arg->type))
            push_vector();
        else
            push();
    }
    for (k = a->nin - 1; k >= 0; k--)
        if (a->in[k] >= XMM0)
            pop_vector(a->in[k] - XMM0);
        else
            pop(reg_names[3][a->in[k]]);
    emit_asm(a);
    for (k = 0; k < a->nout; k++) {
        sprintf(m, "%ld(%%rbp)", a->to[k]->offset);
        count = (int)type_size(a->to[k]->type);
        if (a->out[k] >= XMM0)
            emit_line("%s %%xmm%d, %s", count == 4 ? "movss"
                      : count == 8 ? "movsd" : "movups",
                      a->out[k] - XMM0, m);
        else
            emit_line("mov%c %s, %s", "?bw?l???q"[count],
                      reg_names[count == 1 ? 0 : count == 2 ? 1
                                : count == 4 ? 2 : 3][a->out[k]], m);
    }
    if (depth - start > pushed)
        emit_line("addq $8, %%rsp");
    for (k = pushed - 1; k >= 0; k--)
        emit_line("popq %s", reg_names[3][saved[k]]);
    depth = start;
}

static void gen_call(Node *n)
{
    ArgState st;
    ArgLoc *locs;
    Node *a, **args, *fn;
    Type *ft;
    int count, i, j, gp, fp, g, f, hidden, direct, base, *first_gp, *first_fp;
    long area, size;
    Operand m;

    count = 0;
    for (a = n->b; a; a = a->next)
        count++;
    locs = xalloc((size_t)(count + 1) * sizeof *locs);
    args = xalloc((size_t)(count + 1) * sizeof *args);
    first_gp = xalloc((size_t)(count + 1) * sizeof *first_gp);
    first_fp = xalloc((size_t)(count + 1) * sizeof *first_fp);
    hidden = returns_in_memory(n->type);
    st.gp = hidden;
    st.fp = 0;
    st.stack = 0;
    for (a = n->b, i = 0; a; a = a->next, i++) {
        args[i] = a;
        locate(a->type, &st, &locs[i]);
    }
    fn = n->a;
    ft = fn->type->base;
    direct = fn->kind == N_ADDR && fn->a->kind == N_VAR
        && fn->a->sym->kind == S_FUNC;
    /* the function first, then the arguments from left to right */
    if (!direct) {
        gen(fn);
        push();
    }
    area = st.stack;
    if ((depth + area / 8) % 2)
        area += 8;
    if (area)
        emit_line("subq $%ld, %%rsp", area);
    depth += (int)(area / 8);
    /* the arguments from left to right: those for the stack go there, those
     * for registers wait above them */
    base = depth;
    for (i = 0; i < count; i++) {
        gen(args[i]);
        if (locs[i].n) {
            if (is_vector(args[i]->type)) {
                emit_line("movups (%%rax), %%xmm0");
                push_vector();
            } else if (is_object(args[i]->type)) {
                size = type_size(args[i]->type);
                emit_line("subq $%ld, %%rsp", (size + 7) / 8 * 8);
                depth += (int)((size + 7) / 8);
                emit_line("movq %%rsp, %%rcx");
                copy_bytes(size);
            } else if (is_floating(args[i]->type)) {
                push_fp();
            } else {
                push();
            }
            continue;
        }
        sprintf(m, "%ld(%%rsp)", locs[i].off + 8L * (depth - base));
        if (is_object(args[i]->type)) {
            emit_line("leaq %s, %%rcx", m);
            copy_bytes(type_size(args[i]->type));
        } else if (is_floating(args[i]->type)) {
            if (args[i]->type->kind == T_LDOUBLE)
                emit_line("fstpt %s", m);
            else
                store(args[i]->type, m);
        } else {
            emit_line("movq %%rax, %s", m);
        }
    }
    gp = fp = 0;
    if (hidden)
        emit_line("leaq %ld(%%rbp), %s", n->sym->offset, arg64[gp++]);
    /* the last one is on top; the registers are counted from the first */
    for (i = 0; i < count; i++) {
        first_gp[i] = gp;
        first_fp[i] = fp;
        for (j = 0; j < locs[i].n; j++)
            if (locs[i].cls[j] == C_INT)
                gp++;
            else
                fp++;
    }
    for (i = count - 1; i >= 0; i--) {
        g = first_gp[i];
        f = first_fp[i];
        for (j = 0; j < locs[i].n; j++)
            if (locs[i].cls[j] == C_INT)
                pop(arg64[g++]);
            else if (is_vector(args[i]->type))
                pop_vector(f++);
            else
                pop_fp(f++);
    }
    if (ft->variadic)
        emit_line("movl $%d, %%eax", fp);
    if (direct) {
        mention(fn->a->sym);
        emit_line("call %s", fn->a->sym->label);
    } else {
        emit_line("call *%ld(%%rsp)", area);
        area += 8;
    }
    if (area)
        emit_line("addq $%ld, %%rsp", area);
    depth -= (int)(area / 8);
    if (is_object(n->type))
        save_return(n->type, n->sym->offset);
    else
        extend(n->type);
}

static void gen_va_start(Node *n)
{
    gen(n->a);
    emit_line("movl $%d, (%%rax)", named_gp * 8);
    emit_line("movl $%d, 4(%%rax)", 48 + named_fp * 16);
    emit_line("leaq %ld(%%rbp), %%rcx", 16 + named_stack);
    emit_line("movq %%rcx, 8(%%rax)");
    emit_line("leaq %ld(%%rbp), %%rcx", save_area);
    emit_line("movq %%rcx, 16(%%rax)");
}

/* Leaves the address of the next argument in %rax. */
static void gen_va_arg(Node *n)
{
    Type *t;
    int cls[2], gp, fp, k, i, stack, done;

    t = n->type->base;
    gen(n->a);
    emit_line("movq %%rax, %%rdx");
    k = classify(t, cls, &gp, &fp);
    stack = new_label();
    done = new_label();
    if (cls[0] != C_MEM && cls[0] != C_X87) {
        if (gp) {
            emit_line("cmpl $%d, (%%rdx)", 48 - gp * 8);
            emit_line("ja .L%d", stack);
        }
        if (fp) {
            emit_line("cmpl $%d, 4(%%rdx)", 176 - fp * 16);
            emit_line("ja .L%d", stack);
        }
        for (i = 0; i < k; i++) {
            emit_line("movl %s(%%rdx), %%eax", cls[i] == C_INT ? "" : "4");
            emit_line("addq 16(%%rdx), %%rax");
            emit_line("addl $%d, %s(%%rdx)", cls[i] == C_INT ? 8 : 16,
              cls[i] == C_INT ? "" : "4");
            if (n->sym) {
                emit_line("movq (%%rax), %%rcx");
                emit_line("movq %%rcx, %ld(%%rbp)", n->sym->offset + i * 8);
            }
        }
        if (n->sym)
            emit_line("leaq %ld(%%rbp), %%rax", n->sym->offset);
        emit_line("jmp .L%d", done);
    }
    emit_label(stack);
    emit_line("movq 8(%%rdx), %%rax");
    if (type_align(t) > 8) {
        emit_line("addq $15, %%rax");
        emit_line("andq $-16, %%rax");
    }
    emit_line("leaq %ld(%%rax), %%rcx", (type_size(t) + 7) / 8 * 8);
    emit_line("movq %%rcx, 8(%%rdx)");
    emit_label(done);
}

/* ---- expressions ---- */

/* Evaluate for side effects only. */
static void gen_void(Node *n)
{
    gen(n);
    if (n->type->kind == T_LDOUBLE)
        emit_line("fstp %%st(0)");
}

static void gen(Node *n)
{
    Operand m;
    int l1, l2, k;

    switch (n->kind) {
    case N_NUM:
        load_int(n->num, n->type);
        return;
    case N_FNUM:
        load_float(n);
        return;
    case N_VAR:
    case N_DEREF:
        address(n, m);
        load(n->type, m);
        return;
    case N_MEMBER:
        address(n, m);
        if (n->mem->is_bits) {
            k = (int)type_size(n->type);
            emit_line(k == 1 ? "movzbl %s, %%eax" : k == 2
                      ? "movzwl %s, %%eax" : k == 4 ? "movl %s, %%eax"
                      : "movq %s, %%rax", m);
            extend_bits(n->mem, n->type, n->mem->bit_off);
        } else {
            load(n->type, m);
        }
        return;
    case N_ADDR:
        load_address(n->a);
        return;
    case N_CAST:
        gen(n->a);
        convert(n->a->type, n->type);
        return;
    case N_NEG:
        gen(n->a);
        switch (n->type->kind) {
        case T_FLOAT:
            emit_line("movl $0x80000000, %%eax");
            emit_line("movd %%eax, %%xmm1");
            emit_line("xorps %%xmm1, %%xmm0");
            break;
        case T_DOUBLE:
            emit_line("movabsq $0x8000000000000000, %%rax");
            emit_line("movq %%rax, %%xmm1");
            emit_line("xorps %%xmm1, %%xmm0");
            break;
        case T_LDOUBLE: emit_line("fchs"); break;
        default:
            emit_line(is_quad(n->type) ? "negq %%rax" : "negl %%eax");
        }
        return;
    case N_BITNOT:
        gen(n->a);
        emit_line("notq %%rax");
        return;
    case N_NOT:
    case N_ANDAND:
    case N_OROR:
        l1 = new_label();
        l2 = new_label();
        branch(n, 0, l1);
        emit_line("movl $1, %%eax");
        emit_line("jmp .L%d", l2);
        emit_label(l1);
        emit_line("xorl %%eax, %%eax");
        emit_label(l2);
        return;
    case N_COND:
        l1 = new_label();
        l2 = new_label();
        branch(n->a, 0, l1);
        gen(n->b);
        emit_line("jmp .L%d", l2);
        emit_label(l1);
        gen(n->c);
        emit_label(l2);
        return;
    case N_COMMA:
        gen_void(n->a);
        gen(n->b);
        return;
    case N_ASSIGN:
        gen_assign(n);
        return;
    case N_PAIR:
        if (n->a)
            gen_void(n->a);
        gen(n->b);
        emit_line("movq %%rax, %ld(%%rbp)", n->sym->offset);
        gen(n->c);
        emit_line("movq %%rax, %ld(%%rbp)", n->sym->offset + 8);
        emit_line("leaq %ld(%%rbp), %%rax", n->sym->offset);
        return;
    case N_PACKED:
        gen_packed(n);
        return;
    case N_ASM:
        gen_asm(n);
        return;
    case N_CALL:
        gen_call(n);
        return;
    case N_VASTART:
        gen_va_start(n);
        return;
    case N_VAARG:
        gen_va_arg(n);
        return;
    }
    gen_binary(n);
}

/* ---- statements ---- */

static void gen_switch(Node *n)
{
    struct Case *c;
    int w;

    gen(n->a);
    w = is_quad(n->a->type);
    for (c = n->cases; c; c = c->next) {
        if (!w) {
            emit_line("cmpl $%d, %%eax", (int)c->value);
        } else if (fits32(c->value)) {
            emit_line("cmpq $%ld, %%rax", c->value);
        } else {
            emit_line("movabsq $%ld, %%rcx", c->value);
            emit_line("cmpq %%rcx, %%rax");
        }
        emit_line("je .L%d", c->label);
    }
    emit_line("jmp .L%d", n->label ? n->label : n->brk);
}

static void gen_stmt(Node *n)
{
    int l1, l2;

    if (n->kind != N_BLOCK)
        debug_line(n->tok);
    switch (n->kind) {
    case N_EXPR:
        gen_void(n->a);
        break;
    case N_BLOCK:
        {
            Node *s;

            l1 = debug_block(n, 0);
            for (s = n->a; s; s = s->next)
                gen_stmt(s);
            debug_block(n, l1);
        }
        break;
    case N_IF:
        l1 = new_label();
        branch(n->a, 0, l1);
        gen_stmt(n->b);
        if (n->c) {
            l2 = new_label();
            emit_line("jmp .L%d", l2);
            emit_label(l1);
            gen_stmt(n->c);
            emit_label(l2);
        } else {
            emit_label(l1);
        }
        break;
    case N_LOOP:
        l1 = new_label();
        if (!n->post && n->a)
            branch(n->a, 0, n->brk);
        emit_label(l1);
        gen_stmt(n->c);
        emit_label(n->cont);
        if (n->b) {
            debug_line(n->b->tok);
            gen_void(n->b);
        }
        if (n->a)
            debug_line(n->a->tok);
        if (n->a)
            branch(n->a, 1, l1);
        else
            emit_line("jmp .L%d", l1);
        emit_label(n->brk);
        break;
    case N_SWITCH:
        gen_switch(n);
        gen_stmt(n->b);
        emit_label(n->brk);
        break;
    case N_LABEL:
        emit_label(n->label);
        break;
    case N_JUMP:
        emit_line("jmp .L%d", n->label);
        break;
    case N_RETURN:
        if (n->a) {
            gen(n->a);
            if (is_object(n->a->type))
                load_return(n->a->type);
        }
        emit_line("jmp .L%d", ret_label);
        break;
    }
}

/* ---- functions ---- */

static void spill_params(Func *f)
{
    ArgState st;
    ArgLoc loc;
    Param *p;
    Sym *s;
    Type *t;
    int i, j, gp, fp;
    Operand m;

    st.gp = returns_in_memory(f->sym->type->base);
    st.fp = 0;
    st.stack = 0;
    if (st.gp)
        emit_line("movq %%rdi, %ld(%%rbp)", hidden_ret);
    for (p = f->params, i = 0; p; p = p->next, i++) {
        s = f->param_syms[i];
        t = p->type;
        gp = st.gp;
        fp = st.fp;
        locate(t, &st, &loc);
        if (!loc.n) {
            s->offset = loc.off + 16;
            continue;
        }
        if (is_vector(t)) {
            emit_line("movups %%xmm%d, %ld(%%rbp)", fp, s->offset);
        } else if (is_object(t) || type_size(t) == 8) {
            for (j = 0; j < loc.n; j++)
                if (loc.cls[j] == C_INT)
                    emit_line("movq %s, %ld(%%rbp)", arg64[gp++],
                      s->offset + j * 8);
                else
                    emit_line("movsd %%xmm%d, %ld(%%rbp)", fp++,
                      s->offset + j * 8);
        } else if (t->kind == T_FLOAT) {
            emit_line("movss %%xmm%d, %ld(%%rbp)", fp, s->offset);
        } else {
            emit_line("movq %s, %%rax", arg64[gp]);
            sprintf(m, "%ld(%%rbp)", s->offset);
            store(t, m);
        }
    }
    named_gp = st.gp;
    named_fp = st.fp;
    named_stack = st.stack;
}

static void simple_function(Func *f)
{
    int i, skip;
    Sym *s;

    s = f->sym;
    depth = 0;
    ret_label = new_label();
    f->frame = (f->frame + 15) / 16 * 16;
    if (returns_in_memory(s->type->base)) {
        f->frame += 16;
        hidden_ret = -f->frame;
    }
    if (s->type->variadic) {
        f->frame += 176;
        save_area = -f->frame;
    }
    debug_function(f, 1);
    function_header(s, 1);
    place_frame(-1L, -1);
    debug_start(f);
    emit_line("pushq %%rbp");
    debug_frame(16L, 7, 6);
    emit_line("movq %%rsp, %%rbp");
    debug_frame(16L, 6, -1);
    if (f->frame)
        make_frame(f->frame);
    if (s->type->variadic) {
        for (i = 0; i < 6; i++)
            emit_line("movq %s, %ld(%%rbp)", arg64[i], save_area + i * 8);
        skip = new_label();
        emit_line("testb %%al, %%al");
        emit_line("je .L%d", skip);
        for (i = 0; i < 8; i++)
            emit_line("movups %%xmm%d, %ld(%%rbp)", i,
                      save_area + 48 + i * 16);
        emit_label(skip);
    }
    spill_params(f);
    gen_stmt(f->body);
    if (s->is_main)
        emit_line("xorl %%eax, %%eax");
    emit_label(ret_label);
    debug_line(f->end);
    emit_line("leave");
    debug_frame(8L, 7, -1);
    emit_line("ret");
    debug_code_end();
    function_end(s);
}

/* Each function and each object has sections of its own, named after it,
 * so that the linker can leave out what nothing uses.  This goes on in the
 * code of the function s, or in the tables that belong to it. */
void function_section(const Sym *s, int tables)
{
    if (tables)
        emit("\t.section .rodata.%s,\"a\",@progbits\n", s->label);
    else
        emit("\t.section .text.%s,\"ax\",@progbits\n", s->label);
}

/* The start of a function, whose address is a multiple of `align`. */
void function_header(Sym *s, int align)
{
    function_section(s, 0);
    if (align > 1)
        emit("\t.align %d\n", align);
    if (!s->is_static)
        emit("\t.globl %s\n", s->label);
    emit("\t.type %s, @function\n%s:\n", s->label, s->label);
}

void function_end(Sym *s)
{
    emit("\t.size %s, .-%s\n", s->label, s->label);
}

void gen_function(Func *f)
{
    FnText *t;

    if (check_only)
        return;                       /* all messages come before this */
    if (f->sym->foreign) {
        compile_function(f);          /* only to be expanded */
        return;
    }
    t = xalloc(sizeof *t);
    t->sym = f->sym;
    *functions_end = t;
    functions_end = &t->next;
    cur_text = t;
    out = &t->text;
    place_file = NULL;
    place_line = 0;
    if (!opt_level || !compile_function(f))
        simple_function(f);
    t->debug = debug_end();
    cur_text = NULL;
    out = unit;
}

/* Output the functions that are global or that something needs. */
static void put_functions(void)
{
    FnText *f, **todo;
    Sym *s;
    int k, n, count;

    /* what a function that is put out needs is put out too, and so on */
    count = 0;
    for (f = functions; f; f = f->next) {
        f->sym->text = f;
        count++;
    }
    todo = xalloc((size_t)(count + 1) * sizeof *todo);
    n = 0;
    for (f = functions; f; f = f->next)
        if (!f->sym->is_static || f->sym->needed) {
            f->queued = 1;
            todo[n++] = f;
        }
    while (n > 0) {
        f = todo[--n];
        for (k = 0; k < f->nneeds; k++) {
            s = f->needs[k];
            s->needed = 1;
            if (s->text && !s->text->queued) {
                s->text->queued = 1;
                todo[n++] = s->text;
            }
        }
        f->nneeds = 0;
    }
    for (f = functions; f; f = f->next) {
        if (!f->sym->is_static || f->sym->needed || !opt_level) {
            buf_put(out, f->text.p, f->text.len);
            if (f->places.len) {
                emit("\t.section .rinka.lines.%s,\"a\",@progbits\n"
                     "\t.align 4\n", f->sym->label);
                buf_put(out, f->places.p, f->places.len);
            }
            debug_keep(f->debug);
        }
        free(f->text.p);
        free(f->places.p);
    }
}

/* ---- data ---- */

static int by_offset(const void *a, const void *b)
{
    const Reloc *p, *q;

    p = *(const Reloc *const *)a;
    q = *(const Reloc *const *)b;
    return p->offset < q->offset ? -1 : p->offset > q->offset;
}

static void put_bytes(const char *p, long n)
{
    long i, run;

    for (i = 0; i < n;) {
        for (run = 0; i + run < n && p[i + run] == 0; run++)
            ;
        if (run >= 8 || (run > 0 && i + run == n)) {
            emit_line(".zero %ld", run);
            i += run;
            continue;
        }
        emit("\t.byte ");
        for (run = 0; i < n && run < 16; run++, i++) {
            if (run && i + 8 <= n && memcmp(p + i, "\0\0\0\0\0\0\0", 8) == 0)
                break;
            emit(run ? ",%d" : "%d", (unsigned char)p[i]);
        }
        buf_putc(out, '\n');
    }
}

static void gen_object(Sym *s)
{
    Data *d;
    Reloc *r, **v;
    long size, pos;
    int n, i, align;
    const Type *t;

    size = type_size(s->type);
    align = type_align(s->type);
    if (size >= 16 && align < 16)
        align = 16;
    if (align < s->align)
        align = s->align;
    d = s->data;
    for (t = s->type; t->kind == T_ARRAY; t = t->base)
        ;
    if (s->is_tls)
        emit_line(d ? ".section .tdata,\"awT\",@progbits"
                  : ".section .tbss,\"awT\",@nobits");
    else if (!d)
        emit_line(".section .bss.%s,\"aw\",@nobits", s->label);
    else if (s->is_string || (t->quals & (Q_CONST | Q_VOLATILE)) == Q_CONST)
        emit_line(".section .rodata.%s,\"a\",@progbits", s->label);
    else
        emit_line(".section .data.%s,\"aw\",@progbits", s->label);
    if (!s->is_static)
        emit_line(".globl %s", s->label);
    emit_line(".align %d", align);
    emit_line(".type %s, @object", s->label);
    emit_line(".size %s, %ld", s->label, size);
    emit("%s:\n", s->label);
    pos = 0;
    if (d) {
        n = 0;
        for (r = d->relocs; r; r = r->next)
            n++;
        v = xalloc((size_t)(n + 1) * sizeof *v);
        for (i = 0, r = d->relocs; r; r = r->next)
            v[i++] = r;
        qsort(v, (size_t)n, sizeof *v, by_offset);
        for (i = 0; i < n; i++) {
            put_bytes(d->p + pos, v[i]->offset - pos);
            mention(v[i]->sym);
            emit_line(".quad %s%+ld", v[i]->sym->label, v[i]->addend);
            pos = v[i]->offset + 8;
        }
        put_bytes(d->p + pos, d->len - pos);
        pos = d->len;
    }
    if (size > pos)
        emit_line(".zero %ld", size - pos);
}

void gen_begin(Buf *b)
{
    unit = out = b;
    functions = NULL;
    functions_end = &functions;
}

void gen_end(const char *root)
{
    Sym *s;

    for (s = statics; s; s = s->next) {
        if (s->foreign || s->type->kind == T_FUNC
            || (!s->defined && !s->tentative))
            continue;
        if (s->is_static && !s->referenced)
            continue;
        gen_object(s);
        debug_object(s);
    }
    generate_literals();
    put_functions();
    put_places();
    debug_finish(root);
    emit_line(".section .note.GNU-stack,\"\",@progbits");
}
