/* debug.c - what debuggers want to know (option -g), as DWARF 4.
 *
 * All of it is written as data, so that the assembler and the linker only
 * have to put sections together.  What belongs to a function is collected
 * with its text, because a function that nothing needs is left out:
 *
 *   .debug_line    which line of the source an address comes from
 *   .debug_info    functions, blocks, variables and types
 *   .debug_frame   how to find the caller's registers
 *
 * The code itself is the same with and without -g, except that -g asks for
 * simple code, in which each variable stays in one place in the frame. */
#include <stdlib.h>
#include <string.h>
#include "cc.h"

int opt_debug;

struct FnDebug {
    Buf line, info, frame;
    int end;                  /* labels: after the function, */
    int frame_end;            /* and after its entry in .debug_frame */
};

typedef struct FileName {
    const char *name;
    struct FileName *next;
} FileName;

typedef struct DebugType {
    Type *type;
    int of;                   /* id of what it is made of */
    int id;
    struct DebugType *same;   /* others with this hash value */
    struct DebugType *next;
} DebugType;

static struct FnDebug *cur;
static FileName *files, **files_end = &files;
static DebugType *types, **types_end = &types, *table[256];
static int ntypes;
static Buf objects;           /* entries of variables outside functions */

/* the state of the line table and of the frame description */
static const char *row_file;
static int row_line, row_label, row_number;
static int frame_label;

/* ---- numbers, names, attributes ---- */

static void uleb(unsigned long v)
{
    for (; v >= 128; v >>= 7)
        emit_line(".byte %d", (int)(v & 127) | 128);
    emit_line(".byte %d", (int)v);
}

static void sleb(long v)
{
    long low;

    for (;;) {
        low = v & 127;
        v = v < 0 ? ~(~v >> 7) : v >> 7;
        if ((v == 0 && !(low & 64)) || (v == -1 && (low & 64)))
            break;
        emit_line(".byte %d", (int)low | 128);
    }
    emit_line(".byte %d", (int)low);
}

static int sleb_size(long v)
{
    int n;

    for (n = 1; v < -64 || v > 63; n++)
        v = v < 0 ? ~(~v >> 7) : v >> 7;
    return n;
}

static void text(const char *s)
{
    emit("\t.string \"");
    for (; *s; s++) {
        if (*s == '"' || *s == '\\')
            emit("\\");
        emit("%c", *s);
    }
    emit("\"\n");
}

/* The number of a file in the line table. */
static int file_number(const char *name)
{
    FileName *f;
    int n;

    n = 1;
    for (f = files; f; f = f->next, n++)
        if (f->name == name || strcmp(f->name, name) == 0)
            return n;
    f = xalloc(sizeof *f);
    f->name = name;
    *files_end = f;
    files_end = &f->next;
    return n;
}

enum {
    A_END, A_UNIT, A_FN, A_FN_VOID, A_PARAM, A_PARAM_GONE, A_VAR, A_VAR_GONE,
    A_BLOCK, A_BASE, A_PTR, A_PTR_VOID, A_CONST, A_CONST_VOID, A_VOLATILE,
    A_VOLATILE_VOID, A_ARRAY, A_RANGE, A_NO_RANGE, A_STRUCT, A_UNION,
    A_STRUCT_ANON, A_UNION_ANON, A_INCOMPLETE, A_MEMBER, A_BITS, A_NAMELESS,
    A_ENUM, A_ENUM_ANON, A_VALUE, A_FN_TYPE, A_FN_TYPE_VOID, A_ARG, A_MORE,
    A_OBJECT
};

/* tag, whether it has children, and pairs of attribute and form, in the
 * order of the names above */
