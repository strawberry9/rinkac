/* parse.c - scopes, declarations, initializers and statements */
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include "cc.h"

typedef struct Spec {
    Type *type;
    int storage;              /* K_TYPEDEF, K_EXTERN, ... or 0 */
    int empty;                /* no specifiers at all */
    int has_type;
    int has_tag;              /* struct, union or enum specifier */
    Token *no_return;         /* where it says so, or NULL */
    Token *no_discard;
    int align;                /* from alignas, or 0 */
    int packed;               /* of the struct or union that follows */
    Token *vector;            /* where it says so, or NULL */
    Token *aligned;           /* alignas */
    Token *thread;            /* thread_local */
    Token *is_static;         /* static */
    Token *tok;
} Spec;

typedef struct Label {
    Name *name;
    int label;
    int defined, used;
    Token *tok;
    int in_switch;            /* it stands among the cases of one */
    struct Defer *defers;     /* what is deferred where it stands */
    struct Label *next;
} Label;

/* A statement that is run when control leaves its block. */
typedef struct Defer {
    Node *body;
    int first, last;          /* the labels it uses: after first, to last */
    struct Defer *outer;      /* the one to run after it */
} Defer;

/* A goto, which can only be completed when its label is known. */
typedef struct Goto {
    Node *jump;
    Label *label;
    Defer *defers;
    struct Goto *next;
} Goto;

Sym *statics;
static Sym **statics_end;
static Binding *scope;        /* bindings of the innermost scope */
static Binding *scopes[4096];
static int depth;
static int floor_depth;       /* bindings up to here belong to a function
                               * whose parsing waits for a declaration */
static int label_count;
static int static_count;

typedef struct Body {
    Sym *sym;
    Type *type;
    Token *name, *start;
    Module *mod;
    int started;
    struct Test *test;        /* if it is one */
    struct Body *next;
} Body;

typedef struct Test {
    Sym *sym;
    Module *mod;
    Token *tok, *name;        /* `unittest`, and a string or NULL */
    int chosen;               /* part of the program */
    struct Test *next;
} Test;

static Test *tests, **tests_end;

static Body *bodies, **bodies_end;    /* functions still to be compiled */

static int in_result;         /* in the type of a result, which has no body */
static int last_storage;      /* what the last declspecs found */

static Label *labels;         /* of the current function */
static Goto *gotos;
static Node *cur_block;       /* the innermost one with its own names */
static Defer *defers;         /* the innermost one that is in force */
static int in_defer;          /* parsing a deferred statement */
static int brk_label, cont_label;
static Defer *brk_defers, *cont_defers;       /* in force at these labels */
static Node *cur_switch;
static Token *switch_block;   /* the '{' of the last switch */
static Token *falls_through;  /* the case after `fallthrough;` */
static Defer *switch_defers;

static Type *declarator(Type *base, Token **name);
static int starts_type(const Token *t);
static Type *checked_declarator(Type *base, Token **name);
static void whole_type(Spec *sp);
static int another_name(const Spec *sp);
static void local_declaration(Node ***end, int in_for);
static Node *statement(void);
static Node *compound(void);
static void declspecs(Spec *sp, int declaration);

/* A word of the language stands where a name is declared: C has not all of
 * them, so that a program from there may use one. */
static void no_word(const Token *t)
{
    if (t->kind == TK_IDENT && t->id)
        fatal_at(t, "'%s' is a word of RinkaC, and cannot be used as a "
                 "name: choose another", t->name->s);
}

/* What comes after the name that a declaration declares. */
static int ends_name(const Token *t)
{
    return t->id == P_ASSIGN || t->id == P_SEMI || t->id == P_COMMA
        || t->id == P_LBRACK || t->id == P_RPAREN;
}
static void need_function(const Spec *sp);
static void alignment(Spec *sp);
static void static_assertion(void);

/* ---- tokens ---- */

int accept(int id)
{
    if (tok->id != id)
        return 0;
    tok = tok->next;
    return 1;
}

static const char *spelling(int id)
{
    switch (id) {
    case P_LPAREN: return "(";
    case P_RPAREN: return ")";
    case P_LBRACE: return "{";
    case P_RBRACE: return "}";
    case P_RBRACK: return "]";
    case P_COLON: return ":";
    case P_SEMI: return ";";
    case P_COMMA: return ",";
    case K_WHILE: return "while";
    case P_ASSIGN: return "=";
    case P_SCOPE: return "::";
    }
    return "?";
}

Token *expect(int id)
{
    Token *t, at;
    int line, col;

    t = tok;
    if (t->id != id) {
        /* a ';' that is missing before a line is missing at the end of
         * the line before it, and that is the place to show */
        if (id == P_SEMI && t->bol && end_before(t, &line, &col)) {
            at = *t;
            at.line = line;
            at.col = col;
            fatal_at(&at, "expected ';' at the end of this line");
        }
        fatal_at(t, "expected '%s' before '%s'", spelling(id),
                 t->kind == TK_EOF ? "end of file" : t->name->s);
    }
    tok = t->next;
    return t;
}

int new_label(void)
{
    return ++label_count;
}

/* ---- scopes ---- */

static void enter(void)
{
    if (depth + 1 >= (int)(sizeof scopes / sizeof scopes[0]))
        fatal_at(tok, "blocks nested too deeply: the limit is %d levels",
                 (int)(sizeof scopes / sizeof scopes[0]) - 1);
    scopes[depth++] = scope;
    scope = NULL;
}

/* Returns the bindings that went out of scope. */
static Binding *leave(void)
{
    Binding *b, *old;

    old = scope;
    for (b = scope; b; b = b->next)
        b->name->ident = b->outer;
    scope = scopes[--depth];
    return old;
}

/* Warn of the variables among them that the program never names again. */
static void check_unused(const Binding *b)
{
    const Sym *s;

    for (; b; b = b->next) {
        s = b->sym;
        if (!s || s->kind != S_VAR || s->is_param || s->has_linkage
            || !s->tok || s->bad)
            continue;
        if (!s->used)
            warn_at(s->tok, "'%s' is never used", b->name->s);
        else if (s->used == s->stored && !(s->type->quals & Q_VOLATILE))
            warn_at(s->tok, "'%s' is assigned to, but never read",
                    b->name->s);
    }
}

static Binding *bind(Name *name)
{
    Binding *b;

    b = xalloc(sizeof *b);
    b->name = name;
    b->depth = depth;
    b->outer = name->ident;
    b->next = scope;
    scope = b;
    name->ident = b;
    return b;
}

/* The local variable, type or constant that n names, if any. */
Sym *lookup(Name *n)
{
    return n->ident && n->ident->depth > floor_depth ? n->ident->sym : NULL;
}

/* The tag of a block that n would be with its word, as `point` where
 * `struct point` is declared; NULL if there is none. */
static Sym *local_tag(Name *n)
{
    static const int kinds[] = { K_STRUCT, K_UNION, K_ENUM };
    Sym *s;
    int i;

    s = NULL;
    for (i = 0; !s && i < 3 && !strchr(n->s, ' '); i++)
        s = lookup(tag_name(kinds[i], n));
    return s;
}

/* Outside of any block or parameter list? */
static int at_file(void)
{
    return depth == floor_depth;
}

static Sym *local_lookup(Name *n)
{
    return n->ident && n->ident->depth == depth ? n->ident->sym : NULL;
}

/* The item a declaration in the current module declares. */
static Item *declared_item(Token *name)
{
    return add_item(cur_mod, name, I_DECL);
}

static Sym *new_sym(int kind, Name *name, Type *type, Token *t)
{
    Sym *s;

    s = xalloc(sizeof *s);
    s->kind = kind;
    s->name = name;
    s->type = type;
    s->tok = t;
    return s;
}

/* Declare a name without linkage in the current scope. */
/* The type that declspecs read last is made up, as the one written is
 * wrong.  What is declared with it is `bad`: its uses poison their
 * statements, where the made-up type would only earn more errors. */
static int guessed;

static Sym *declare(int kind, Token *name, Type *type)
{
    Sym *s;
    Item *it;

    if (at_file()) {
        it = declared_item(name);
        if (it->sym && !it->sym->is_local)   /* else it depends on itself */
            error_at(name, "redeclaration of '%s'", name->name->s);
        if (it->kind == I_DECL)
            it->sym = new_sym(kind, name->name, type, name);
        return it->sym ? it->sym : new_sym(kind, name->name, type, name);
    }
    if (local_lookup(name->name))
        error_at(name, "redeclaration of '%s'", name->name->s);
    s = new_sym(kind, name->name, type, name);
    s->bad = guessed;
    bind(name->name)->sym = s;
    return s;
}

static void add_static(Sym *s)
{
    *statics_end = s;
    statics_end = &s->next;
}

/* Let s exist once, for as long as the program runs. */
static void make_static(Sym *s, const char *stem)
{
    char *label;

    label = xalloc(strlen(stem) + 24);
    sprintf(label, "%s.%d", stem, ++static_count);
    s->label = label;
    s->is_static = 1;
    s->is_local = 0;
    add_static(s);
}

Sym *new_static(Type *type, const char *stem)
{
    Sym *s;

    s = new_sym(S_VAR, NULL, type, tok);
    make_static(s, stem);
    return s;
}

static void allocate(Sym *s)
{
    long align, size;
    Variable *v, **at;

    if (s->room) {
        s->room->type = array_of(ty_uchar, type_size(s->type) + s->align - 8);
        allocate(s->room);
    }

    align = type_align(s->type);
    size = type_size(s->type);
    if (size >= 16 && align < 16)
        align = 16;
    if (is_record(s->type)) {         /* moved from registers whole */
        size = (size + 7) / 8 * 8;
        if (align < 8)
            align = 8;
    }
    if (opt_debug && s->name && cur_block) {
        v = xalloc(sizeof *v);
        v->sym = s;
        for (at = &cur_block->locals; *at; at = &(*at)->next)
            ;
        *at = v;
    }
    s->is_local = 1;
    if (s->room)
        return;
    cur_func->frame = (cur_func->frame + size + align - 1) / align * align;
    if (cur_func->frame > 0x7fff0000L)
        fatal_at(s->tok, "stack frame too large");
    s->offset = -cur_func->frame;
}

Sym *new_temp(Type *type)
{
    Sym *s;

    s = new_sym(S_VAR, NULL, type, tok);
    if (cur_func)
        allocate(s);
    else
        s->is_local = 1;      /* only reachable from invalid initializers */
    return s;
}

/* The assembler name of an item that C does not know. */
static const char *mangled(const Item *it)
{
    Buf b;
    const char *s;

    memset(&b, 0, sizeof b);
    if (!it->mod->path[0])
        buf_puts(&b, "root.");
    for (s = it->mod->path; *s; s++) {
        buf_putc(&b, *s == ':' ? '.' : *s);
        s += *s == ':';
    }
    buf_putc(&b, '.');
    buf_puts(&b, it->name->s);
    return b.p;
}

/* Is m a part of std that this run does not compile? */
static int is_foreign(const Module *m)
{
    return m->is_std && (!std_file || strcmp(m->file, std_file) != 0);
}

/* Declare or redeclare a function or object with linkage.  An item of a
 * module is private to the program and has a name no C code can have, unless
 * some declaration of it says `extern`: then it is the C function or object
 * of that name. */
/* The number of errors when the declaration outside of the functions that
 * is read now began.  A function whose head has an error since then is
 * marked, and the calls of it are not blamed for what follows from that. */
static int head_errors;

static void check_head(Sym *s)
{
    if (at_file() && error_count != head_errors)
        s->bad = 1;
}

/* What a C program calls by some names, as glibc's headers have it, is not the
 * function of that name: its setjmp asks the system for the signal mask each
 * time, and its scanf allocates memory for "%as", which C99 reads as a number
 * with an s after it.  std has these under both names. */
static const char *label_of_header(const char *name)
{
    static const char *const names[][2] = {
        {"setjmp", "_setjmp"},
        {"scanf", "__isoc99_scanf"}, {"vscanf", "__isoc99_vscanf"},
        {"fscanf", "__isoc99_fscanf"}, {"vfscanf", "__isoc99_vfscanf"},
        {"sscanf", "__isoc99_sscanf"}, {"vsscanf", "__isoc99_vsscanf"}
    };
    size_t k;

    for (k = 0; k < sizeof names / sizeof names[0]; k++)
        if (strcmp(name, names[k][0]) == 0)
            return names[k][1];
    return name;
}

static Sym *declare_linked(Token *name, Type *type)
{
    Sym *s;
    Name *n;
    Item *it;
    int c_name;

    n = name->name;
    it = NULL;
    if (at_file()) {
        it = declared_item(name);
        if (it->sym && !it->sym->has_linkage) {
            error_at(name, "redeclaration of '%s'", n->s);
            s = new_sym(type->kind == T_FUNC ? S_FUNC : S_VAR, n, type, name);
            s->label = n->s;
            return s;
        }
    } else {
        if (local_lookup(n) && !local_lookup(n)->has_linkage) {
            error_at(name, "redeclaration of '%s'", n->s);
            return local_lookup(n);
        }
        it = own_item(cur_mod, n);
        if (it && !item_sym(it, name)->has_linkage)
            it = NULL;
    }
    c_name = !it || it->has_extern;
    if (it && it->mod == root_mod && strcmp(n->s, "main") == 0)
        c_name = !opt_unittest;       /* else there is another main */
    s = it && it->sym ? it->sym : c_name ? n->linked : NULL;
    if (!s) {
        s = new_sym(type->kind == T_FUNC ? S_FUNC : S_VAR, n, type, name);
        s->has_linkage = 1;
        s->label = c_name ? n->s : mangled(it);
        if (it && it->mod->is_std)
            s->label = label_of_header(s->label);
        /* the modules of std are compiled one file at a time; what this
         * run does not compile is not its to put out, static or not */
        s->foreign = it && is_foreign(it->mod);
        s->rinkas = s->foreign && !c_name;
        if (!c_name) {
            s->is_static = !it->mod->is_std
                || (!it->exported && !used_inside(it));
            s->hidden = s->foreign && s->is_static;
            s->is_static &= !s->foreign;
        }
        if (c_name)
            n->linked = s;
        add_static(s);
    } else if (!compatible(s->type, type)) {
        if ((s->type->kind == T_FUNC) != (type->kind == T_FUNC))
            error_at(name, "'%s' is %s here, and %s where it was declared "
                     "before", n->s,
                     type->kind == T_FUNC ? "a function" : "an object",
                     type->kind == T_FUNC ? "an object" : "a function");
        else
            error_at(name, "conflicting types for '%s' ('%s' and '%s')",
                     n->s, type_name(s->type), type_name(type));
        if (s->tok && s->tok != name)
            note_at(s->tok, "this is the declaration before");
    } else {
        s->type = composite(s->type, type);
    }
    if (it && it->mod->is_std) {
        /* a module of the program may have declared C's printf before */
        s->format = format_argument(n->s);
        if (is_foreign(it->mod) && !s->defined)
            s->foreign = 1;
    }
    if (it)
        it->sym = s;
    if (!at_file() && !local_lookup(n))
        bind(n)->sym = s;
    return s;
}

/* ---- parsing on demand ---- */

static void external_declaration(void);

/* Parse one external declaration, in the middle of whatever is being
 * parsed now. */
/* Is the declaration that is being read, outside of functions, exported? */
static int decl_exported;

static void parse_decl(Decl *d)
{
    Token *saved_tok;
    Func *saved_func;
    Module *saved_mod;
    int saved_floor, saved_unevaluated, saved_in_result, part, whole;
    int saved_guessed, saved_head_errors, saved_exported, was_poisoned;

    if (d->state)
        return;
    d->state = 1;
    saved_tok = tok;
    saved_func = cur_func;
    saved_mod = cur_mod;
    saved_floor = floor_depth;
    saved_unevaluated = unevaluated;
    saved_in_result = in_result;
    /* what is known of the declaration that is being read must not be
     * what this one leaves behind */
    saved_guessed = guessed;
    saved_exported = decl_exported;
    decl_exported = d->exported;
    saved_head_errors = head_errors;
    was_poisoned = is_poisoned();
    enter();
    floor_depth = depth;
    cur_func = NULL;
    unevaluated = in_result = 0;
    cur_mod = d->mod;
    tok = d->start;
    part = new_part();
    whole = new_whole();
    external_declaration();
    if (tok != d->end)
        fatal_at(tok, "unexpected '%s' after a declaration",
                 tok->kind == TK_EOF ? "end of file" : tok->name->s);
    error_part = part;
    if (was_poisoned)
        poison_part();
    end_whole(whole);
    leave();
    tok = saved_tok;
    cur_func = saved_func;
    cur_mod = saved_mod;
    floor_depth = saved_floor;
    unevaluated = saved_unevaluated;
    in_result = saved_in_result;
    guessed = saved_guessed;
    decl_exported = saved_exported;
    head_errors = saved_head_errors;
    d->state = 2;
}