static const unsigned char abbreviations[] = {
    0x11, 1, 0x25, 8, 0x13, 11, 0x03, 8, 0x1b, 8, 0x11, 1, 0x12, 7, 0x10, 23,
    0, 0,
    0x2e, 1, 0x3f, 12, 0x03, 8, 0x3a, 15, 0x3b, 15, 0x27, 25, 0x11, 1,
    0x12, 7, 0x40, 24, 0x49, 19, 0, 0,
    0x2e, 1, 0x3f, 12, 0x03, 8, 0x3a, 15, 0x3b, 15, 0x27, 25, 0x11, 1,
    0x12, 7, 0x40, 24, 0, 0,
    0x05, 0, 0x03, 8, 0x3a, 15, 0x3b, 15, 0x49, 19, 0x02, 24, 0, 0,
    0x05, 0, 0x03, 8, 0x3a, 15, 0x3b, 15, 0x49, 19, 0, 0,
    0x34, 0, 0x03, 8, 0x3a, 15, 0x3b, 15, 0x49, 19, 0x02, 24, 0, 0,
    0x34, 0, 0x03, 8, 0x3a, 15, 0x3b, 15, 0x49, 19, 0, 0,
    0x0b, 1, 0x11, 1, 0x12, 7, 0, 0,
    0x24, 0, 0x03, 8, 0x3e, 11, 0x0b, 11, 0, 0,
    0x0f, 0, 0x0b, 11, 0x49, 19, 0, 0,
    0x0f, 0, 0x0b, 11, 0, 0,
    0x26, 0, 0x49, 19, 0, 0,
    0x26, 0, 0, 0,
    0x35, 0, 0x49, 19, 0, 0,
    0x35, 0, 0, 0,
    0x01, 1, 0x49, 19, 0, 0,
    0x21, 0, 0x37, 7, 0, 0,
    0x21, 0, 0, 0,
    0x13, 1, 0x03, 8, 0x0b, 15, 0, 0,
    0x17, 1, 0x03, 8, 0x0b, 15, 0, 0,
    0x13, 1, 0x0b, 15, 0, 0,
    0x17, 1, 0x0b, 15, 0, 0,
    0x13, 0, 0x03, 8, 0x3c, 25, 0, 0,
    0x0d, 0, 0x03, 8, 0x49, 19, 0x38, 15, 0, 0,
    0x0d, 0, 0x03, 8, 0x49, 19, 0x0d, 11, 0x6b, 15, 0, 0,
    0x0d, 0, 0x49, 19, 0x38, 15, 0, 0,
    0x04, 1, 0x03, 8, 0x0b, 11, 0, 0,
    0x04, 1, 0x0b, 11, 0, 0,
    0x28, 0, 0x03, 8, 0x1c, 13, 0, 0,
    0x15, 1, 0x27, 25, 0x49, 19, 0, 0,
    0x15, 1, 0x27, 25, 0, 0,
    0x05, 0, 0x49, 19, 0, 0,
    0x18, 0, 0, 0,
    0x34, 0, 0x03, 8, 0x3a, 15, 0x3b, 15, 0x49, 19, 0x3f, 12, 0x02, 24, 0, 0
};

static void put_abbreviations(void)
{
    size_t i;
    int code;

    emit_line(".section .debug_abbrev,\"\",@progbits");
    emit(".Labbrev:\n");
    code = 1;
    for (i = 0; i < sizeof abbreviations;) {
        emit_line(".byte %d,%d,%d", code++, abbreviations[i],
                  abbreviations[i + 1]);
        i += 2;
        do
            emit_line(".byte %d,%d", abbreviations[i], abbreviations[i + 1]);
        while (i += 2, abbreviations[i - 2]);
    }
    emit_line(".byte 0");
}

/* ---- types ---- */

static int type_id(Type *t)
{
    DebugType *d, **list;
    int of;

    if (t->kind == T_VOID && !t->quals)
        return 0;
    if (t->quals)
        of = type_id(unqual(t));
    else
        of = t->kind == T_PTR || t->kind == T_ARRAY || is_vector(t)
            ? type_id(t->base) : 0;
    list = &table[(unsigned)(t->kind + t->quals * 32 + of * 7
                             + (is_record(t) ? t->rec->size * 13 : 0)) & 255];
    for (d = *list; d; d = d->same)
        if (d->type->kind == t->kind && d->type->quals == t->quals
            && d->of == of
            && (t->quals
                || (is_record(t) ? d->type->rec == t->rec
                    : t->kind == T_FUNC ? d->type == t
                    : t->kind == T_ARRAY ? d->type->len == t->len
                    : t->kind == T_PTR || d->type->en == t->en)))
            return d->id;
    d = xalloc(sizeof *d);
    d->type = t;
    d->of = of;
    d->id = ++ntypes;
    d->same = *list;
    *list = d;
    *types_end = d;
    types_end = &d->next;
    return d->id;
}

static void put_reference(int id)
{
    emit_line(".long .Ltype%d-.Lunit", id);
}

static void put_record(Type *t)
{
    Member *m;
    Record *r;

    r = t->rec;
    if (!r->complete) {
        uleb((unsigned long)A_INCOMPLETE);
        text(r->tag ? plain_name(r->tag)->s : "");
        return;
    }
    if (r->tag) {
        uleb((unsigned long)(t->kind == T_STRUCT ? A_STRUCT : A_UNION));
        text(plain_name(r->tag)->s);
    } else {
        uleb((unsigned long)(t->kind == T_STRUCT ? A_STRUCT_ANON
                             : A_UNION_ANON));
    }
    uleb((unsigned long)r->size);
    for (m = r->members; m; m = m->next) {
        if (!m->name && m->is_bits)
            continue;
        uleb((unsigned long)(!m->name ? A_NAMELESS : m->is_bits ? A_BITS
                             : A_MEMBER));
        if (m->name)
            text(m->name->s);
        put_reference(type_id(m->type));
        if (m->is_bits) {
            emit_line(".byte %d", m->bit_width);
            uleb((unsigned long)(m->offset * 8 + m->bit_off));
        } else {
            uleb((unsigned long)m->offset);
        }
    }
    uleb((unsigned long)A_END);
}

static void put_enum(Type *t)
{
    EnumConst *c;

    uleb((unsigned long)A_ENUM);
    text(plain_name(t->en->tag)->s);
    emit_line(".byte 4");
    for (c = t->en->consts; c; c = c->next) {
        uleb((unsigned long)A_VALUE);
        text(c->sym->name->s);
        sleb(c->sym->value);
    }
    uleb((unsigned long)A_END);
}

static void put_function_type(Type *t)
{
    Param *q;
    int id;

    id = type_id(t->base);
    uleb((unsigned long)(id ? A_FN_TYPE : A_FN_TYPE_VOID));
    if (id)
        put_reference(id);
    for (q = t->params; q; q = q->next) {
        uleb((unsigned long)A_ARG);
        put_reference(type_id(q->type));
    }
    if (t->variadic)
        uleb((unsigned long)A_MORE);
    uleb((unsigned long)A_END);
}

static void put_type(DebugType *d)
{
    Type *t;
    int encoding;

    t = d->type;
    emit(".Ltype%d:\n", d->id);
    if (t->quals) {
        encoding = t->quals & Q_CONST ? A_CONST : A_VOLATILE;
        uleb((unsigned long)(encoding + !d->of));
        if (d->of)
            put_reference(d->of);
    } else if (t->kind == T_PTR) {
        uleb((unsigned long)(d->of ? A_PTR : A_PTR_VOID));
        emit_line(".byte 8");
        if (d->of)
            put_reference(d->of);
    } else if (t->kind == T_ARRAY || is_vector(t)) {
        /* a debugger shows a vector as the array of its elements */
        uleb((unsigned long)A_ARRAY);
        put_reference(d->of);
        uleb((unsigned long)(t->len >= 0 ? A_RANGE : A_NO_RANGE));
        if (t->len >= 0)
            emit_line(".quad %ld", t->len);
        uleb((unsigned long)A_END);
    } else if (t->kind == T_FUNC) {
        put_function_type(t);
    } else if (is_record(t)) {
        put_record(t);
    } else if (enum_of(t)) {
        put_enum(t);
    } else {
        encoding = t->kind == T_BOOL ? 2 : is_floating(t) ? 4
            : t->kind == T_UCHAR ? 8 : t->kind == T_SCHAR ? 6
            : is_unsigned(t) ? 7 : 5;
        uleb((unsigned long)A_BASE);
        text(type_name(t));
        emit_line(".byte %d,%ld", encoding, type_size(t));
    }
}