static void parse_item(Item *it)
{
    DeclRef *r;

    for (r = it->decls; r; r = r->next)
        parse_decl(r->decl);
}

/* The type that a declaration with `struct`, `union` or `enum` names.  It is
 * incomplete until the body is parsed. */
static Sym *new_tag(int kind, Token *name, Item *it)
{
    Type *ty;
    Sym *s;

    if (kind == K_ENUM) {
        ty = new_type(T_INT, NULL);
        ty->en = xalloc(sizeof *ty->en);
        ty->en->type = ty;
        ty->en->item = it;
        if (name)
            ty->en->tag = name->name;
    } else {
        ty = new_type(kind == K_STRUCT ? T_STRUCT : T_UNION, NULL);
        ty->rec = xalloc(sizeof *ty->rec);
        ty->rec->mod = it ? it->mod : cur_mod;
        ty->rec->item = it;
        if (name)
            ty->rec->tag = name->name;
    }
    s = new_sym(S_TYPEDEF, name ? name->name : NULL, ty, name);
    s->tag = kind;
    return s;
}

/* What an item stands for; t is where it is used. */
Sym *item_sym(Item *it, Token *t)
{
    if (it->tag && !it->sym)          /* its members can wait */
        it->sym = new_tag(it->tag, it->tok, it);
    if (it->sym && it->sym->tag)
        return it->sym;
    parse_item(it);
    if (!it->sym) {
        error_at(t, "the declaration of '%s' depends on itself",
                 it->name->s);
        it->sym = new_sym(S_VAR, it->name, ty_int, it->tok);
        it->sym->is_local = 1;
    }
    return it->sym;
}

void complete_record(Record *r)
{
    if (!r->complete && r->item)
        parse_item(r->item);
}

void complete_enum(Enum *e)
{
    if (e->item)
        parse_item(e->item);
}

/* Does the current module know the members of r?  The module that declares
 * them does, and others if that declaration is exported: an
 * `export struct S;` gives them the name alone, for pointers to it. */
int members_known(const Record *r)
{
    return r->shown || !r->item || is_inside(cur_mod, r->mod);
}

/* After an error about a type that is not complete here: say why. */
void note_hidden(Type *ty, Token *t)
{
    while (ty->kind == T_ARRAY || ty->kind == T_PTR)
        ty = ty->base;
    if (is_record(ty) && ty->rec->complete && !members_known(ty->rec))
        note_at(t, "the members of '%s' are known only to its module, '%s': "
                "other modules use pointers to it", type_name(unqual(ty)),
                ty->rec->mod->is_std ? "std" : ty->rec->mod->path);
}

/* Parse an expression that the compiler made up, in module m. */
Node *parse_in(Module *m, const char *text, Token *t)
{
    Token *saved_tok, *p;
    Module *saved_mod;
    Node *n;
    int saved_floor;

    saved_tok = tok;
    saved_mod = cur_mod;
    saved_floor = floor_depth;
    tok = read_tokens(t->file, text, strlen(text));
    for (p = tok;; p = p->next) {
        p->line = t->line;
        p->col = t->col;
        if (p->kind == TK_EOF)
            break;
    }
    cur_mod = m;
    enter();
    floor_depth = depth;
    n = assignment();
    leave();
    tok = saved_tok;
    cur_mod = saved_mod;
    floor_depth = saved_floor;
    return n;
}

/* ---- struct, union, enum ---- */

static void finish_layout(Record *r, long bits)
{
    long a;

    a = r->align;
    r->size = ((bits + 7) / 8 + a - 1) / a * a;
    r->complete = 1;
    r->open = 0;
}

/* Add the names of an anonymous member's members to those of r, in effect. */
static void check_names(const Record *r, Record *inner, Token *t)
{
    Member *m;

    for (m = inner->members; m; m = m->next) {
        if (!m->name && !m->is_bits)
            check_names(r, m->type->rec, t);
        else if (m->name && find_member(r, m->name))
            error_at(t, "duplicate member '%s'", m->name->s);
    }
}

/* Is mt an array without a size, which the last member may be?  Returns -1
 * after an error. */
static int flexible(Type *ty, Type *mt, Token *name)
{
    Member *m;

    if (mt->kind != T_ARRAY || mt->len >= 0 || !is_complete(mt->base))
        return 0;
    for (m = ty->rec->members; m && !m->name && m->is_bits; m = m->next)
        ;
    if (ty->kind == T_UNION || !m) {
        error_at(name, "an array without a size must follow the other "
                 "members of a struct");
        return -1;
    }
    return 1;
}

/* A structure in a structure, and so on: each level is a level of calls
 * here and wherever a type is walked later. */
#define MAX_RECORDS 1000
static int record_depth;

static void members(Type *ty, int packed)
{
    Record *r;
    Member *m, **end;
    Spec sp;
    Token *name, *t;
    Type *mt;
    long pos, max, align, width, unit;
    int anonymous, flex, part;

    if (++record_depth > MAX_RECORDS)
        fatal_at(tok, "structures nested too deeply: the limit is %d levels",
                 MAX_RECORDS);
    r = ty->rec;
    r->mod = cur_mod;
    r->align = 1;
    r->open = 1;
    r->shown = cur_func || decl_exported;
    end = &r->members;
    pos = max = 0;
    if (tok->id == P_RBRACE)
        error_at(tok, "empty %s", ty->kind == T_STRUCT ? "struct" : "union");
    part = error_part;
    while (!accept(P_RBRACE)) {
        new_part();                   /* a member has its own errors */
        if (tok->id == K_STATIC_ASSERT) {
            static_assertion();
            continue;
        }
        t = tok;
        if (accept(K_EXPORT))
            error_at(t, "the members are exported with their %s: 'export' "
                     "stands before its declaration",
                     ty->kind == T_STRUCT ? "struct" : "union");
        t = tok;
        if (!starts_type(t))
            fatal_at(t, "expected a member declaration before '%s'",
                     t->kind == TK_EOF ? "end of file" : t->name->s);
        declspecs(&sp, 0);
        if (sp.storage)
            error_at(t, "storage class in a member declaration");
        if (sp.thread)
            error_at(sp.thread, "a member cannot be thread_local, only the "
                     "whole object");
        need_function(&sp);
        anonymous = tok->id == P_SEMI && sp.has_tag && is_record(sp.type)
            && !sp.type->rec->tag;
        if (anonymous) {
            sp.type->rec->outer = ty;
            check_names(r, sp.type->rec, t);
        } else if (tok->id == P_SEMI) {
            error_at(t, "member declaration declares nothing");
            r->lost_members = 1;
        }
        if (!anonymous)
            whole_type(&sp);
        while (anonymous || tok->id != P_SEMI) {
            name = NULL;
            mt = sp.type;
            t = tok;
            if (r->flexible && ty->kind == T_STRUCT) {
                error_at(t, "a member follows an array without a size");
                r->flexible = 0;
            }
            if (!anonymous && tok->id != P_COLON) {
                mt = checked_declarator(sp.type, &name);
                if (!name) {
                    no_word(tok);
                    fatal_at(t, "expected a member name");
                }
                flex = flexible(ty, mt, name);
                if (flex > 0) {
                    r->flexible = 1;
                } else if (flex < 0) {
                    mt = ty_int;
                } else if (is_record(mt) && !is_complete(mt)) {
                    if (unqual(mt)->rec->open)
                        error_at(name, "member '%s' has the type '%s', "
                                 "whose declaration has not ended: a "
                                 "structure does not hold itself, but can "
                                 "point to itself, as '%s *%s'",
                                 name->name->s, type_name(mt), type_name(mt),
                                 name->name->s);
                    else
                        error_at(name, "member '%s' has the type '%s', "
                                 "whose members are not known here: a "
                                 "pointer to it can be a member, as "
                                 "'%s *%s'", name->name->s, type_name(mt),
                                 type_name(mt), name->name->s);
                    mt = ty_int;
                } else if (mt->kind == T_FUNC || !is_complete(mt)) {
                    error_at(name, "member '%s' has invalid type '%s'",
                             name->name->s, type_name(mt));
                    mt = ty_int;
                }
                if (find_member(r, name->name))
                    error_at(name, "duplicate member '%s'", name->name->s);
            }
            if (is_record(mt) && mt->rec->flexible) {
                if (ty->kind == T_STRUCT)
                    error_at(t, "member of type '%s', which ends in an array "
                             "without a size", type_name(mt));
                else
                    r->flexible = 1;
            }
            m = xalloc(sizeof *m);
            m->name = name ? name->name : NULL;
            m->type = mt;
            if ((mt->quals & Q_CONST)
                || (is_record(mt) && mt->rec->has_const))
                r->has_const = 1;
            if (mt->kind == T_ARRAY) {
                Type *e;

                for (e = mt; e->kind == T_ARRAY; e = e->base)
                    ;
                if ((e->quals & Q_CONST)
                    || (is_record(e) && e->rec->has_const))
                    r->has_const = 1;
            }
            if (ty->kind == T_UNION)
                pos = 0;
            if (accept(P_COLON)) {
                if (packed)
                    error_at(t, "a packed %s has no bit-fields: use the bits "
                             "of an integer", ty->kind == T_STRUCT ? "struct"
                             : "union");
                if (sp.aligned)
                    error_at(sp.aligned, "'alignas' for a bit-field");
                width = const_int("bit-field width");
                if (!is_integer(mt) || is_wide(mt)) {
                    error_at(t, "bit-field has type '%s'", type_name(mt));
                    m->type = ty_int;
                }
                unit = type_size(m->type) * 8;
                if (width < 0 || width > (mt->kind == T_BOOL ? 1 : unit)
                    || (width == 0 && name)) {
                    error_at(t, "invalid bit-field width %ld", width);
                    width = 1;
                }
                if (width == 0 || pos % unit + width > unit)
                    pos = (pos + unit - 1) / unit * unit;
                m->is_bits = 1;
                m->bit_width = (int)width;
                m->bit_off = (int)(pos % unit);
                m->offset = pos / unit * (unit / 8);
                pos += width;
                align = name ? unit / 8 : 1;
            } else {
                align = packed ? 1 : type_align(mt);
                if (align < sp.align)
                    align = sp.align;
                pos = (pos + 7) / 8;
                pos = (pos + align - 1) / align * align;
                m->offset = pos;
                pos = (pos + type_size(mt)) * 8;
            }
            if (align > r->align)
                r->align = (int)align;
            if (pos > max)
                max = pos;
            *end = m;
            end = &m->next;
            if (anonymous || !another_name(&sp))
                break;
            if (tok->id == P_SEMI)
                fatal_at(tok, "expected a member name before ';'");
        }
        expect(P_SEMI);
    }
    error_part = part;
    finish_layout(r, max);
    record_depth--;
}

/* Is t a name, possibly at the start of a path? */
static int is_name(const Token *t)
{
    return t->kind == TK_IDENT && !t->id;
}

/* The type that a declaration of this kind declares in the current scope,
 * which may have declared it before. */
static Sym *declared_tag(int kind, Token *name)
{
    static const int kinds[] = { K_STRUCT, K_UNION, K_ENUM };
    Item *it;
    Sym *s;
    Name *other;
    int i;

    /* as in C, a tag is of one kind */
    for (i = 0; i < 3; i++) {
        other = tag_name(kinds[i], plain_name(name->name));
        if (kinds[i] != kind
            && (at_file() ? own_item(cur_mod, other) != NULL
                : local_lookup(other) != NULL)) {
            error_at(name, "'%s' is declared as '%s' too: a tag is of one "
                     "kind", name->name->s, other->s);
            break;
        }
    }
    if (at_file()) {
        it = declared_item(name);
        if (it->kind != I_DECL)
            return new_tag(kind, name, NULL);
        s = it->sym;
        if (!s)
            s = it->sym = new_tag(kind, name, it);
    } else {
        s = local_lookup(name->name);
        if (!s) {
            s = new_tag(kind, name, NULL);
            bind(name->name)->sym = s;
        }
    }
    if (s->tag != kind) {
        error_at(name, "redeclaration of '%s'", name->name->s);
        s = new_tag(kind, name, NULL);
    }
    return s;
}

/* t stands where a type is needed, and is the name of something else.  A
 * structure cannot have the name of a function: C's struct stat is a stat_t,
 * which is meant then. */
static Type *no_type(Token *t)
{
    Token *other;
    Found f;
    Buf b;

    memset(&b, 0, sizeof b);
    buf_puts(&b, t->name->s);
    buf_puts(&b, "_t");
    other = xalloc(sizeof *other);
    *other = *t;
    other->name = intern_str(b.p);
    free(b.p);
    find_item(other, &f);
    if (f.item && f.item->is_type) {
        error_at(t, "'%s' is not a type: C's 'struct %s' is '%s' here",
                 t->name->s, t->name->s, other->name->s);
        return item_sym(f.item, t)->type;
    }
    error_at(t, "'%s' is not a type", t->name->s);
    return ty_int;
}

/* `struct S` where it refers to a type that is declared elsewhere. */
static Type *used_tag(const Token *word, int packed)
{
    Token *t, *last, *end;
    Item *it;
    Sym *s;

    t = tok;
    if (packed)
        error_at(word, "'packed' belongs to the definition of '%s'",
                 t->name->s);
    for (last = t; last->next->id == P_SCOPE && is_name(last->next->next);)
        last = last->next->next;
    last->name = tag_name(word->id, last->name);
    end = t->next;
    s = end->id == P_SCOPE ? NULL : lookup(t->name);
    if (!s) {
        it = use_item(t, &end);
        s = it ? item_sym(it, t) : NULL;
    }
    tok = end;
    return s ? s->type : ty_int;
}

static void enumerators(Type *ty)
{
    Token *name;
    EnumConst *c, **end;
    long v;
    int over;

    v = 0;
    over = 0;
    end = &ty->en->consts;
    do {
        name = tok;
        if (name->id == P_RBRACE && name->next)
            fatal_at(name, "expected an enumerator before '}'");
        no_word(name);
        if (name->kind != TK_IDENT)
            fatal_at(name, "expected an enumerator before '%s'",
                     name->name->s);
        tok = tok->next;
        if (accept(P_ASSIGN)) {
            Token *t;

            t = tok;
            v = const_int("enumerator value");
            over = 0;
            if (v > INT_MAX || v < INT_MIN)
                error_at(t, "enumerator value is not in the range of int");
        } else if (over) {
            error_at(name, "enumerator value is not in the range of int");
        }
        c = xalloc(sizeof *c);
        c->sym = declare(S_ENUMCONST, name, ty);
        c->sym->value = v;
        *end = c;
        end = &c->next;
        ty->en->nconsts++;
        if (v == INT_MAX)
            over = 1;
        v++;
    } while (accept(P_COMMA) && tok->id != P_RBRACE);
    expect(P_RBRACE);
}

/* The type of a structure or union without a tag, whose { is next.  The T
 * of `typedef struct { ... } T;` outside of functions is known before the
 * members are, as a tag is: so two of them can refer to each other. */
static Sym *plain_typedef(const Spec *sp, int kind)
{
    Token *name;
    Item *it;

    if (sp->storage == K_TYPEDEF && at_file() && tok->id == P_LBRACE) {
        name = skip_group(tok);
        it = is_name(name) && name->next->id == P_SEMI
            ? own_item(cur_mod, name->name) : NULL;
        if (it && it->tag == kind && it->kind == I_DECL) {
            if (!it->sym)
                it->sym = new_tag(kind, it->tok, it);
            return it->sym;
        }
    }
    return new_tag(kind, NULL, NULL);
}

/* A structure, union or enumeration; tok is at the keyword. */
static Type *tag_spec(const Spec *sp)
{
    Token *word, *tag;
    Type *ty;
    Sym *s;

    word = tok;
    tok = tok->next;
    tag = NULL;
    if (is_name(tok)) {
        tag = tok;
        if (in_result || !(tag->next->id == P_LBRACE
                           || (tag->next->id == P_SEMI
                               && word->id != K_ENUM)))
            return used_tag(word, sp->packed);
        tag->name = tag_name(word->id, tag->name);
        tok = tok->next;
    } else if (tok->id != P_LBRACE || in_result) {
        no_word(tok);
        fatal_at(tok, "expected a name%s before '%s'",
                 in_result ? "" : " or '{'",
                 tok->kind == TK_EOF ? "end of file" : tok->name->s);
    }
    s = tag ? declared_tag(word->id, tag) : plain_typedef(sp, word->id);
    if (tok->id != P_LBRACE)
        return s->type;
    ty = s->type;
    if (word->id == K_ENUM ? s->defined
        : ty->rec->complete || ty->rec->members) {
        error_at(s->tok ? s->tok : word, "redefinition of '%s'", s->name->s);
        ty = new_tag(word->id, NULL, NULL)->type;
    }
    s->defined = 1;
    tok = tok->next;
    if (word->id == K_ENUM)
        enumerators(ty);
    else
        members(ty, sp->packed);
    return ty;
}