/* ---- lines ---- */

static void put_row(const Token *t, int body)
{
    Buf *code;
    int l;

    l = new_label();
    emit_label(l);
    code = emit_to(&cur->line);
    emit_line(".byte 9");
    emit_line(".word .L%d-.L%d", l, row_label);
    row_label = l;
    if (t) {
        if (t->file != row_file) {
            emit_line(".byte 4");
            uleb((unsigned long)file_number(t->file));
            row_file = t->file;
        }
        if (t->line != row_line) {
            emit_line(".byte 3");
            sleb((long)t->line - row_line);
            row_line = t->line;
        }
        if (body)
            emit_line(".byte 10");
        emit_line(".byte 1");
    } else {
        emit_line(".byte 0,1,1");             /* the end */
    }
    emit_to(code);
    row_number++;
}

/* What follows is the code of t.  The first call in a function is for the
 * code that sets up its frame. */
void debug_line(const Token *t)
{
    if (t)
        place_row(t);
    if (!cur || !t || (row_number > 1 && t->line == row_line
                       && t->file == row_file))
        return;
    put_row(t, row_number == 1);
}

/* ---- functions and their variables ---- */

static void put_place(const Token *t)
{
    uleb((unsigned long)file_number(t->file));
    uleb((unsigned long)t->line);
}

/* With simple code, variables have their place relative to %rbp. */
static void put_variable(Sym *s, int is_param, int simple)
{
    simple = simple && (s->offset || s->room);
    uleb((unsigned long)((is_param ? A_PARAM : A_VAR) + !simple));
    text(s->name->s);
    put_place(s->tok);
    put_reference(type_id(s->type));
    if (simple && s->room) {
        /* its address plus n - 1, rounded down to a multiple of n */
        emit_line(".byte %d,0x91", 4 + sleb_size(s->room->offset)
                  + (s->align > 128 ? 2 : 1) + sleb_size(-(long)s->align));
        sleb(s->room->offset);
        emit_line(".byte 0x23");
        uleb((unsigned long)s->align - 1);
        emit_line(".byte 0x11");
        sleb(-(long)s->align);
        emit_line(".byte 0x1a");
    } else if (simple) {
        emit_line(".byte %d,0x91", 1 + sleb_size(s->offset));
        sleb(s->offset);
    }
}

void debug_function(Func *f, int simple)
{
    Buf *code;
    int id, i;

    if (!opt_debug)
        return;
    cur = xalloc(sizeof *cur);
    cur->end = new_label();
    id = type_id(f->sym->type->base);

    code = emit_to(&cur->info);
    uleb((unsigned long)(id ? A_FN : A_FN_VOID));
    emit_line(".byte %d", !f->sym->is_static);
    text(f->sym->name->s);
    put_place(f->sym->tok);
    emit_line(".quad %s", f->sym->label);
    emit_line(".quad .L%d-%s", cur->end, f->sym->label);
    if (simple)
        emit_line(".byte 1,0x56");            /* %rbp */
    else
        emit_line(".byte 1,0x9c");            /* the frame's top */
    if (id)
        put_reference(id);
    for (i = 0; i < f->nparams; i++)
        if (f->param_syms[i])
            put_variable(f->param_syms[i], 1, simple);
    if (f->sym->type->variadic)
        uleb((unsigned long)A_MORE);

    emit_to(&cur->line);
    row_file = NULL;
    row_line = 1;
    row_label = new_label();
    row_number = 0;
    emit_line(".byte 0,9,2");
    emit_line(".quad .L%d", row_label);

    emit_to(&cur->frame);
    frame_label = row_label;
    i = new_label();
    cur->frame_end = new_label();
    emit_line(".long .L%d-.L%d", cur->frame_end, i);
    emit_label(i);
    emit_line(".long .Lframe");
    emit_line(".quad %s", f->sym->label);
    emit_line(".quad .L%d-%s", cur->end, f->sym->label);
    emit_to(code);
}