/* ---- specifiers and declarators ---- */

/* Can t start declaration specifiers? */
int is_typename(const Token *t)
{
    Sym *s;
    Found f;

    switch (t->id) {
    case K_AUTO: case K_CONST: case K_ENUM: case K_EXTERN: case K_REGISTER:
    case K_STATIC: case K_STRUCT: case K_TYPEDEF: case K_UNION: case K_VOID:
    case K_VOLATILE: case K_VA_LIST: case K_NORETURN: case K_NODISCARD:
    case K_ALIGNAS: case K_THREAD_LOCAL:
        return 1;
    }
    if (is_packed(t) || is_vector_word(t))
        return 1;
    if (is_basic(t->id) || is_c_type(t->id))
        return 1;
    if (!is_name(t))
        return 0;
    s = t->next->id == P_SCOPE ? NULL : lookup(t->name);
    if (s)
        return s->kind == S_TYPEDEF;
    find_item((Token *)t, &f);
    if (f.item)
        return f.item->is_type || (!f.in && is_name(t->next));
    /* a tag without its word, which is reported where its type is read */
    if ((t->next->id != P_SCOPE && local_tag(t->name))
        || tag_meant((Token *)t))
        return 1;
    /* two names in a row, or a type that has another name: an unknown type */
    return !f.in && (is_name(t->next) || renamed_type(t) >= 0);
}

/* The same where only a declaration can be: a name before a * is a type,
 * though perhaps an unknown one. */
static int starts_type(const Token *t)
{
    return is_typename(t) || (is_name(t) && t->next->id == P_STAR);
}

/* Is id the name of a basic type? */
int is_basic(int id)
{
    return id == K_BOOL || id == K_F80;
}

static Type *basic_type(int id)
{
    return ty_basic[id == K_BOOL ? T_BOOL : T_LDOUBLE];
}

/* Is id a part of the name that C has for a basic type? */
int is_c_type(int id)
{
    switch (id) {
    case K_CHAR: case K_DOUBLE: case K_FLOAT: case K_INT: case K_INT128:
    case K_LONG: case K_SHORT: case K_SIGNED: case K_UNSIGNED:
        return 1;
    }
    return 0;
}

/* Parse the name that C has for a basic type, such as `unsigned long`.  The
 * sizes are those of this machine; `char` has no sign, and `long long` is a
 * `long`.  `__int128` is gcc's integer of 128 bits.  Words that do not go
 * together are an error. */
static Type *c_type(void)
{
    Token *t;
    int uns, sign, half, wide, ints, kind, words;

    t = tok;
    uns = sign = half = wide = ints = words = 0;
    kind = T_INT;
    for (; is_c_type(tok->id); tok = tok->next) {
        words++;
        switch (tok->id) {
        case K_UNSIGNED: uns++; break;
        case K_SIGNED: sign++; break;
        case K_SHORT: half++; break;
        case K_LONG: wide++; break;
        case K_INT: ints++; break;
        case K_CHAR: kind = kind == T_INT ? T_SCHAR : T_VOID; break;
        case K_INT128: kind = kind == T_INT ? T_I128 : T_VOID; break;
        case K_FLOAT: kind = kind == T_INT ? T_FLOAT : T_VOID; break;
        case K_DOUBLE: kind = kind == T_INT ? T_DOUBLE : T_VOID; break;
        }
    }
    if (kind == T_DOUBLE && wide == 1 && words == 2) {
        error_at(t, "there is no type 'long double': 'double' is the "
                 "largest there is");
        return ty_basic[T_DOUBLE];
    }
    if (kind == T_VOID || uns + sign > 1 || half > 1 || wide > 2
        || ints > 1 || (half && wide)
        || (kind != T_INT && (half || wide || ints))
        || ((kind == T_FLOAT || kind == T_DOUBLE) && (uns || sign))) {
        error_at(t, "these words do not name a type together");
        kind = T_INT;
    }
    if (kind == T_SCHAR)
        kind = sign ? T_SCHAR : T_UCHAR;
    else if (kind == T_I128)
        kind += uns;
    else if (kind == T_INT)
        kind = (half ? T_SHORT : wide ? T_LONG : T_INT) + uns;
    return ty_basic[kind];
}

static void declspecs(Spec *sp, int declaration)
{
    int quals, q;
    Token *t;
    int no_auto = 0;          /* auto was said to be none */
    Token *closed;            /* the '}' of a structure's members */
    Type *type, *other;
    Item *it;

    guessed = 0;
    closed = NULL;
    quals = 0;
    type = NULL;
    memset(sp, 0, sizeof *sp);
    sp->tok = tok;
    for (;; type = other) {
        t = tok;
        /* another declaration begins in the line after the '}' of a
         * structure, union or enumeration: its ';' is what is missing */
        if (closed && closed->next == t && t->bol
            && (is_typename(t) || t->id == K_EXPORT || t->id == K_IMPORT
                || t->id == K_MODULE))
            expect(P_SEMI);
        /* words of C99 and C11 before a declaration, which are names here:
         * a declaration does not begin with two names */
        if (declaration && t->kind == TK_IDENT && !t->id
            && is_typename(t->next)
            && (strcmp(t->name->s, "inline") == 0
                || strcmp(t->name->s, "_Noreturn") == 0)) {
            /* where the declaration ends was found without it */
            if (t->name->s[0] == 'i')
                fatal_at(t, "there is no 'inline': the compiler finds out "
                         "which calls to replace by the function");
            fatal_at(t, "there is no '_Noreturn': the word is 'noreturn'");
        }
        switch (t->id) {
        case K_STATIC:
            if (sp->is_static || sp->storage)
                error_at(t, "more than one storage class");
            if (!declaration)
                error_at(t, "'static' is for an object or a function");
            sp->is_static = t;
            tok = t->next;
            other = type;
            continue;
        case K_AUTO:
        case K_REGISTER:
            error_at(t, "there is no '%s': %s", t->name->s,
                     t->id == K_REGISTER
                     ? "the compiler finds out what to keep in registers"
                     : type || is_typename(t->next)
                     ? "the declaration is the same without it"
                     : "write the type of the object");
            no_auto = t->id == K_AUTO;
            tok = t->next;
            other = type;
            continue;
        case K_TYPEDEF: case K_EXTERN:
            if (sp->storage || sp->is_static)
                error_at(t, "more than one storage class");
            sp->storage = t->id;
            tok = t->next;
            other = type;
            continue;
        case K_CONST:
        case K_VOLATILE:
            q = t->id == K_CONST ? Q_CONST : Q_VOLATILE;
            if (quals & q)
                error_at(t, "duplicate '%s'", t->name->s);
            quals |= q;
            tok = t->next;
            other = type;
            continue;
        case K_NORETURN:
            sp->no_return = t;
            tok = t->next;
            other = type;
            continue;
        case K_NODISCARD:
            sp->no_discard = t;
            tok = t->next;
            other = type;
            continue;
        case K_THREAD_LOCAL:
            sp->thread = t;
            tok = t->next;
            other = type;
            continue;
        case K_ALIGNAS:
            alignment(sp);
            other = type;
            continue;
        case K_RESTRICT:
            error_at(t, "'restrict' is for pointers, after the '*'");
            tok = t->next;
            other = type;
            continue;
        case K_STRUCT:
        case K_UNION:
        case K_ENUM:
            sp->has_tag = 1;
            other = tag_spec(sp);
            for (closed = t; closed->next != tok; closed = closed->next)
                ;
            if (closed->id != P_RBRACE)
                closed = NULL;
            break;
        case K_VOID:
        case K_VA_LIST:
            other = t->id == K_VOID ? ty_void : ty_va_list;
            tok = t->next;
            break;
        default:
            if (is_vector_word(t)) {
                sp->vector = t;
                tok = t->next;
                other = type;
                continue;
            }
            if (is_packed(t)) {
                tok = t->next;
                sp->has_tag = sp->packed = 1;
                other = tag_spec(sp);
                sp->packed = 0;
            } else if (is_basic(t->id)) {
                other = basic_type(t->id);
                tok = t->next;
            } else if (is_c_type(t->id)) {
                other = c_type();
            } else if (!type && starts_type(t)) {
                tok = t->next;
                if (tok->id != P_SCOPE && lookup(t->name)) {
                    other = lookup(t->name)->type;
                } else if (tok->id != P_SCOPE && local_tag(t->name)) {
                    other = local_tag(t->name)->type;
                    error_at(t, "'%s' is not a type: write '%s'", t->name->s,
                             local_tag(t->name)->name->s);
                } else {
                    type_wanted = 1;
                    it = use_item(t, &tok);
                    type_wanted = 0;
                    if (it && !it->is_type)
                        other = no_type(t);
                    else if (it)
                        other = item_sym(it, t)->type;
                    else if (renamed_type(t) >= 0)
                        other = ty_basic[renamed_type(t)];
                    else {
                        other = ty_int;
                        guessed = 1;
                    }
                }
                if (other->quals & quals)
                    error_at(t, "duplicate type qualifier");
            } else {
                other = NULL;
            }
        }
        if (!other)
            break;
        if (type) {
            if (ends_name(tok))
                no_word(t);
            error_at(t, "a declaration has only one type");
        }
    }
    sp->empty = sp->tok == tok;
    sp->has_type = type != NULL;
    last_storage = sp->storage;
    if (!type) {
        if (!sp->empty && !no_auto)
            error_at(sp->tok, "declaration without a type");
        type = ty_int;
        guessed = 1;
    }
    if (type->kind == T_ARRAY && (quals & Q_CONST)) {
        for (other = type; other->kind == T_ARRAY; other = other->base)
            ;
        if (other->quals & quals)
            error_at(sp->tok, "duplicate type qualifier");
    }
    if (sp->vector) {
        if (!is_arith(type) || type->kind == T_BOOL || type_size(type) > 8) {
            error_at(sp->vector, "the elements of a vector are integers of "
                     "up to 64 bits, or of type 'float' or 'double', not "
                     "'%s'", type_name(type));
            type = is_arith(type) && type_size(type) == 1 ? ty_uchar : ty_int;
        }
        other = xalloc(sizeof *other);
        *other = *ty_basic[type->kind];
        other->quals = type->quals;
        other->element = 1;
        type = other;
    }
    sp->type = qualified(type, quals);
}

/* `noreturn` in a declaration of something that is not a function. */
static void need_function(const Spec *sp)
{
    if (sp->no_return)
        error_at(sp->no_return, "'noreturn' is only for functions");
    if (sp->no_discard)
        error_at(sp->no_discard, "'nodiscard' is only for functions");
}

/* A function that is declared with these words. */
static void function_words(Sym *s, const Spec *sp)
{
    s->no_return |= sp->no_return != NULL;
    s->no_discard |= sp->no_discard != NULL;
    if (sp->no_discard && s->type->kind == T_FUNC
        && s->type->base->kind == T_VOID)
        error_at(sp->no_discard, "'nodiscard' is for a function with a "
                 "result");
}

static void need_object(const Spec *sp)
{
    if (sp->aligned)
        error_at(sp->aligned, "'alignas' is only for objects and members");
    if (sp->thread)
        error_at(sp->thread, "'thread_local' is only for objects outside of "
                 "functions");
}

/* Frames are aligned to 16 bytes.  A local object that needs more gets a
 * larger place, and new_var finds it in there. */
static void align_local(Sym *s, int align)
{
    if (align < type_align(s->type))
        align = type_align(s->type);
    if (align <= 16)
        return;
    s->align = align;
    s->room = new_sym(S_VAR, NULL, ty_uchar, s->tok);
    s->room->is_local = 1;
}

/* alignas(n) or alignas(type) */
static void alignment(Spec *sp)
{
    long n;

    sp->aligned = tok;
    tok = tok->next;
    expect(P_LPAREN);
    if (is_typename(tok)) {
        n = type_align(type_name_decl());
    } else {
        n = const_int("alignment");
        if (n < 1 || n > 4096 || (n & (n - 1))) {
            error_at(sp->aligned, "an alignment is a power of 2 up to 4096, "
                     "not %ld", n);
            n = 1;
        }
    }
    if (n > sp->align)
        sp->align = (int)n;
    expect(P_RPAREN);
}

/* What a parameter list belongs to. */

/* A parameter list, after its '('. */
/* The only default a parameter can have: `= here()`. */
static void place_of_call(Param *p)
{
    Item *it;
    Token *t;

    t = tok = tok->next;
    it = tok->kind == TK_IDENT && !tok->id && !lookup(tok->name)
        ? use_item(tok, &tok) : NULL;
    if (!it || it->intrinsic != K_HERE || tok->id != P_LPAREN
        || tok->next->id != P_RPAREN)
        fatal_at(t, "a parameter has no default value; only 'here()', the "
                 "place of the call, can stand for one");
    tok = tok->next->next;
    if (p->type->kind != T_PTR
        || !compatible(p->type->base,
                       qualified(std_type("rinka::core", "Location"),
                                 Q_CONST)))
        error_at(t, "a parameter that is 'here()' has to be a "
                 "'const Location *', not '%s'", type_name(p->type));
    p->here = 1;
}

static Type *parameters(Type *ret)
{
    Type *ft, *ty;
    Param *p, **end;
    Spec sp;
    Token *name, *t;
    int saved, array;

    ft = new_type(T_FUNC, ret);
    end = &ft->params;
    if (accept(P_RPAREN))
        return ft;
    saved = in_result;
    in_result = 0;
    enter();
    do {
        if (tok->id == P_ELLIPSIS && ft->params) {
            tok = tok->next;
            ft->variadic = 1;
            break;
        }
        t = tok;
        if (is_name(t) && t->next->id == P_COLON)
            fatal_at(t, "the type of a parameter stands before its name, "
                     "without a ':'");
        if (!starts_type(t))
            fatal_at(t, "expected a parameter declaration before '%s'",
                     t->kind == TK_EOF ? "end of file" : t->name->s);
        declspecs(&sp, 0);
        if (sp.storage)
            error_at(t, "invalid storage class for a parameter");
        need_function(&sp);
        need_object(&sp);
        name = NULL;
        ty = checked_declarator(sp.type, &name);
        if (!name && ends_name(tok->next))
            no_word(tok);             /* int f(int defer) */
        if (ty->kind == T_VOID && !name && !ft->params
            && tok->id == P_RPAREN)
            break;                    /* (void) */
        if (ty->kind == T_VOID) {
            error_at(t, "parameter has type 'void'");
            ty = ty_int;
        }
        array = ty->kind == T_ARRAY;
        if (array)
            ty = ptr_to(ty->base);
        else if (ty->kind == T_FUNC)
            ty = ptr_to(ty);
        p = xalloc(sizeof *p);
        p->type = ty;
        p->array = array;
        p->tok = name ? name : t;
        if (name) {
            p->name = name->name;
            declare(S_VAR, name, ty)->is_local = 1;
        }
        if (tok->id == P_COMMA && tok->next->id == P_ELLIPSIS)
            p->format = sp.type == std_type("rinka::core", "Format")
                && ty == sp.type;
        if (tok->id == P_ASSIGN)
            place_of_call(p);
        p->bad = guessed;
        *end = p;
        end = &p->next;
    } while (accept(P_COMMA));
    ft->scope = leave();
    in_result = saved;
    expect(P_RPAREN);
    return ft;
}

static const Token *slice_end;        /* the ] of the T[] read last */

/* What stands between a type and a name: any number of `*` and [], or as many
 * as end with the first `slices` of the []. */
static Type *pointers(Type *base, int slices)
{
    int quals, q;

    while (slices) {
        if (accept(P_STAR)) {
            base = ptr_to(base);
        } else if (tok->id == P_LBRACK && tok->next->id == P_RBRACK) {
            /* T[] is a slice of T; a name[] after it is an array */
            if (base->kind == T_VOID || base->kind == T_FUNC
                || (base->kind == T_ARRAY && base->len < 0)) {
                error_at(tok, "a slice of elements of type '%s'",
                         type_name(base));
                base = ty_int;
            }
            base = slice_of(base);
            slice_end = tok->next;
            tok = tok->next->next;
            slices--;
        } else {
            break;
        }
        quals = 0;
        while (tok->id == K_CONST || tok->id == K_VOLATILE
               || tok->id == K_RESTRICT) {
            q = tok->id == K_CONST ? Q_CONST : tok->id == K_VOLATILE
                ? Q_VOLATILE : Q_RESTRICT;
            if (quals & q)
                error_at(tok, "duplicate '%s'", tok->name->s);
            quals |= q;
            tok = tok->next;
        }
        base = qualified(base, quals);
    }
    return base;
}

/* In `T[] a, b` both are slices: the type of all names goes to the last []
 * before the first one.  In `T[] *p, a` the `*` is only p's. */
static void whole_type(Spec *sp)
{
    const Token *t;
    int slices;

    slices = 0;
    for (t = tok;; t = t->next) {
        if (t->id == P_LBRACK && t->next->id == P_RBRACK) {
            t = t->next;
            slices++;
        } else if (t->id != P_STAR && t->id != K_CONST
                   && t->id != K_VOLATILE && t->id != K_RESTRICT) {
            break;
        }
    }
    if (slices)
        sp->type = pointers(sp->type, slices);
}

/* Is there a `,` and one more name for the same type? */
static int another_name(const Spec *sp)
{
    if (!accept(P_COMMA))
        return 0;
    if (tok->id == P_LBRACK && tok->next->id == P_RBRACK) {
        error_at(tok, "the [] stands once, before the first name: all of "
                 "them have the type '%s'", type_name(sp->type));
        tok = tok->next->next;
    }
    return 1;
}

/* The vector of len elements of the type base, which `vector` marked. */
static Type *vector_type(Type *base, long len, Token *t)
{
    Type *v;

    if (len < 0 || len * type_size(base) != 16) {
        error_at(t, "a vector has 16 bytes, which are %ld elements of type "
                 "'%s'", 16 / type_size(base),
                 type_name(ty_basic[base->kind]));
        len = 16 / type_size(base);
    }
    v = vector_of(ty_basic[base->kind], len);
    v->quals = base->quals;
    return v;
}

static Type *suffixes(Type *base)
{
    long len;
    Token *t;

    t = tok;
    if (accept(P_LPAREN)) {
        base = parameters(base);
        base->base = suffixes(base->base);
        return base;
    }
    if (accept(P_LBRACK)) {
        len = -1;
        if (tok->id != P_RBRACK) {
            len = const_int("array size");
            if (len <= 0) {
                error_at(t, "array size must be positive");
                len = 1;
            }
        }
        expect(P_RBRACK);
        if (base->element && tok->id != P_LBRACK)
            return vector_type(base, len, t);
        base = suffixes(base);
        if (len > 0 && type_size(base) > 0
            && len > 0x7fffffffffffL / type_size(base)) {
            error_at(t, "array is too large");
            len = 1;
        }
        return array_of(base, len);
    }
    return base;
}

/* Parses a declarator, abstract or not; *name stays NULL if abstract. */
static Type *declarator(Type *base, Token **name)
{
    Token *inside, *after;
    int nest;

    base = pointers(base, -1);
    if (tok->id == P_LPAREN && tok->next->id != P_RPAREN
        && !is_typename(tok->next)) {
        /* the suffixes apply first, so parse them before the inside */
        inside = tok->next;
        for (nest = 0;; tok = tok->next) {
            if (tok->kind == TK_EOF)
                fatal_at(inside, "missing ')' in a declarator");
            if (tok->id == P_LPAREN)
                nest++;
            else if (tok->id == P_RPAREN && --nest == 0)
                break;
        }
        tok = tok->next;
        base = suffixes(base);
        after = tok;
        tok = inside;
        base = declarator(base, name);
        expect(P_RPAREN);
        tok = after;
        return base;
    }
    if (tok->kind == TK_IDENT && !tok->id) {
        *name = tok;
        tok = tok->next;
    }
    return suffixes(base);
}

static Type *checked_declarator(Type *base, Token **name)
{
    Type *ty, *t;
    Token *at;

    at = tok;
    ty = declarator(base, name);
    for (t = ty; t->base && t->kind != T_VECTOR; t = t->base)
        ;
    if (t->element) {
        error_at(at, "a vector needs the number of its elements, as in "
                 "'vector %s v[%ld]'", type_name(ty_basic[t->kind]),
                 16 / type_size(t));
        t->element = 0;
    }
    for (t = ty; t->base; t = t->base) {
        if (t->kind == T_ARRAY
            && (t->base->kind == T_FUNC || !is_complete(t->base)
                || (is_record(t->base) && t->base->rec->flexible))) {
            error_at(at, "array of elements of type '%s'",
                     type_name(t->base));
            return ptr_to(ty_int);
        }
        if (t->kind == T_FUNC
            && (t->base->kind == T_FUNC || t->base->kind == T_ARRAY)) {
            error_at(at, "function returning type '%s'",
                     type_name(t->base));
            return ptr_to(ty_int);
        }
        if (t->kind == T_ARRAY && t->len > 0
            && type_size(t->base) > 0x7fffffffffffL / t->len) {
            error_at(at, "array is too large");
            return ptr_to(ty_int);
        }
    }
    return ty;
}

/* type-name, as in casts and sizeof */
Type *type_name_decl(void)
{
    Spec sp;
    Token *name, *t;
    Type *ty;

    t = tok;
    if (!starts_type(t))
        fatal_at(t, "expected a type name before '%s'",
                 t->kind == TK_EOF ? "end of file" : t->name->s);
    declspecs(&sp, 0);
    if (sp.storage)
        error_at(t, "storage class in a type name");
    need_function(&sp);
    need_object(&sp);
    name = NULL;
    ty = checked_declarator(sp.type, &name);
    if (name)
        error_at(name, "unexpected '%s' in a type name", name->name->s);
    /* (T[]){ ... } is an array, whose length the braces give */
    if (is_slice(ty) && slice_end && slice_end->next == tok
        && tok->id == P_RPAREN && tok->next->id == P_LBRACE)
        ty = array_of(ty->rec->slice, -1);
    return ty;
}

/* ---- initializers ---- */

/* Write n bytes at off, growing the object with zeros. */
void data_put(Data *d, long off, const char *p, long n)
{
    char *np;
    long cap;

    if (off + n > d->cap) {
        cap = (off + n) * 2;
        np = xalloc((size_t)cap);
        if (d->len)
            memcpy(np, d->p, (size_t)d->len);
        d->p = np;
        d->cap = cap;
    }
    memcpy(d->p + off, p, (size_t)n);
    if (off + n > d->len)
        d->len = off + n;
}

/* An initializer that is being parsed.  Constants go into an image of the
 * object; for an automatic object, the rest become stores that follow a
 * copy of the image. */
typedef struct Store {
    long off, size;           /* in bits */
    Node *node;
    struct Store *next;
} Store;

typedef struct Choice {       /* the member of a union that has a value */
    long off;
    const Record *rec;
    const Member *mem;
    struct Choice *next;
} Choice;

typedef struct Init {
    Data *d;
    Sym *obj;                 /* the automatic object, or NULL */
    Store *stores, **end;
    Choice *choices;
    int designated;           /* values need not come in order */
    Node *pending;            /* a value parsed already */
    Node *last;               /* the scalar seen last */
} Init;

static void start_init(Init *in, Sym *obj)
{
    memset(in, 0, sizeof *in);
    in->d = xalloc(sizeof *in->d);
    in->obj = obj;
    in->end = &in->stores;
}

/* Forget the relocations within size bytes at off. */
static void drop_relocs(Data *d, long off, long size)
{
    Reloc **r;

    for (r = &d->relocs; *r;)
        if ((*r)->offset < off + size && (*r)->offset + 8 > off)
            *r = (*r)->next;
        else
            r = &(*r)->next;
}

/* Something else gets a value: forget what these bits were.  Returns
 * whether a store remains that covers more than them. */
static int override(Init *in, long off, long size)
{
    Store **s;
    int covered;

    covered = 0;
    if (!in->designated)
        return 0;
    for (s = &in->stores; *s;) {
        if ((*s)->off >= off && (*s)->off + (*s)->size <= off + size) {
            *s = (*s)->next;
            continue;
        }
        if ((*s)->off < off + size && (*s)->off + (*s)->size > off)
            covered = 1;
        s = &(*s)->next;
    }
    in->end = s;
    return covered;
}

/* A whole subobject gets a value. */
static void clear(Init *in, long off, long size)
{
    Data *d;

    d = in->d;
    if (!in->designated || size <= 0)
        return;
    override(in, off * 8, size * 8);
    drop_relocs(d, off, size);
    if (off < d->len)
        memset(d->p + off, 0, (size_t)(off + size < d->len ? size
                                       : d->len - off));
}

/* The subobject at off, as an lvalue. */
static Node *place(Init *in, long off, Type *ty, Member *m, Token *t)
{
    Node *p, *n;

    if (m && m->is_bits) {
        n = new_node(N_MEMBER, m->type, t);
        n->a = place(in, off - m->offset, ty, NULL, t);
        n->mem = m;
        return n;
    }
    p = new_node(N_ADDR, ptr_to(ty), t);
    p->a = new_var(in->obj, t);
    if (off) {
        n = new_node(N_ADD, p->type, t);
        n->a = p;
        n->b = new_num(off, ty_long, t);
        p = n;
    }
    return new_deref(p, t);
}

static void add_store(Init *in, long off, Type *ty, Member *m, Node *value)
{
    Store *s;

    s = xalloc(sizeof *s);
    s->off = off * 8;
    s->size = type_size(ty) * 8;
    if (m && m->is_bits) {
        s->off += m->bit_off;
        s->size = m->bit_width;
    }
    if (in->obj->type->quals & Q_VOLATILE)
        ty = qualified(ty, Q_VOLATILE);
    s->node = new_store(place(in, off, ty, m, value->tok), value,
                        value->tok);
    *in->end = s;
    in->end = &s->next;
}

static void put_scalar(Init *in, long off, Type *ty, Member *m, Node *n)
{
    char b[16];
    float f;
    double g;
    unsigned long v, mask;
    int i, size, bits;
    Data *d;
    Reloc *r;
    Sym *s;
    long add;

    d = in->d;
    memset(b, 0, sizeof b);
    size = (int)type_size(ty);
    bits = m && m->is_bits;
    if (bits)
        i = override(in, off * 8 + m->bit_off, (long)m->bit_width);
    else
        i = override(in, off * 8, size * 8L);
    if (in->designated && !bits)
        drop_relocs(d, off, (long)size);
    if (i) {
        add_store(in, off, ty, m, n);
    } else if (n->kind == N_NUM) {
        if (!in->obj)
            check_overflow(n);
        v = (unsigned long)n->num;
        if (bits) {
            mask = ~0UL >> (64 - m->bit_width);
            v = (v & mask) << m->bit_off;
            mask <<= m->bit_off;
            for (i = 0; i < size && off + i < d->len; i++)
                v |= (unsigned long)(unsigned char)d->p[off + i] << (i * 8)
                    & ~mask;
        }
        for (i = 0; i < size; i++)
            b[i] = (char)(i < 8 ? v >> (i * 8) & 255 : 0);
        data_put(d, off, b, size);
    } else if (n->kind == N_FNUM) {
        if (ty->kind == T_FLOAT) {
            f = (float)n->fnum;
            memcpy(b, &f, 4);
        } else if (ty->kind == T_DOUBLE) {
            g = (double)n->fnum;
            memcpy(b, &g, 8);
        } else {
            memcpy(b, &n->fnum, 10);
        }
        data_put(d, off, b, size);
    } else if (is_wide_const(n)) {
        for (i = 0; i < 16; i++) {
            v = (unsigned long)(i < 8 ? n->b->num : n->c->num);
            b[i] = (char)(v >> (i % 8 * 8) & 255);
        }
        data_put(d, off, b, 16);
    } else if (size == 8 && const_addr(n, &s, &add) && s) {
        r = xalloc(sizeof *r);
        r->offset = off;
        r->sym = s;
        r->addend = add;
        r->next = d->relocs;
        d->relocs = r;
        data_put(d, off, b, 8);
    } else if (in->obj) {
        add_store(in, off, ty, m, n);
    } else {
        error_at(n->tok, "initializer is not a constant expression");
    }
}

static int char_array(const Type *ty)
{
    return ty->kind == T_ARRAY
        && (ty->base->kind == T_SCHAR || ty->base->kind == T_UCHAR
            || ty->base->kind == T_INT);
}

/* Is the next initializer just a string literal? */
static int lone_string(void)
{
    Token *t;

    for (t = tok; t->kind == TK_STR; t = t->next)
        ;
    return t != tok && (t->id == P_COMMA || t->id == P_RBRACE
                        || t->id == P_SEMI);
}

/* Another initializer in the current brace level? */
static int next_item(void)
{
    if (tok->id != P_COMMA || tok->next->id == P_RBRACE)
        return 0;
    tok = tok->next;
    return 1;
}

static Type *init_string(Init *in, long off, Type *ty)
{
    Data s;
    Type *st;
    Token *t;
    long n, elem;

    t = tok;
    memset(&s, 0, sizeof s);
    st = string_type(t, &s);
    elem = type_size(ty->base);
    if (type_size(st->base) != elem) {
        error_at(t, "string literal does not match the array type");
        return ty->len < 0 ? array_of(ty->base, st->len) : ty;
    }
    if (ty->len < 0)
        ty = array_of(ty->base, st->len);
    n = st->len;
    if (n > ty->len) {
        if (n - 1 > ty->len)
            error_at(t, "string literal is too long for the array");
        n = ty->len;
    }
    clear(in, off, type_size(ty));
    data_put(in->d, off, s.p, n * elem);
    return ty;
}

static Type *init_item(Init *in, long off, Type *ty, Member *m);

/* The first member from m on that an initializer without a designator is
 * for. */
static Member *initialized(Member *m)
{
    while (m && ((!m->name && m->is_bits)
                 || (m->type->kind == T_ARRAY && m->type->len < 0)))
        m = m->next;
    return m;
}

static int is_designator(const Token *t)
{
    return t->id == P_DOT || t->id == P_LBRACK;
}

/* Parse one designator of ty: *i or *m gets what it names.  If that is in
 * an anonymous member, *m is that one, and the designator stays. */
static void designator(Type *ty, long *i, Member **m)
{
    Token *t, *name;

    t = tok;
    tok = t->next;
    if (t->id == P_LBRACK && (ty->kind == T_ARRAY || is_vector(ty))) {
        name = tok;
        *i = const_int("array index");
        if (*i < 0 || (ty->len >= 0 && *i >= ty->len)
            || *i > 0x7fffffffL) {
            error_at(name, "index %ld is outside of the %s", *i,
                     is_vector(ty) ? "vector" : "array");
            *i = 0;
        }
        expect(P_RBRACK);
        return;
    }
    if (t->id == P_LBRACK || !is_record(ty))
        fatal_at(t, "'%s' does not designate a part of type '%s'",
                 t->name->s, type_name(ty));
    name = tok;
    if (name->kind != TK_IDENT)
        fatal_at(name, "expected a member name");
    *m = find_member(ty->rec, name->name);
    if (!*m)
        (void)member_missing_again(name, ty->rec);    /* then all is said */
    if (!*m && member_meant(ty->rec, name->name->s))
        fatal_at(name, "'%s' has no member '%s'; did you mean '%s'?",
                 type_name(ty), name->name->s,
                 member_meant(ty->rec, name->name->s));
    if (!*m)
        fatal_at(name, "'%s' has no member '%s'", type_name(ty),
                 name->name->s);
    if ((*m)->type->kind == T_ARRAY && (*m)->type->len < 0)
        fatal_at(name, "'%s' is an array without a size, which cannot be "
                 "initialized", name->name->s);
    if ((*m)->name)
        tok = name->next;
    else
        tok = t;
}

/* The union at off gets a value for member m. */
static void choose(Init *in, long off, Type *ty, const Member *m)
{
    Choice *c;

    for (c = in->choices; c; c = c->next)
        if (c->off == off && c->rec == ty->rec) {
            if (c->mem != m)
                clear(in, off, type_size(ty));
            c->mem = m;
            return;
        }
    c = xalloc(sizeof *c);
    c->off = off;
    c->rec = ty->rec;
    c->mem = m;
    c->next = in->choices;
    in->choices = c;
}

/* The elements of an aggregate, with its braces already handled.  Unless
 * there were braces, this ends where the aggregate does, or before a
 * designator, which is for something outside; but it starts with the
 * designator if `inside` is set. */
/* Has a missing `,` made one element of two?  `"a" "b"` is one string and
 * `1 -2` is a difference, which a list of several elements rarely means.
 * Parentheses say that it is meant, and so does `1 - 2`.  A string that
 * goes on in the next line is taken as meant, except in an array, where the
 * next line may as well be the next element. */