/* After the function's own label. */
void debug_start(Func *f)
{
    place_row(f->sym->tok);
    if (!cur)
        return;
    emit_label(row_label);
    debug_line(f->sym->tok);
}

/* A block with variables begins, or ends at the label that this returned. */
int debug_block(Node *n, int end)
{
    Buf *code;
    Variable *l;
    int start;

    if (!cur || !n->locals)
        return 0;
    if (end) {
        emit_label(end);
        code = emit_to(&cur->info);
        uleb((unsigned long)A_END);
        emit_to(code);
        return 0;
    }
    start = new_label();
    end = new_label();
    emit_label(start);
    code = emit_to(&cur->info);
    uleb((unsigned long)A_BLOCK);
    emit_line(".quad .L%d", start);
    emit_line(".quad .L%d-.L%d", end, start);
    for (l = n->locals; l; l = l->next)
        put_variable(l->sym, 0, 1);
    emit_to(code);
    return end;
}

/* The variables of optimized code, which only says that they exist. */
void debug_locals(Node *n)
{
    Buf *code;
    Variable *l;

    if (!cur || !n)
        return;
    code = emit_to(&cur->info);
    for (l = n->locals; l; l = l->next)
        put_variable(l->sym, 0, 0);
    emit_to(code);
    switch (n->kind) {
    case N_BLOCK:
        for (n = n->a; n; n = n->next)
            debug_locals(n);
        break;
    case N_IF:
        debug_locals(n->b);
        debug_locals(n->c);
        break;
    case N_LOOP:
        debug_locals(n->c);
        break;
    case N_SWITCH:
        debug_locals(n->b);
        break;
    }
}

/* From here on, the caller's %rsp is `offset` above the register `reg`, or
 * above the one it was before if that is 0; and a register was saved just
 * now if `saved` is its number, or if reg is -1, it is not saved any more.
 * Registers have the numbers of DWARF. */
void debug_frame(long offset, int reg, int saved)
{
    Buf *code;
    int l;

    if (!cur)
        return;
    l = new_label();
    emit_label(l);
    code = emit_to(&cur->frame);
    emit_line(".byte 4");
    emit_line(".long .L%d-.L%d", l, frame_label);
    frame_label = l;
    if (offset == FRAME_KEEP) {
        emit_line(".byte 10");
    } else if (offset == FRAME_BACK) {
        emit_line(".byte 11");
    } else {
        emit_line(".byte %d", reg > 0 ? 12 : 14);
        if (reg > 0)
            uleb((unsigned long)reg);
        uleb((unsigned long)offset);
        if (reg < 0) {
            emit_line(".byte %d", 192 + saved);
        } else if (saved >= 0) {
            emit_line(".byte %d", 128 + saved);
            uleb((unsigned long)offset / 8);
        }
    }
    emit_to(code);
}

/* After the last instruction. */
void debug_code_end(void)
{
    Buf *code;

    place_row(NULL);
    if (!cur)
        return;
    emit_label(cur->end);
    put_row(NULL, 0);
    code = emit_to(&cur->info);
    uleb((unsigned long)A_END);
    emit_to(&cur->frame);
    emit_line(".align 8");
    emit_label(cur->frame_end);
    emit_to(code);
}

/* What was collected about the function. */
struct FnDebug *debug_end(void)
{
    struct FnDebug *d;