static void check_element(const Token *t, const Token *end, int array)
{
    const Token *before;
    int depth, cast;

    before = NULL;
    cast = 0;
    for (depth = 0; t != end && t->kind != TK_EOF; before = t, t = t->next) {
        /* `(int) -3` converts and does not subtract: its parentheses hold
         * a type and follow no operand, as those of `sizeof(int)` do */
        if (depth == 0 && t->kind == TK_PUNCT && t->id == P_LPAREN)
            cast = is_typename(t->next)
                && (!before || (before->kind == TK_PUNCT
                                && before->id != P_RPAREN
                                && before->id != P_RBRACK));
        if (t->kind == TK_PUNCT && (t->id == P_LPAREN || t->id == P_LBRACK
                                    || t->id == P_LBRACE))
            depth++;
        else if (t->kind == TK_PUNCT && (t->id == P_RPAREN
                                         || t->id == P_RBRACK
                                         || t->id == P_RBRACE))
            depth--;
        else if (depth != 0 || !before)
            continue;
        else if (t->kind == TK_STR && before->kind == TK_STR
                 && (array || !t->bol))
            error_at(t, "this string and the one before it are one element: "
                     "write ',' between two, or parentheses around both if "
                     "that is meant");
        else if (t->kind == TK_PUNCT && t->id == P_MINUS && t->space
                 && !t->next->space
                 && (before->kind != TK_PUNCT || before->id == P_RBRACK
                     || (before->id == P_RPAREN && !cast))
                 && !(before->kind == TK_IDENT && before->id))
            error_at(t, "this '-' subtracts, and makes one element: write "
                     "',' before it if these are two, or a space after it");
    }
}

static Type *init_elements(Init *in, long off, Type *ty, int braced,
                           int inside)
{
    long i, len, at;
    Member *m;
    Type *part;
    int array, full, first;
    Token *t;

    array = ty->kind == T_ARRAY || is_vector(ty);
    i = len = 0;
    first = 1;
    m = is_record(ty) ? initialized(ty->rec->members) : NULL;
    for (;;) {
        t = tok;
        if (inside || (braced && is_designator(tok))) {
            in->designated = 1;
            designator(ty, &i, &m);
            inside = 1;
        }
        if (!array && !m)
            fatal_at(t, "'%s' has no member to initialize", type_name(ty));
        part = array ? ty->base : m->type;
        at = off + (array ? i * type_size(part) : m->offset);
        if (ty->kind == T_UNION)
            choose(in, off, ty, m);
        if (inside && is_designator(tok)) {
            init_elements(in, at, part, 0, 1);
        } else {
            if (inside)
                expect(P_ASSIGN);
            init_item(in, at, part, m);
        }
        if (!first || tok->id == P_COMMA)
            check_element(t, tok, array);
        first = 0;
        inside = 0;
        if (array) {
            i++;
            if (i > len)
                len = i;
            full = ty->len >= 0 && i >= ty->len;
        } else {
            m = ty->kind == T_UNION ? NULL : initialized(m->next);
            full = !m;
        }
        if (tok->id != P_COMMA || tok->next->id == P_RBRACE)
            break;
        if (is_designator(tok->next) ? !braced : full)
            break;
        tok = tok->next;
    }
    return array && ty->len < 0 ? array_of(ty->base, len) : ty;
}

/* Does a list of initializers begin here? */
static int initializers(void)
{
    if (!accept(P_LBRACE))
        return 0;
    if (tok->id == P_RBRACE)
        fatal_at(tok, "an initializer cannot be empty: {0} sets all to 0");
    return 1;
}

/* Is `0` all that stands between these braces?  Then all is zeros, whatever
 * the first member is, and private members get no other value by that than
 * they have in an object outside of functions. */
static int all_zeros(const Type *ty)
{
    const Token *end;

    if ((!is_record(ty) && ty->kind != T_ARRAY && !is_vector(ty))
        || !is_complete(ty) || tok->kind != TK_NUM || strcmp(tok->name->s, "0") != 0)
        return 0;
    end = tok->next->id == P_COMMA ? tok->next->next : tok->next;
    return end->id == P_RBRACE;
}

static Type *init_item(Init *in, long off, Type *ty, Member *m)
{
    Token *t;
    Node *n, *ptr, *len;
    int braced;

    t = tok;
    braced = !in->pending && initializers();
    if (braced && all_zeros(ty)) {
        clear(in, off, type_size(ty));
        data_put(in->d, off, "", 1L);
        tok = tok->next;
    } else if (!in->pending && char_array(ty) && lone_string()
        && (type_size(ty->base) == 1) == (tok->name->s[0] != 'L')) {
        ty = init_string(in, off, ty);
    } else if (ty->kind == T_ARRAY || is_record(ty) || is_vector(ty)) {
        if (braced)
            clear(in, off, type_size(ty));
        else if (!in->pending && is_vector(ty) && tok->id != P_LBRACE)
            in->pending = assignment();
        else if (is_record(ty) && !in->pending && tok->id != P_LBRACE
                 && (!lone_string() || is_slice(ty)))
            in->pending = decay(assignment());
        n = in->pending;
        if (n && is_slice(ty) && slice_parts(n, ty, &ptr, &len)) {
            /* an array, as the slice of all its elements */
            in->pending = NULL;
            clear(in, off, type_size(ty));
            put_scalar(in, off, ptr->type, ty->rec->members, ptr);
            put_scalar(in, off + 8, ty_ulong, ty->rec->members->next, len);
            return ty;
        }
        if (n && is_slice(ty) && is_slice(n->type)
            && slice_conv(n, ty, t))
            n = in->pending = slice_conv(n, ty, t);
        if (n && (is_record(ty) || is_vector(ty))
            && compatible(unqual(ty), n->type)) {
            in->pending = NULL;
            clear(in, off, type_size(ty));
            if (in->obj)
                add_store(in, off, unqual(ty), NULL, n);
            else
                error_at(t, "initializer is not a constant expression");
            return ty;
        }
        ty = init_elements(in, off, ty, braced, 0);
    } else {
        t = tok;
        n = in->pending;
        in->pending = NULL;
        if (!n)
            n = assignment();
        n = assign_conv(n, ty, t, "initialization");
        put_scalar(in, off, ty, m, n);
        in->last = n;
    }
    if (braced) {
        if (next_item())
            fatal_at(tok, "too many initializers");
        accept(P_COMMA);
        expect(P_RBRACE);
    }
    return ty;
}

/* The value of a const object is a constant expression if its initializer
 * is one. */
static void set_constant(Sym *s, Node *n)
{
    Sym *to;
    long off;

    if (s->type->quals != Q_CONST)
        return;
    if (n->kind == N_NUM || n->kind == N_FNUM || is_wide_const(n))
        s->constant = n;
    /* an address that the linker fills in.  What std keeps to itself has
     * no name that this unit could use. */
    else if (s->type->kind == T_PTR && !s->foreign
             && const_addr(n, &to, &off) && to)
        s->constant = n;
}

/* The initializer of an array or a structure is an expression. */
static void not_in_braces(Type *ty)
{
    Token *t;
    int errors;

    t = tok;
    errors = error_count;
    assignment();
    if (error_count == errors)
        error_at(t, "initializer for '%s' must be enclosed in braces",
                 type_name(ty));
}

static Type *init_static(Sym *s, Type *ty)
{
    Init in;

    start_init(&in, NULL);
    if ((ty->kind == T_ARRAY || is_record(ty) || is_vector(ty))
        && tok->id != P_LBRACE && !is_slice(ty)
        && !(char_array(ty) && tok->kind == TK_STR)) {
        not_in_braces(ty);
    } else {
        unevaluated += s->foreign;    /* it only needs type and value */
        ty = init_item(&in, 0, ty, NULL);
        unevaluated -= s->foreign;
    }
    s->data = in.d;
    s->defined = 1;
    if (is_scalar(ty) && in.last)
        set_constant(s, in.last);
    return ty;
}

static Node *stmt_expr(Node *e)
{
    Node *n;

    n = new_node(N_EXPR, NULL, e->tok);
    n->a = e;
    return n;
}

/* Join n stores, not nesting them deeply. */
static Node *join_stores(Store **s, long n)
{
    Node *a;

    if (n == 1) {
        a = (*s)->node;
        *s = (*s)->next;
        return a;
    }
    a = join_stores(s, n / 2);
    return new_comma(a, join_stores(s, n - n / 2));
}

static int is_stored(const Init *in, long off, long size)
{
    const Store *s;

    for (s = in->stores; s; s = s->next)
        if (s->off <= off * 8 && s->off + s->size >= (off + size) * 8)
            return 1;
    return 0;
}

/* Collect the parts of ty at off that no store of `in` sets, as stores in
 * `rest`; returns 0 if that is not worthwhile. */
static int few_constants(const Init *in, Init *rest, long off, Type *ty,
                         int *count)
{
    Member *m;
    Node *n;
    Data *d;
    unsigned long v;
    long i, size;
    long double x;
    float f;
    double g;

    size = type_size(ty);
    if (is_stored(in, off, size))
        return 1;
    if (ty->kind == T_ARRAY) {
        for (i = 0; i < ty->len; i++)
            if (!few_constants(in, rest, off + i * type_size(ty->base),
                               ty->base, count))
                return 0;
        return 1;
    }
    if (ty->kind == T_STRUCT) {
        for (m = ty->rec->members; m; m = m->next)
            if (m->is_bits || !few_constants(in, rest, off + m->offset,
                                             m->type, count))
                return 0;
        return 1;
    }
    if (ty->kind == T_UNION || ty->kind == T_LDOUBLE || is_wide(ty)
        || is_vector(ty) || ++*count > 8)
        return 0;
    d = in->d;
    v = 0;
    for (i = 0; i < size && off + i < d->len; i++)
        v |= (unsigned long)(unsigned char)d->p[off + i] << (i * 8);
    if (is_floating(ty)) {
        if (ty->kind == T_FLOAT) {
            memcpy(&f, &v, 4);
            x = f;
        } else {
            memcpy(&g, &v, 8);
            x = g;
        }
        n = new_node(N_FNUM, unqual(ty), in->obj->tok);
        n->fnum = x;
    } else {
        n = new_num((long)v, unqual(ty), in->obj->tok);
    }
    add_store(rest, off, unqual(ty), NULL, n);
    return 1;
}

/* The const object s in a function has been initialized: if all its values
 * are constant, it exists only once, and nothing is left to do. */
static int is_constant_object(Sym *s, Init *in)
{
    const Type *t;

    for (t = s->type; t->kind == T_ARRAY; t = t->base)
        ;
    if (!s->name || !(t->quals & Q_CONST) || (t->quals & Q_VOLATILE)
        || in->stores)
        return 0;
    s->room = NULL;
    make_static(s, s->name->s);
    s->data = in->d;
    s->defined = 1;
    return 1;
}

/* An expression that sets s to the initializer that follows, in braces or
 * a string; NULL if s is constant. */
static Node *init_object(Sym *s, Token *t)
{
    Init in, rest;
    Node *set, *n;
    Sym *image;
    Store *st;
    long count;
    int constants;

    start_init(&in, s);
    if (tok->id != P_LBRACE && !(char_array(s->type) && tok->kind == TK_STR)) {
        not_in_braces(s->type);
    } else {
        s->type = init_item(&in, 0, s->type, NULL);
        if (is_constant_object(s, &in))
            return NULL;
    }
    allocate(s);
    set = NULL;
    start_init(&rest, s);
    constants = 0;
    if (!in.stores || in.d->relocs
        || !few_constants(&in, &rest, 0, s->type, &constants)) {
        image = new_static(unqual(s->type), ".Linit");
        image->data = in.d;
        image->defined = 1;
        image->referenced = !unevaluated && !only_checked;
        n = new_node(N_VAR, image->type, t);
        n->sym = image;
        set = new_store(new_var(s, t), n, t);
    } else if (rest.stores) {
        *rest.end = in.stores;
        in.stores = rest.stores;
    }
    count = 0;
    for (st = in.stores; st; st = st->next)
        count++;
    if (count) {
        st = in.stores;
        n = join_stores(&st, count);
        set = set ? new_comma(set, n) : n;
    }
    return set;
}

/* The initializer of an object in a function; NULL if that is constant. */
static Node *init_auto(Sym *s, Token *t)
{
    Init in;
    Node *r;
    Sym *whole;
    int braced;

    if (s->type->kind == T_ARRAY
        || (is_record(s->type) && tok->id == P_LBRACE)) {
        r = init_object(s, t);
        return r ? stmt_expr(r) : NULL;
    }
    if (is_vector(s->type) && tok->id == P_LBRACE) {
        /* its elements go to an object of their own, so that only whole
         * vectors are stored in s, and a register can hold it */
        whole = new_sym(S_VAR, NULL, unqual(s->type), t);
        whole->is_local = 1;
        r = init_object(whole, t);
        allocate(s);
        return stmt_expr(new_comma(r, new_store(new_var(s, t),
                                                new_var(whole, t), t)));
    }
    braced = initializers();
    r = assign_conv(assignment(), s->type, t, "initialization");
    if (braced) {
        if (next_item())
            fatal_at(tok, "too many initializers");
        accept(P_COMMA);
        expect(P_RBRACE);
    }
    if (is_scalar(s->type)) {
        set_constant(s, r);
        start_init(&in, s);
        put_scalar(&in, 0, s->type, NULL, r);
        if (is_constant_object(s, &in))
            return NULL;
    }
    allocate(s);
    return stmt_expr(new_store(new_var(s, t), r, t));
}

/* The object that (ty){ ... } stands for; the braces come next. */
Node *compound_literal(Type *ty, Token *t)
{
    Sym *s;
    Node *n, *set;

    if (tok->id != P_LBRACE)
        expect(P_LBRACE);
    if (ty->kind == T_FUNC || ty->kind == T_VOID
        || (ty->kind != T_ARRAY && !is_complete(ty)))
        fatal_at(t, "compound literal of type '%s'", type_name(ty));
    if (!cur_func) {
        s = new_static(ty, ".Lobject");
        s->type = init_static(s, ty);
        return new_var(s, t);
    }
    s = new_sym(S_VAR, NULL, ty, t);
    s->is_local = 1;
    align_local(s, 0);
    if (is_scalar(ty)) {
        allocate(s);
        expect(P_LBRACE);
        n = assign_conv(assignment(), ty, t, "initialization");
        if (next_item())
            fatal_at(tok, "too many initializers");
        accept(P_COMMA);
        expect(P_RBRACE);
        set = new_store(new_var(s, t), n, t);
    } else {
        set = init_object(s, t);
    }
    n = new_node(N_ADDR, ptr_to(s->type), t);
    n->a = new_var(s, t);
    return new_deref(new_comma(set, n), t);
}

/* ---- declarations ---- */

static void static_assertion(void)
{
    Token *t;
    long v;
    Buf b;

    t = tok;
    tok = t->next;
    expect(P_LPAREN);
    v = const_int("static assertion");
    if (accept(P_COMMA)) {
        if (tok->kind != TK_STR)
            fatal_at(tok, "expected a string literal before '%s'",
                     tok->kind == TK_EOF ? "end of file" : tok->name->s);
        memset(&b, 0, sizeof b);
        for (; tok->kind == TK_STR; tok = tok->next) {
            buf_putc(&b, ' ');
            buf_puts(&b, tok->name->s);
        }
        if (!v)
            error_at(t, "static assertion failed:%s", b.p);
        free(b.p);
    } else if (!v) {
        error_at(t, "static assertion failed");
    }
    expect(P_RPAREN);
    expect(P_SEMI);
}

/* An object whose type is not complete where it is declared. */
static void incomplete_object(Token *name, Type *ty)
{
    error_at(name, "'%s' has incomplete type '%s'", name->name->s,
             type_name(ty));
    if (is_record(ty) && has_layout(ty))
        note_at(name, "the members of '%s' are known only to its module: "
                "other modules use pointers to it, as in '%s *%s'",
                type_name(unqual(ty)), type_name(unqual(ty)), name->name->s);
    else
        note_hidden(ty, name);
}

static void declare_typedef(Token *name, Type *ty)
{
    Item *it;

    /* not one that plain_typedef has declared */
    it = at_file() ? own_item(cur_mod, name->name) : NULL;
    if (!(it && it->sym && it->sym->tag && it->sym->type == ty))
        declare(S_TYPEDEF, name, ty);
    if (is_record(ty) && !ty->rec->tag && !is_slice(ty))
        ty->rec->tag = name->name;
    /* `typedef struct FILE FILE;`: it is known by the shorter name */
    if (is_record(ty) && !ty->quals && ty->rec->tag && ty->rec->item
        && ty->rec->tag != name->name
        && plain_name(ty->rec->tag) == name->name)
        ty->rec->known_as = own_item(cur_mod, name->name);
    if (ty->en && !ty->en->tag) {
        ty->en->tag = name->name;
        ty->en->item = it;            /* its path is that of this name */
    }
    if (tok->id == P_ASSIGN)
        fatal_at(tok, "typedef '%s' is initialized", name->name->s);
}

/* `int a[3] { 1, 2, 3 };` has left out the `=`: say so, and go on as if it
 * were there. */
static int lacks_assign(void)
{
    /* on a line of its own it begins a block, and the ';' is missing */
    if (tok->id != P_LBRACE || tok->bol)
        return 0;
    error_at(tok, "expected '=' before '{'");
    return 1;
}

/* Is it a structure such as Text of std::rinka?  Only its functions know all
 * of its members, and none of them sets one up: one of zeros is an empty one.
 * So is a mutex, unless pthread_mutex_init sets it.  The result is 2 for a
 * structure that has a member of such a type. */
int begins_as_zeros(const Type *ty)
{
    const Member *m;

    if (std_file || cur_func->sym->foreign || ty->kind != T_STRUCT)
        return 0;
    m = ty->rec->members;
    if (ty->rec->item && is_lock_module(ty->rec->mod->path))
        return m != NULL;
    if (ty->rec->item && is_zeros_module(ty->rec->mod->path))
        return m != NULL;
    for (; m; m = m->next)
        if (begins_as_zeros(m->type))
            return 2;
    return 0;
}

static void local_declarator(Spec *sp, Type *ty, Token *name, Node ***end)
{
    Sym *s;
    Node *n;
    int before;

    if (ty->kind != T_FUNC || sp->storage == K_TYPEDEF)
        need_function(sp);
    if (sp->storage == K_TYPEDEF) {
        need_object(sp);
        declare_typedef(name, ty);
        return;
    }
    if (ty->kind == T_FUNC || sp->storage == K_EXTERN) {
        /* `Thing t();` is meant to be an object more often than not */
        if (ty->kind == T_FUNC)
            error_at(name, "a function is declared outside of functions; an "
                     "object is declared without the '()'");
        s = declare_linked(name, ty);
        function_words(s, sp);
        s->is_tls |= sp->thread != NULL;
        if (tok->id == P_ASSIGN)
            fatal_at(tok, "'%s' has linkage and cannot be initialized here",
                     name->name->s);
        return;
    }
    s = declare(S_VAR, name, ty);
    if (sp->is_static) {
        /* it exists once, and keeps its value from call to call */
        make_static(s, name->name->s);
        s->is_tls = sp->thread != NULL;
        if (s->align < sp->align)
            s->align = sp->align;
        if (tok->id == P_ASSIGN || lacks_assign()) {
            if (tok->id == P_ASSIGN)
                tok = tok->next;
            s->type = init_static(s, ty);
        } else {
            s->tentative = 1;
        }
        if (!is_complete(s->type)) {
            incomplete_object(name, s->type);
            exit(1);
        }
        return;
    }
    s->is_local = 1;
    if (ty->kind == T_ARRAY || is_complete(ty))
        align_local(s, sp->align);
    if (sp->thread)
        error_at(sp->thread, "a local object belongs to its thread anyway");
    if (tok->id == P_ASSIGN || lacks_assign()) {
        if (ty->kind != T_ARRAY && !is_complete(ty)) {
            incomplete_object(name, ty);
            if (!has_layout(ty))
                exit(1);
            s->bad = 1;               /* its uses are not blamed */
            poison_part();
        }
        if (tok->id == P_ASSIGN)
            tok = tok->next;
        /* `FILE f = fopen(...)`: a value with one `*` more or less says
         * that the type of the variable is not what was meant, and so
         * would every use of it */
        before = tok->id == P_LBRACE ? -1 : mismatches;
        n = init_auto(s, name);
        if (before >= 0 && before != mismatches)
            s->bad = 1;
        if (n) {
            **end = n;
            *end = &n->next;
        }
        return;
    }
    s->bare = begins_as_zeros(ty);
    if (is_complete(ty))
        allocate(s);
    if (!is_complete(s->type)) {
        incomplete_object(name, s->type);
        s->type = ty_int;
        s->bad = 1;
        allocate(s);
    }
}

static void need_name(Token *name)
{
    if (!name) {
        no_word(tok);
        fatal_at(tok, "expected an identifier before '%s'",
                 tok->kind == TK_EOF ? "end of file" : tok->name->s);
    }
}

static void check_empty_decl(Spec *sp)
{
    if (!sp->has_tag) {
        error_at(sp->tok, "declaration declares nothing");
        lacks_name();
    }
    need_function(sp);
    need_object(sp);
}

/* Can t follow a name that is being declared? */
static int declares(const Token *t)
{
    return t->id == P_ASSIGN || t->id == P_COMMA || t->id == P_SEMI
        || t->id == P_LBRACK;
}

/* Appends the code for initializers at *end. */
static void local_declaration(Node ***end, int in_for)
{
    Spec sp;
    Type *ty;
    Token *name, *t;
    int errors, was_guessed;

    if (tok->id == K_STATIC_ASSERT) {
        static_assertion();
        return;
    }
    declspecs(&sp, 1);
    if (in_for && (sp.storage || sp.is_static || tok->id == P_SEMI))
        error_at(sp.tok, "a declaration in 'for' must declare variables");
    if (tok->id == P_SEMI) {
        check_empty_decl(&sp);
        tok = tok->next;
        return;
    }
    errors = error_count;
    whole_type(&sp);
    for (;;) {
        name = NULL;
        ty = checked_declarator(sp.type, &name);
        need_name(name);
        if (in_for && ty->kind == T_FUNC && !sp.storage)
            error_at(name, "a declaration in 'for' must declare variables");
        /* after an error in what is around the name, its type is as
         * good as made up */
        was_guessed = guessed;
        if (error_count != errors)
            guessed = 1;
        local_declarator(&sp, ty, name, end);
        guessed = was_guessed;
        if (tok->id != P_COMMA)
            break;
        /* `int n = 0,` and on the next line a statement, as it begins
         * with a word of the language or a name that this block has
         * already: the `,` is taken for the `;` that it should be */
        t = tok->next;
        if (t->bol && !in_for
            && (t->kind == TK_IDENT && !t->id
                ? local_lookup(t->name)
                  || (ends_expression(t) && !declares(t->next))
                : ends_expression(t))) {
            error_at(tok, "this ',' ends the line, but not the declaration: "
                     "is ';' meant?");
            tok->id = P_SEMI;
            break;
        }
        /* `int n = 0, FILE *f = ...`: a second type in the same line */
        if (!t->bol && !in_for && is_typename(t)
            && !(t->kind == TK_IDENT && !t->id && declares(t->next))) {
            if (ends_name(t->next))
                no_word(t);
            error_at(tok, "this ',' is followed by another type, and a "
                     "declaration has one: is ';' meant?");
            tok->id = P_SEMI;
            break;
        }
        errors = error_count;
        another_name(&sp);
    }
    expect(P_SEMI);
}

/* Can it be that a function of std, which is compiled already, only
 * computes with its arguments?  Then its body is compiled once more, and
 * not put out, so that its calls can be expanded in place as those of the
 * program's own functions.  ir.c decides; this keeps the most from getting
 * there, by what is quick to see: the body is short and has no loop, and no
 * memory that is reached through a pointer or an index.  A function that is
 * only RinkaC's (`rinkas`) may use memory. */
static int may_compute(const Token *t, const Token *end, int rinkas)
{
    int n;

    if (!opt_level || !opt_expand_std)
        return 0;
    for (n = 0; t != end; t = t->next) {
        if (++n > 100 || t->kind == TK_STR)
            return 0;
        switch (t->id) {
        case P_ARROW: case P_LBRACK:
            if (rinkas)
                break;
            return 0;
        case K_FOR: case K_WHILE: case K_DO: case K_GOTO:
            return 0;
        case K_ASM:                   /* only what finds a bit */
            t = t->next->next;
            if (strncmp(t->name->s, "\"bs", 3) != 0)
                return 0;
        }
    }
    return 1;
}

static void function_definition(Spec *sp, Type *ft, Token *name)
{
    Sym *s;
    Body *b;
    int is_main, void_main;

    if (sp->storage && sp->storage != K_EXTERN)
        error_at(name, "invalid storage class for function '%s'",
                 name->name->s);
    is_main = cur_mod == root_mod && strcmp(name->name->s, "main") == 0;
    void_main = is_main && ft->base->kind == T_VOID;
    if (void_main)
        ft->base = ty_int;            /* and it returns 0 */
    else if (is_main && unqual(ft->base) != ty_int)
        error_at(name, "'main' returns an 'int' or nothing");
    s = declare_linked(name, ft);
    check_head(s);
    s->is_main = is_main;
    s->void_main = void_main;
    function_words(s, sp);
    if (s->defined)
        error_at(name, "redefinition of '%s'", name->name->s);
    if (!is_foreign(cur_mod))
        s->foreign = 0;               /* the program has its own */
    b = xalloc(sizeof *b);
    b->sym = s;
    b->type = ft;
    b->name = name;
    b->start = tok;
    b->mod = cur_mod;
    if (tok->id != P_LBRACE)
        expect(P_LBRACE);
    tok = skip_group(tok);
    if (s->foreign) {
        if (!ft->variadic && may_compute(b->start, tok, s->rinkas))
            s->body = b;              /* to expand it where it is called */
        return;
    }
    s->defined = 1;
    s->body = b;
    *bodies_end = b;
    bodies_end = &b->next;
}

/* unittest "name" { ... }, which becomes a function without a name. */
static void test_block(void)
{
    Test *test, *o;
    Body *b;
    Type *ft;
    Sym *s;
    char *label;

    test = xalloc(sizeof *test);
    test->tok = tok;
    test->mod = cur_mod;
    tok = tok->next;
    if (tok->kind == TK_STR) {
        test->name = tok;
        tok = tok->next;
        if (strcmp(test->name->name->s, "\"\"") == 0)
            error_at(test->name, "the name of a 'unittest' is empty: say "
                     "what it checks, or leave the name out");
        for (o = tests; o; o = o->next)
            if (o->mod == cur_mod && o->name
                && o->name->name == test->name->name) {
                error_at(test->name, "another 'unittest' of this module has "
                         "the name %s", test->name->name->s);
                note_at(o->name, "it is here");
                break;
            }
    }
    test->chosen = opt_unittest
        && (!test_filter || (test->name
                             && strstr(test->name->name->s, test_filter)));
    ft = new_type(T_FUNC, ty_void);
    s = new_sym(S_FUNC, intern_str("unittest"), ft, test->tok);
    label = xalloc(32);
    sprintf(label, "unittest.%d", ++static_count);
    s->label = label;
    s->is_static = s->has_linkage = s->defined = 1;
    test->sym = s;
    b = xalloc(sizeof *b);
    b->sym = s;
    b->type = ft;
    b->name = test->tok;
    b->start = tok;
    b->mod = cur_mod;
    b->test = test;
    tok = skip_group(tok);
    s->body = b;
    *bodies_end = b;
    bodies_end = &b->next;
    *tests_end = test;
    tests_end = &test->next;
}

/* Warn of the functions and objects that only their own module could use,
 * and that the program never names.  Constants are left alone: they are
 * often declared as a set of which not all are needed.  The list has the
 * last one first. */
static void unused_items(const Module *m)
{
    const Item *it, **all;
    size_t n, i;

    n = 0;
    for (it = m->items; it; it = it->in_module)
        n++;
    if (!n)
        return;
    all = xalloc(n * sizeof *all);
    i = n;
    for (it = m->items; it; it = it->in_module)
        all[--i] = it;
    for (i = 0; i < n; i++) {
        it = all[i];
        if (it->kind != I_DECL || it->exported || it->used || it->has_extern
            || it->is_type || it->tag || !it->sym
            || (it->sym->kind != S_FUNC && it->sym->kind != S_VAR)
            || (it->sym->kind == S_VAR && it->sym->type->quals & Q_CONST)
            || (m == root_mod && strcmp(it->name->s, "main") == 0))
            continue;
        warn_at(it->tok, "'%s' is never used", it->name->s);
    }
}

static void check_unused_items(void)
{
    const Module *m;

    for (m = modules; m; m = m->next)
        if (!m->is_std && !is_foreign(m))
            unused_items(m);
}

/* The main that runs the unittests. */
static void test_main(void)
{
    Func f;
    Test *test;
    Node *n, *call, **end;
    Token *t;

    t = read_tokens(root_mod->file, ";", 1);
    tok = t;
    cur_mod = std_mod;
    memset(&f, 0, sizeof f);
    f.sym = new_sym(S_FUNC, intern_str("main"), new_type(T_FUNC, ty_int), t);
    f.sym->label = "main";
    f.sym->is_main = f.sym->has_linkage = f.sym->defined = 1;
    f.param_syms = xalloc(sizeof *f.param_syms);
    f.end = t;
    f.body = new_node(N_BLOCK, NULL, t);
    cur_func = &f;
    end = &f.body->a;
    for (test = tests; test; test = test->next) {
        if (!test->chosen)
            continue;
        call = new_node(N_CALL, ty_void, t);
        call->a = decay(parse_in(std_mod, "std::runtime::tests::run_test",
                                 t));
        call->b = n = decay(new_var(test->sym, t));
        n = n->next = name_of_file(test->tok);
        n = n->next = new_num((long)test->tok->line, ty_int, t);
        n->next = decay(parse_in(std_mod, test->name
                                 ? test->name->name->s : "\"\"", t));
        *end = stmt_expr(call);
        end = &(*end)->next;
    }
    if (end == &f.body->a && test_filter)
        die("no 'unittest' has '%s' in its name", test_filter);
    *end = new_node(N_RETURN, NULL, t);
    (*end)->a = parse_in(std_mod, "std::runtime::tests::finish_tests()", t);
    gen_function(&f);
    cur_func = NULL;
}

/* Does n contain a jump to the label? */
static int jumps_to(const Node *n, int label)
{
    for (; n; n = n->next)
        switch (n->kind) {
        case N_JUMP:
            if (n->label == label)
                return 1;
            break;
        case N_BLOCK:
            if (jumps_to(n->a, label))
                return 1;
            break;
        case N_IF:
        case N_SWITCH:
        case N_LOOP:
            if (jumps_to(n->b, label) || jumps_to(n->c, label))
                return 1;
        }
    return 0;
}

int calls_noreturn(const Node *n)
{
    if (n->kind == N_COMMA)
        return calls_noreturn(n->a) || calls_noreturn(n->b);
    if (n->kind == N_COND)            /* whichever it is, after its test */
        return calls_noreturn(n->a)
            || (calls_noreturn(n->b) && calls_noreturn(n->c));
    if (n->kind == N_CAST)
        return calls_noreturn(n->a);
    return n->kind == N_CALL && n->a->kind == N_ADDR
        && n->a->a->kind == N_VAR && n->a->a->sym->no_return;
}

/* Can control reach the end of the statements, if it can reach their
 * start?  The answer is yes when in doubt. */
static int finishes(const Node *n, int start)
{
    int body;

    for (; n; n = n->next)
        switch (n->kind) {
        case N_LABEL:
            start = 1;
            break;
        case N_JUMP:
        case N_RETURN:
            start = 0;
            break;
        case N_EXPR:
            start = start && !calls_noreturn(n->a);
            break;
        case N_BLOCK:
            start = finishes(n->a, start);
            break;
        case N_IF:
            body = finishes(n->b, start);
            start = n->c ? finishes(n->c, start) : start;
            start |= body;
            break;
        case N_LOOP:
            body = finishes(n->c, start);
            if (n->post)
                start = body || jumps_to(n->c, n->cont);
            else
                start |= body;
            if (!n->a || (n->a->kind == N_NUM && n->a->num))
                start = 0;
            start |= jumps_to(n->c, n->brk);
            break;
        case N_SWITCH:
            start = finishes(n->b, 0) || (start && !n->label)
                || jumps_to(n->b, n->brk);
        }
    return start;
}

/* ---- defer ---- */

static int copied_label(const Defer *d, int base, int label)
{
    return label > d->first && label <= d->last ? label - d->first + base
        : label;
}

/* A copy of the statements of d, with labels of their own after base.  The
 * expressions are the same, as nothing changes them. */
static Node *copy_statements(const Defer *d, int base, const Node *n)
{
    Node *first, **end;
    Case *c, *k, **cases;

    first = NULL;
    for (end = &first; n; n = n->next, end = &(*end)->next) {
        *end = xalloc(sizeof **end);
        **end = *n;
        (*end)->next = NULL;
        (*end)->label = copied_label(d, base, n->label);
        (*end)->brk = copied_label(d, base, n->brk);
        (*end)->cont = copied_label(d, base, n->cont);
        switch (n->kind) {
        case N_BLOCK:
            (*end)->a = copy_statements(d, base, n->a);
            break;
        case N_SWITCH:
            cases = &(*end)->cases;
            for (c = n->cases; c; c = c->next) {
                k = xalloc(sizeof *k);
                k->value = c->value;
                k->label = copied_label(d, base, c->label);
                *cases = k;
                cases = &k->next;
            }
            (*end)->b = copy_statements(d, base, n->b);
            break;
        case N_IF:
            (*end)->b = copy_statements(d, base, n->b);
            (*end)->c = copy_statements(d, base, n->c);
            break;
        case N_LOOP:
            (*end)->c = copy_statements(d, base, n->c);
        }
    }
    return first;
}