    d = cur;
    cur = NULL;
    return d;
}

/* ---- all together ---- */

/* An object outside of functions. */
void debug_object(Sym *s)
{
    Buf *code;

    if (!opt_debug || !s->name || !s->tok || s->label[0] == '.')
        return;
    code = emit_to(&objects);
    uleb((unsigned long)A_OBJECT);
    text(s->name->s);
    put_place(s->tok);
    put_reference(type_id(s->type));
    if (s->is_tls) {
        /* its place in the thread's block, of which the debugger may or may
         * not know where it is */
        emit_line(".byte %d,10,0x0e", !s->is_static);
        emit_line(".quad %s@dtpoff", s->label);
        emit_line(".byte 0xe0");
    } else {
        emit_line(".byte %d,9,3", !s->is_static);
        emit_line(".quad %s", s->label);
    }
    emit_to(code);
}

static struct FnDebug **parts;
static int nparts, parts_cap;

void debug_keep(struct FnDebug *d)
{
    struct FnDebug **v;

    if (!d)
        return;
    if (nparts == parts_cap) {
        parts_cap = parts_cap ? parts_cap * 2 : 64;
        v = xalloc((size_t)parts_cap * sizeof *v);
        if (nparts)
            memcpy(v, parts, (size_t)nparts * sizeof *v);
        parts = v;
    }
    parts[nparts++] = d;
}

void debug_finish(const char *root)
{
    const char *dir;
    DebugType *t;
    FileName *f;
    int i;

    if (!opt_debug)
        return;
    put_abbreviations();
    dir = getenv("PWD");
    emit_line(".section .debug_info,\"\",@progbits");
    emit(".Lunit:\n");
    emit_line(".long .Lunit_end-.Lunit_start");
    emit(".Lunit_start:\n");
    emit_line(".word 4");
    emit_line(".long .Labbrev");
    emit_line(".byte 8");
    uleb((unsigned long)A_UNIT);
    text("rinkac");
    emit_line(".byte 12");                    /* C, to a debugger */
    text(root);
    text(dir ? dir : ".");
    /* its functions are in sections of their own, each with its range */
    emit_line(".quad 0");
    emit_line(".quad 0");
    emit_line(".long .Llines");
    for (i = 0; i < nparts; i++)
        emit_buf(&parts[i]->info);
    emit_buf(&objects);
    for (t = types; t; t = t->next)
        put_type(t);
    uleb((unsigned long)A_END);
    emit(".Lunit_end:\n");

    emit_line(".section .debug_frame,\"\",@progbits");
    emit(".Lframe:\n");
    emit_line(".long .Lframe_end-.Lframe_start");
    emit(".Lframe_start:\n");
    emit_line(".long 0xffffffff");
    /* version, steps of 1 and -8, return address in 16; it is at -8 from
     * the caller's %rsp, which is %rsp + 8 */
    emit_line(".byte 1,0,1,0x78,16");
    emit_line(".byte 12,7,8,0x90,1");
    emit_line(".align 8");
    emit(".Lframe_end:\n");
    for (i = 0; i < nparts; i++)
        emit_buf(&parts[i]->frame);

    emit_line(".section .debug_line,\"\",@progbits");
    emit(".Llines:\n");
    emit_line(".long .Llines_end-.Llines_start");
    emit(".Llines_start:\n");
    emit_line(".word 4");
    emit_line(".long .Lrows-.Llines_head");
    emit(".Llines_head:\n");
    emit_line(".byte 1,1,1,251,14,13,0,1,1,1,1,0,0,0,1,0,0,1,0");
    for (f = files; f; f = f->next) {
        text(f->name);
        emit_line(".byte 0,0,0");
    }
    emit_line(".byte 0");
    emit(".Lrows:\n");
    for (i = 0; i < nparts; i++)
        emit_buf(&parts[i]->line);
    emit(".Llines_end:\n");
}