/* Put what is deferred, from `from` out to `to`, at *end; returns the new
 * end. */
static Node **run_deferred(Node **end, const Defer *from, const Defer *to)
{
    const Defer *d;
    int base;

    for (d = from; d != to; d = d->outer) {
        base = label_count;
        label_count += d->last - d->first;
        *end = copy_statements(d, base, d->body);
        end = &(*end)->next;
    }
    return end;
}

/* n, which leaves all blocks out to `to`, after what they deferred. */
static Node *leaving(Node *n, const Defer *to)
{
    Node *b;

    if (defers == to)
        return n;
    b = new_node(N_BLOCK, NULL, n->tok);
    *run_deferred(&b->a, defers, to) = n;
    return b;
}

static void complete_gotos(void)
{
    Goto *g;
    Defer *d;
    Node *jump;

    for (g = gotos; g; g = g->next) {
        if (!g->label->defined)
            continue;
        for (d = g->defers; d && d != g->label->defers; d = d->outer)
            ;
        if (d != g->label->defers) {
            error_at(g->jump->tok, "'goto %s' jumps past a 'defer' of the "
                     "label's block", g->label->name->s);
            continue;
        }
        if (g->defers == d)
            continue;
        jump = xalloc(sizeof *jump);
        *jump = *g->jump;
        jump->next = NULL;
        g->jump->kind = N_BLOCK;
        g->jump->a = NULL;
        *run_deferred(&g->jump->a, g->defers, d) = jump;
    }
}

/* defer statement */
static void deferred_statement(void)
{
    Defer *d, *brk_d, *cont_d, *switch_d;
    Node *outer_switch;
    int brk, cont;

    d = xalloc(sizeof *d);
    tok = tok->next;
    brk = brk_label;
    cont = cont_label;
    brk_d = brk_defers;
    cont_d = cont_defers;
    switch_d = switch_defers;
    outer_switch = cur_switch;
    brk_label = cont_label = 0;
    cur_switch = NULL;
    in_defer++;
    d->first = label_count;
    d->body = statement();
    d->last = label_count;
    in_defer--;
    cur_switch = outer_switch;
    switch_defers = switch_d;
    brk_defers = brk_d;
    cont_defers = cont_d;
    brk_label = brk;
    cont_label = cont;
    d->outer = defers;
    defers = d;
}

/* Statement t cannot be in a deferred one, as it would leave it. */
static void check_not_deferred(Token *t)
{
    if (in_defer)
        error_at(t, "'%s' in a deferred statement", t->name->s);
}

/* Compile the body of a function. */
static void function_body(Body *body)
{
    Func f;
    Sym *s, *ps;
    Type *ft;
    Param *p;
    Binding *b;
    Label *l;
    int i, errors, part, whole;

    s = body->sym;
    ft = body->type;
    if (s->type->kind != T_FUNC)
        return;                       /* a conflict, already reported */
    cur_mod = body->mod;
    tok = body->start;
    if (ft->base->kind != T_VOID && !is_complete(ft->base)) {
        error_at(body->name, "'%s' returns incomplete type '%s'",
                 s->name->s, type_name(ft->base));
        note_hidden(ft->base, body->name);
    }
    memset(&f, 0, sizeof f);
    f.sym = s;
    f.params = ft->params;
    for (p = ft->params; p; p = p->next)
        f.nparams++;
    f.param_syms = xalloc((size_t)(f.nparams + 1) * sizeof *f.param_syms);
    cur_func = &f;
    labels = NULL;
    gotos = NULL;
    defers = NULL;
    only_checked = body->test && !body->test->chosen;
    errors = error_count;
    part = new_part();
    whole = new_whole();
    enter();
    for (b = ft->scope; b; b = b->next)
        if (b->sym->kind == S_TYPEDEF || b->sym->kind == S_ENUMCONST)
            bind(b->name)->sym = b->sym;
    for (p = ft->params, i = 0; p; p = p->next, i++) {
        if (!p->name) {
            error_at(p->tok, "parameter name omitted");
            lacks_name();
            continue;
        }
        if (!is_complete(p->type)) {
            error_at(p->tok, "parameter '%s' has incomplete type '%s'",
                     p->name->s, type_name(p->type));
            note_hidden(p->type, p->tok);
            p->type = ty_int;
            p->bad = 1;
        }
        if (type_align(p->type) > 16)
            error_at(p->tok, "parameter '%s' would have to be aligned to %d "
                     "bytes: pass a pointer", p->name->s,
                     type_align(p->type));
        /* a name that another parameter has was reported with the head */
        ps = local_lookup(p->name) ? new_sym(S_VAR, p->name, p->type, p->tok)
            : declare(S_VAR, p->tok, p->type);
        ps->is_param = 1;
        ps->array_param = p->array;
        ps->bad = p->bad;
        allocate(ps);
        f.param_syms[i] = ps;
    }
    f.body = compound();
    error_part = part;                /* what follows is of all the function */
    end_whole(whole);
    check_unused(leave());
    if (error_count == errors)
        check_values(f.body);
    /* those who call it have nothing after the call to go on with */
    if (s->no_return && error_count == errors && finishes(f.body, 1))
        error_at(body->name, "'%s' is 'noreturn' but can reach its end: "
                 "end it by a call of a function that does not return, as "
                 "'abort', or by a loop", s->name->s);
    if (ft->base->kind != T_VOID && !s->is_main && error_count == errors
        && finishes(f.body, 1))
        error_at(body->name, "'%s' can reach its end without a 'return'",
                 s->name->s);
    for (l = labels; l; l = l->next)
        if (!l->defined)
            error_at(l->tok, "label '%s' is not defined", l->name->s);
        else if (!l->used && l->in_switch)
            error_at(l->tok, "'%s' is a label for 'goto', and no 'goto' "
                     "names it: the places of a switch begin with 'case' or "
                     "'default'", l->name->s);
        else if (!l->used)
            warn_at(l->tok, "no 'goto' names the label '%s'", l->name->s);
    complete_gotos();
    /* s->type may be a composite; the parameters are those of ft */
    if (!error_count && !only_checked)
        gen_function(&f);
    only_checked = 0;
    cur_func = NULL;
}

/* Compile a function after those it calls, as only a function that has been
 * compiled can be expanded in place.  The calls are guessed from the tokens: a
 * wrong guess, or giving up on a long chain, only costs speed. */
static void compile_in_order(Body *b, int depth)
{
    Token *t, *end;
    Found f;

    if (b->started)
        return;
    b->started = 1;
    end = skip_group(b->start);
    for (t = b->start; opt_level && depth < 200 && t != end;) {
        if (t->kind != TK_IDENT || t->id) {
            /* a name after . or -> is a member */
            if ((t->id == P_DOT || t->id == P_ARROW)
                && t->next->kind == TK_IDENT)
                t = t->next;
            t = t->next;
            continue;
        }
        if (t->next->id != P_LPAREN && t->next->id != P_SCOPE) {
            t = t->next;
            continue;
        }
        cur_mod = b->mod;
        find_item(t, &f);
        if (f.end->id == P_LPAREN && f.item) {
            /* what std has is declared when it is first needed */
            if (!f.item->sym && f.item->mod->is_std && opt_expand_std)
                parse_item(f.item);
            if (f.item->sym && f.item->sym->body)
                compile_in_order(f.item->sym->body, depth + 1);
        }
        t = f.end;
    }
    function_body(b);
}

/* `for (i = 0, i < n, i++)`: the parts of a `for` are there, and what
 * separates them is not.  t follows the '('. */
static void commas_for_parts(const Token *t)
{
    const Token *comma;
    int depth, commas;

    comma = NULL;
    commas = 0;
    for (depth = 0; t->kind != TK_EOF; t = t->next) {
        if (t->id == P_LPAREN || t->id == P_LBRACK || t->id == P_LBRACE)
            depth++;
        else if (t->id == P_RBRACK || t->id == P_RBRACE)
            depth--;
        else if (t->id == P_RPAREN && depth-- == 0)
            break;
        else if (t->id == P_SEMI)
            return;
        else if (t->id == P_COMMA && depth == 0 && commas++ == 0)
            comma = t;
        if (depth < 0)
            return;
    }
    if (commas == 2 && t->id == P_RPAREN)
        fatal_at(comma, "the three parts of a 'for' are separated by ';', "
                 "and this is a ','");
}

static void external_declaration(void)
{
    Spec sp;
    Type *ty;
    Token *name;
    Sym *s;
    int first, untyped, errors;

    if (tok->id == P_SEMI) {
        error_at(tok, "stray ';' outside of a function");
        tok = tok->next;
        return;
    }
    if (tok->id == K_STATIC_ASSERT) {
        static_assertion();
        return;
    }
    if (tok->id == K_UNITTEST) {
        test_block();
        return;
    }
    head_errors = error_count;
    declspecs(&sp, 1);
    if (tok->id == P_SEMI && !sp.empty) {
        check_empty_decl(&sp);
        tok = tok->next;
        return;
    }
    first = 1;
    untyped = 0;
    whole_type(&sp);
    do {
        name = NULL;
        ty = checked_declarator(sp.type, &name);
        need_name(name);
        if (first && ty->kind == T_FUNC && sp.storage != K_TYPEDEF
            && tok->id == P_LBRACE) {
            if (sp.empty)
                error_at(name, "declaration of '%s' has no type",
                         name->name->s);
            need_object(&sp);
            function_definition(&sp, ty, name);
            return;
        }
        if (ty->kind != T_FUNC || sp.storage == K_TYPEDEF)
            need_function(&sp);
        /* once for a list of names: the type is missing for them all; not
         * for a function without its 'fn', which was said */
        if (sp.empty && first && error_count == head_errors)
            error_at(name, "declaration of '%s' has no type",
                     name->name->s);
        if (first)
            untyped = error_count != head_errors;
        first = 0;
        if (sp.storage == K_TYPEDEF || ty->kind == T_FUNC)
            need_object(&sp);
        if (sp.storage == K_TYPEDEF) {
            declare_typedef(name, ty);
            continue;
        }
        s = declare_linked(name, ty);
        if (ty->kind == T_FUNC)
            check_head(s);
        else if (untyped) {
            /* nothing is known of it: neither its value nor its uses
             * can be judged */
            s->bad = 1;
            poison_part();
        }
        if (s->align < sp.align)
            s->align = sp.align;
        if (s->is_tls != (sp.thread != NULL)) {
            if (s->tok != name)
                error_at(name, "'%s' is thread_local only in some "
                         "declarations", name->name->s);
            s->is_tls = 1;
        }
        if (ty->kind == T_FUNC) {
            function_words(s, &sp);
            if (tok->id == P_ASSIGN)
                fatal_at(tok, "function '%s' is initialized",
                         name->name->s);
            continue;
        }
        if (tok->id == P_ASSIGN || lacks_assign()) {
            if (s->defined)
                error_at(name, "redefinition of '%s'", name->name->s);
            if (ty->kind != T_ARRAY && !is_complete(ty)) {
                incomplete_object(name, ty);
                exit(1);
            }
            if (tok->id == P_ASSIGN)
                tok = tok->next;
            errors = error_count;
            ty = init_static(s, ty);
            /* a constant without its value: what is said where it is
             * used would follow from that */
            if (error_count != errors && ty->quals & Q_CONST)
                s->bad = 1;
            if (compatible(s->type, ty))
                s->type = composite(s->type, ty);
        } else if (sp.storage != K_EXTERN) {
            s->tentative = 1;
            if (ty->kind == T_VOID)
                error_at(name, "'%s' has type 'void'", name->name->s);
            else if (has_layout(ty) && !is_complete(ty))
                incomplete_object(name, ty);  /* another module's own */
        }
    } while (another_name(&sp));
    expect(P_SEMI);
}

/* ---- statements ---- */

/* A case, or default, enters the block of the switch. */
static void check_case(Token *t)
{
    if (defers != switch_defers)
        error_at(t, "'%s' jumps past a 'defer' of its block", t->name->s);
}

static Node *jump(int label, Token *t)
{
    Node *n;

    n = new_node(N_JUMP, NULL, t);
    n->label = label;
    return n;
}

static Node *labelled(int label, Token *t)
{
    Node *n, *l;

    l = new_node(N_LABEL, NULL, t);
    l->label = label;
    n = new_node(N_BLOCK, NULL, t);
    n->a = l;
    l->next = statement();
    return n;
}

static Label *find_label(Token *t)
{
    Label *l;

    for (l = labels; l; l = l->next)
        if (l->name == t->name)
            return l;
    l = xalloc(sizeof *l);
    l->name = t->name;
    l->tok = t;
    l->label = new_label();
    l->next = labels;
    labels = l;
    return l;
}

/* The cases of all switches so far.  A switch that a program has written
 * may have many thousands, and each is looked for among the others. */
typedef struct Seen {
    const Node *of;
    long value;
    struct Seen *next;
} Seen;

static Seen *seen_cases[4096];

/* Has this switch a case with the value v already?  It has one now. */
static int seen_case(const Node *of, long v)
{
    Seen *s, **at;

    at = &seen_cases[(((unsigned long)v * 2654435761UL) >> 7
                      ^ of->tok->line) % 4096];
    for (s = *at; s; s = s->next)
        if (s->of == of && s->value == v)
            return 1;
    s = xalloc(sizeof *s);
    s->of = of;
    s->value = v;
    s->next = *at;
    *at = s;
    return 0;
}

/* Has a case of the current switch no value, after an error in it?  Then
 * the cases say nothing of which values are there twice, or not at all. */
static int bad_cases;

static Node *case_label(Token *t)
{
    Case *c;
    long v;
    int errors;

    errors = error_count;
    if (cur_switch && bad_cases == 2)
        poison_part();
    v = const_int("case label");
    expect(P_COLON);
    if (!cur_switch) {
        error_at(t, "'case' outside of a switch");
        return statement();
    }
    check_case(t);
    v = wrap(v, cur_switch->a->type);
    if (error_count != errors || bad_cases == 2)
        bad_cases = bad_cases ? bad_cases : 1;
    else if (seen_case(cur_switch, v))
        error_at(t, "duplicate case value %ld", v);
    c = xalloc(sizeof *c);
    c->value = v;
    c->label = new_label();
    c->next = cur_switch->cases;
    cur_switch->cases = c;
    return labelled(c->label, t);
}

/* What an if, a loop or a switch contains: guard is its keyword.  A ';'
 * there is easily one too many; and without braces it is one statement,
 * whatever the lines after it look like. */
/* The conditions of the ifs before the `else if` that comes. */
static Condition *else_chain;

static Node *body_of(const Token *guard)
{
    const Token *first;
    Node *n;
    int errors;

    if (tok->id == P_SEMI)
        error_at(tok, "this ';' is all that belongs to the '%s': write '{}' "
                 "if that is meant", guard->name->s);
    first = tok;
    errors = error_count;
    n = statement();
    if (first->id != P_LBRACE && guard->id != K_DO && guard->id != K_SWITCH
        && tok->id != K_ELSE && tok->id != P_RBRACE && tok->kind != TK_EOF
        && tok->id != P_SEMI          /* a ';' too many does nothing */
        && error_count == errors && first->line > guard->line
        && (tok->line == first->line
            || (tok->bol && first->bol && tok->col == first->col))
        && strcmp(first->file, guard->file) == 0
        && strcmp(tok->file, first->file) == 0
        && indented_alike(guard, first, tok))
        error_at(tok, "this looks like a part of the '%s' before it, and is "
                 "none: without braces, one statement belongs to the '%s'",
                 guard->name->s, guard->name->s);
    return n;
}

static Node *loop_body(Node *n)
{
    Defer *brk_d, *cont_d;
    int brk, cont;

    brk = brk_label;
    cont = cont_label;
    brk_d = brk_defers;
    cont_d = cont_defers;
    brk_defers = cont_defers = defers;
    brk_label = n->brk = new_label();
    cont_label = n->cont = new_label();
    n->c = body_of(n->tok);
    brk_label = brk;
    cont_label = cont;
    brk_defers = brk_d;
    cont_defers = cont_d;
    return n;
}

/* A switch over an enumeration without a default has to list everything. */
static void check_cases(const Node *n, Enum *e)
{
    const EnumConst *c, *o;
    const Case *k;
    const char *missing[3];
    int count;

    complete_enum(e);
    count = 0;
    for (c = e->consts; c; c = c->next) {
        for (k = n->cases; k && k->value != c->sym->value; k = k->next)
            ;
        for (o = e->consts; o->sym->value != c->sym->value; o = o->next)
            ;
        if (!k && o == c && count++ < 3)
            missing[count - 1] = c->sym->name->s;
    }
    if (count == 0)
        return;
    if (count == 1)
        error_at(n->tok, "this switch has no case for '%s'", missing[0]);
    else if (count == 2)
        error_at(n->tok, "this switch has no cases for '%s' and '%s'",
                 missing[0], missing[1]);
    else if (count == 3)
        error_at(n->tok, "this switch has no cases for '%s', '%s' and '%s'",
                 missing[0], missing[1], missing[2]);
    else
        error_at(n->tok, "this switch has no cases for '%s', '%s' and %d "
                 "more", missing[0], missing[1], count - 2);
    note_at(n->tok, "a switch over '%s' handles every constant or has a "
            "'default'", type_name(e->type));
}

static Node *switch_statement(Token *t)
{
    Node *n, *outer;
    Enum *e;
    Defer *brk_d, *switch_d;
    int brk, bad, wrong;

    n = new_node(N_SWITCH, NULL, t);
    expect(P_LPAREN);
    n->a = decay(expression());
    expect(P_RPAREN);
    wrong = !is_integer(n->a->type) || is_wide(n->a->type);
    if (wrong) {
        if (n->a->type->kind == T_PTR
            && unqual(n->a->type->base)->kind == ty_uchar->kind)
            error_at(t, "switch expression has type '%s': a switch is for "
                     "integers, and text is compared with 'strcmp'",
                     type_name(n->a->type));
        else
            error_at(t, "switch expression has type '%s'",
                     type_name(n->a->type));
        n->a = new_num(0, ty_int, t);
    }
    e = enum_of(n->a->type);
    n->a = new_cast(n->a, promoted(n->a->type), t);
    outer = cur_switch;
    brk = brk_label;
    brk_d = brk_defers;
    switch_d = switch_defers;
    cur_switch = n;
    brk_label = n->brk = new_label();
    brk_defers = switch_defers = defers;
    switch_block = tok;
    bad = bad_cases;
    /* its cases cannot be right if it is not */
    bad_cases = wrong ? 2 : 0;
    n->b = body_of(t);
    cur_switch = outer;
    brk_label = brk;
    brk_defers = brk_d;
    switch_defers = switch_d;
    if (e && !n->label && !bad_cases)
        check_cases(n, e);
    bad_cases = bad;
    return n;
}

/* return p; where defer free(p); ends what it points to. */
static void check_deferred_free(const Node *value, const Token *t)
{
    const Defer *d;
    const Node *n;

    while (value->kind == N_CAST)
        value = value->a;
    if (value->kind != N_VAR)
        return;
    for (d = defers; d; d = d->outer)
        for (n = d->body; n; n = n->next)
            if (n->kind == N_EXPR && n->a && n->a->kind == N_CALL
                && freed_by(n->a) == value->sym) {
                error_at(t, "'%s' is returned, but a 'defer' before gives it "
                         "to '%s' first", value->sym->name->s,
                         n->a->a->a->sym->name->s);
                return;
            }
}

static Node *return_statement(Token *t)
{
    Node *n, *set;
    Type *ty, *from;
    int errors;
    Sym *s;

    check_not_deferred(t);
    n = new_node(N_RETURN, NULL, t);
    if (cur_func->sym->no_return)
        error_at(t, "'return' in a 'noreturn' function");
    ty = cur_func->sym->void_main ? ty_void
        : unqual(cur_func->sym->type->base);
    if (cur_func->sym->void_main)
        n->a = new_num(0L, ty_int, t);
    if (tok->id != P_SEMI) {
        n->a = returned_expression();
        if (cur_func->sym->bad)       /* perhaps by the type of the result */
            poison_part();
        if (ty->kind == T_VOID) {
            error_at(t, "'return' with a value in a function without a "
                     "result");
            if (strncmp(cur_func->sym->label, "unittest.", 9) != 0)
                note_at(t, "the type of the result stands before the "
                        "name: '%s %s(...)'",
                        is_scalar(n->a->type) || is_record(n->a->type)
                        ? type_name(n->a->type) : "int",
                        cur_func->sym->name->s);
            n->a = NULL;
        } else {
            /* the second time, the type of the result is the mistake */
            from = n->a->type;
            if (from->kind == T_ARRAY)
                from = ptr_to(from->base);
            if (cur_func->misfit
                && compatible(unqual(cur_func->misfit), unqual(from)))
                poison_part();
            errors = error_count;
            n->a = assign_conv(n->a, ty, t, "return");
            if (error_count != errors && !is_poisoned())
                cur_func->misfit = from;
        }
    } else if (ty->kind != T_VOID) {
        /* it would return whatever is there: no better than reaching the
         * end */
        error_at(t, "'return' without a value in a function with the "
                 "result '%s'", type_name(ty));
    }
    expect(P_SEMI);
    if (n->a && ty->kind == T_PTR && is_local_address(n->a))
        error_at(t, "'return' of the address of a local object, which ends "
                 "with the function");
    if (n->a && is_slice(ty) && is_local_slice(n->a))
        error_at(t, "'return' of a slice of a local array, which ends with "
                 "the function");
    if (!defers || in_defer)
        return n;
    if (!n->a || n->a->kind == N_NUM)
        return leaving(n, NULL);
    check_deferred_free(n->a, t);
    /* the value is what it was before anything deferred */
    s = new_temp(ty);
    set = stmt_expr(new_store(new_var(s, t), n->a, t));
    n->a = decay(new_var(s, t));
    set->next = leaving(n, NULL);
    n = new_node(N_BLOCK, NULL, t);
    n->a = set;
    return n;
}

static Node *one_statement(void);

/* A statement in a statement, and so on.  An `else if` is one more level
 * each time, here and in every walk of the tree that follows; the limit
 * keeps them all within the stack. */
#define MAX_STATEMENTS 10000
static int statement_depth;

/* A statement is a part of its own for the errors. */
static Node *statement(void)
{
    Node *n;
    int part;

    if (++statement_depth > MAX_STATEMENTS)
        fatal_at(tok, "statements nested too deeply: the limit is %d levels",
                 MAX_STATEMENTS);
    part = new_part();
    n = one_statement();
    error_part = part;
    statement_depth--;
    return n;
}

static Node *one_statement(void)
{
    Token *t, *inner;
    Node *n, *e, **end, *around;
    Condition *chain;
    Label *l;
    Goto *g;

    t = tok;
    if (t->kind == TK_IDENT && !t->id && t->next->id == P_COLON) {
        tok = t->next->next;
        if (in_defer)
            error_at(t, "label '%s' in a deferred statement", t->name->s);
        l = find_label(t);
        l->in_switch = cur_switch != NULL;
        l->defers = defers;
        if (l->defined)
            error_at(t, "duplicate label '%s'", t->name->s);
        l->defined = 1;
        return labelled(l->label, t);
    }
    if (t->id == K_ELSE)
        fatal_at(t, "this 'else' has no 'if' that it belongs to: an 'if' "
                 "without braces ends with its first statement, and a ';' "
                 "ends it as well");
    switch (t->id) {
    case P_LBRACE:
        enter();
        n = compound();
        check_unused(leave());
        return n;
    case K_ASM:
        return asm_statement();
    case P_SEMI:
        tok = t->next;
        return new_node(N_BLOCK, NULL, t);
    case K_IF:
        tok = t->next;
        n = new_node(N_IF, NULL, t);
        chain = else_chain;
        else_chain = NULL;
        n->a = condition("if");
        chain = add_condition(chain, n->a, t->next, tok, K_ELSE);
        inner = tok;
        if (tok->id == K_ELSE)
            fatal_at(tok, "the 'if' has no statement before this 'else': "
                     "write '{}' if there is nothing to do");
        n->b = body_of(t);
        if (inner->id == K_IF && n->b->kind == N_IF && n->b->c)
            error_at(inner, "the 'else' of this 'if' could be taken for "
                     "that of the 'if' before it: write braces to show "
                     "what is meant");
        if (tok->id == K_ELSE) {
            inner = tok;
            tok = tok->next;
            if (tok->id == K_IF)
                else_chain = chain;
            n->c = body_of(inner);
        }
        return n;
    case K_WHILE:
        tok = t->next;
        n = new_node(N_LOOP, NULL, t);
        n->a = condition("while");
        return loop_body(n);
    case K_DO:
        tok = t->next;
        n = loop_body(new_node(N_LOOP, NULL, t));
        n->post = 1;
        expect(K_WHILE);
        n->a = condition("do");
        expect(P_SEMI);
        return n;
    case K_FOR:
        tok = t->next;
        n = new_node(N_LOOP, NULL, t);
        expect(P_LPAREN);
        commas_for_parts(tok);
        enter();
        around = cur_block;
        cur_block = new_node(N_BLOCK, NULL, t);
        e = NULL;
        end = &e;
        if (is_typename(tok)) {
            local_declaration(&end, 1);
        } else {
            if (tok->id != P_SEMI) {
                e = stmt_expr(effect_expression());
                end = &e->next;
            }
            expect(P_SEMI);
        }
        if (tok->id != P_SEMI) {
            n->a = decay(expression());
            check_condition();
            if (!is_scalar(n->a->type)) {
                error_at(t, "for condition has type '%s'",
                         type_name(n->a->type));
                n->a = NULL;
            } else {
                n->a = truth(n->a, t);
            }
        }
        expect(P_SEMI);
        if (tok->id != P_RPAREN)
            n->b = effect_expression();
        expect(P_RPAREN);
        loop_body(n);
        check_unused(leave());
        *end = n;
        n = cur_block;
        cur_block = around;
        n->a = e;
        return n;
    case K_SWITCH:
        tok = t->next;
        return switch_statement(t);
    case K_CASE:
        tok = t->next;
        return case_label(t);
    case K_DEFAULT:
        tok = t->next;
        expect(P_COLON);
        if (!cur_switch) {
            error_at(t, "'default' outside of a switch");
            return statement();
        }
        check_case(t);
        if (cur_switch->label)
            error_at(t, "duplicate 'default'");
        cur_switch->label = new_label();
        return labelled(cur_switch->label, t);
    case K_BREAK:
    case K_CONTINUE:
        tok = t->next;
        expect(P_SEMI);
        n = jump(t->id == K_BREAK ? brk_label : cont_label, t);
        if (n->label)
            return leaving(n, t->id == K_BREAK ? brk_defers : cont_defers);
        if (in_defer)
            check_not_deferred(t);
        else
            error_at(t, "'%s' outside of a loop%s", t->name->s,
                     t->id == K_BREAK ? " or switch" : "");
        return n;
    case K_GOTO:
        check_not_deferred(t);
        t = tok = t->next;
        no_word(t);
        if (t->kind != TK_IDENT)
            fatal_at(t, "expected a label after 'goto'");
        tok = t->next;
        expect(P_SEMI);
        g = xalloc(sizeof *g);
        g->label = find_label(t);
        g->label->used = 1;
        g->jump = jump(g->label->label, t);
        g->defers = defers;
        g->next = gotos;
        gotos = g;
        return g->jump;
    case K_FALLTHROUGH:
        error_at(t, "'fallthrough' stands directly in the block of the "
                 "switch, before a 'case' or 'default'");
        tok = t->next;
        expect(P_SEMI);
        return new_node(N_BLOCK, NULL, t);
    case K_DEFER:
        error_at(t, "a 'defer' stands directly in the block at whose end "
                 "its statement is run");
        tok = t->next;
        return statement();
    case K_RETURN:
        tok = t->next;
        return return_statement(t);
    }
    if (is_typename(t) || t->id == K_STATIC_ASSERT)
        fatal_at(t, "expected a statement before a declaration");
    n = stmt_expr(statement_expression());
    expect(P_SEMI);
    return n;
}

/* Is there a place to jump to from `from` up to `to`: a label or a case?
 * The ':' of a conditional operator counts too, which only keeps a warning
 * back. */
static int has_target(const Token *from, const Token *to)
{
    const Token *t;

    for (t = from; t != to && t->kind != TK_EOF; t = t->next)
        if (t->id == K_CASE || t->id == K_DEFAULT
            || (t->kind == TK_IDENT && t->next->id == P_COLON))
            return 1;
    return 0;
}

/* A brace-enclosed block; the caller manages the scope. */
static Node *compound(void)
{
    Node *n, **end, **part, *around, *last, *left;
    Token *dead;
    Defer *outer;
    int enters, entered, outer_part;

    enters = tok != switch_block;     /* a switch goes to its cases only */
    entered = enters;
    around = cur_block;
    cur_block = n = new_node(N_BLOCK, NULL, expect(P_LBRACE));
    end = part = &n->a;
    outer = defers;
    last = NULL;
    while (tok->id != P_RBRACE) {
        if (tok->kind == TK_EOF)
            fatal_at(tok, "expected '}' before end of file");
        /* what follows a jump */
        dead = tok;
        left = last && (last->kind == N_JUMP || last->kind == N_RETURN)
            ? last : NULL;
        last = NULL;
        if (cur_switch && (tok->id == K_CASE || tok->id == K_DEFAULT)) {
            outer_part = new_part();  /* each case has its own errors */
            if (tok != falls_through && *part && finishes(*part, enters))
                error_at(tok, "the case before this one goes on here: end "
                         "it by 'break;', or by 'fallthrough;' if that is "
                         "meant");
            error_part = outer_part;
            part = end;
            entered = 1;
        } else if (tok->id == K_FALLTHROUGH && cur_switch
                   && tok->next->id == P_SEMI
                   && (tok->next->next->id == K_CASE
                       || tok->next->next->id == K_DEFAULT)) {
            tok = falls_through = tok->next->next;
        }
        if ((is_typename(tok) && tok->next->id != P_COLON)
            || tok->id == K_STATIC_ASSERT) {
            outer_part = new_part();
            local_declaration(&end, 0);
            error_part = outer_part;
        } else if (tok->id == K_DEFER) {
            deferred_statement();
        } else {
            if (!entered && !has_target(tok, tok->next)) {
                warn_at(tok, "this is never reached: it stands before the "
                        "first 'case'");
                entered = 1;
            }
            *end = last = statement();
            end = &(*end)->next;
        }
        if (left && !has_target(dead, tok))
            warn_at(dead, "this is never reached: the '%s' before it leaves",
                    left->kind == N_RETURN ? "return"
                    : left->tok->id == K_BREAK ? "break"
                    : left->tok->id == K_CONTINUE ? "continue" : "goto");
    }
    cur_block = around;
    cur_func->end = tok;
    tok = tok->next;
    if (defers != outer && finishes(n->a, 1))
        run_deferred(end, defers, outer);
    defers = outer;
    return n;
}

/* ---- the program ---- */

static void declare_va_list(void)
{
    static const char *const names[] = {
        "gp_offset", "fp_offset", "overflow_arg_area", "reg_save_area"
    };
    Type *ty;
    Member *m, **end;
    int i;

    ty = new_type(T_STRUCT, NULL);
    ty->rec = xalloc(sizeof *ty->rec);
    end = &ty->rec->members;
    for (i = 0; i < 4; i++) {
        m = xalloc(sizeof *m);
        m->name = intern_str(names[i]);
        m->type = i < 2 ? ty_uint : ptr_to(ty_void);
        m->offset = i < 2 ? i * 4 : i * 8 - 8;
        *end = m;
        end = &m->next;
    }
    ty->rec->tag = intern_str("__va_list_tag");
    ty->rec->align = 8;
    ty->rec->size = 24;
    ty->rec->complete = 1;
    ty_va_list = array_of(ty, 1);
}

/* Parse and compile every declaration of the program, and those of std that
 * it uses. */
void parse_program(void)
{
    Module *m;
    Decl *d;
    Sym *s;

    statics = NULL;
    statics_end = &statics;
    bodies_end = &bodies;
    tests_end = &tests;
    declare_va_list();
    check_imports();
    for (m = modules; m; m = m->next) {
        if (std_file ? is_foreign(m) : m->is_std)
            continue;
        for (d = m->decls; d; d = d->next)
            parse_decl(d);
    }
    for (; bodies; bodies = bodies->next)
        compile_in_order(bodies, 0);
    error_part = 0;
    if (!error_count && !std_file)
        check_unused_items();
    if (opt_unittest && !error_count)
        test_main();
    for (s = statics; s; s = s->next) {
        if (s->foreign)
            continue;
        if (s->tentative && !s->defined) {
            /* what its module may know of the type was asked where it is
             * declared */
            if (s->type->kind == T_ARRAY && s->type->len < 0
                && has_layout(s->type->base))
                s->type = array_of(s->type->base, 1);
            if (!has_layout(s->type))
                incomplete_object(s->tok, s->type);
        }
        if (s->is_static && s->has_linkage && s->referenced
            && !s->defined && !s->tentative) {
            error_at(s->tok, "'%s' is used but never defined", s->name->s);
            note_at(s->tok, "if it is a C function or object, declare it "
                    "'extern'");
        }
    }
}
