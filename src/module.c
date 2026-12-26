/* module.c - files, modules and names.
 *
 * A program is one tree of modules.  Loading it reads every file that a
 * `module` declaration names and splits each module into its items.  That
 * needs no types: scan_decl finds the names an external declaration
 * declares from its shape alone.  parse.c then parses each declaration when
 * something first needs it, so their order does not matter, within a module
 * or between modules.
 *
 * Lookup follows CobaltC (its spec/17-modules.md): a module's own items, the
 * names it imports, the exported items of the modules it imports, and last
 * the enclosing modules. */
#include <stdlib.h>
#include <string.h>
#include "cc.h"

typedef struct Import {
    Token *path;
    int exported;
    int state;                /* 0, 1 being resolved, 2 done */
    Name *name;               /* last segment */
    Module *target;           /* the module it names, or NULL */
    Module *from;             /* the module that holds the name */
    Module *mod;              /* the module it is written in */
    struct Import *next;
} Import;

typedef struct File {
    const char *path;
    int loading;
    Token *declared;          /* the declaration that named it */
    struct File *next;
} File;

Module *cur_mod, *root_mod, *modules;
int type_wanted;
const char *std_dir;

Module *std_mod;
static Module **modules_end = &modules;
static File *files, **files_end = &files;

static void resolve_import(Import *imp);

/* ---- modules and items ---- */

/* Can another module than that of the item, which is in std and not
 * exported, use the item?  Those below its own may do so by its name, and
 * the others by a path that ends with it. */
int used_inside(const Item *it)
{
    const Module *m, *outer;
    const Decl *d;
    Import *imp;
    const Token *t;
    int path;

    for (m = modules; m; m = m->next) {
        if (!m->is_std || m == it->mod)
            continue;
        for (outer = m; outer && outer != it->mod; outer = outer->parent)
            ;
        for (imp = m->imports; imp; imp = imp->next)
            if (imp->name == plain_name(it->name)) {
                resolve_import(imp);
                if (imp->from == it->mod)
                    return 1;
            }
        path = 0;
        for (d = m->decls; d; d = d->next)
            for (t = d->start; t != d->end; t = t->next) {
                if ((path || outer) && t->kind == TK_IDENT
                    && plain_name(t->name) == plain_name(it->name))
                    return 1;
                path = t->id == P_SCOPE;
            }
    }
    return 0;
}

/* Is m the module `outer`, or below it?  The modules of std share one
 * privacy. */
int is_inside(const Module *m, const Module *outer)
{
    if (!m || !outer || (m->is_std && outer->is_std))
        return 1;
    for (; m; m = m->parent)
        if (m == outer)
            return 1;
    return 0;
}

static const char *join(const char *a, const char *sep, const char *b)
{
    char *p;

    p = xalloc(strlen(a) + strlen(sep) + strlen(b) + 1);
    sprintf(p, "%s%s%s", a, sep, b);
    return p;
}

/* "struct ", "union " or "enum ", as the tag has it. */
static const char *tag_word(const Name *n)
{
    return n->s[0] == 's' ? "struct " : n->s[0] == 'u' ? "union " : "enum ";
}

/* The full path of an item, for messages; std's need only std::name. */
const char *item_path(const Item *it)
{
    const char *path, *plain;

    if (it->mod->is_std && it->kind == I_MODULE)
        return it->target->path;
    path = it->mod->is_std ? "std" : it->mod->path;
    plain = strchr(it->name->s, ' ');
    if (!plain)
        return join(path, path[0] ? "::" : "", it->name->s);
    /* a tag: the word of its kind comes before the path */
    if (!path[0])
        return it->name->s;
    return join(tag_word(it->name), join(path, "::", plain + 1), "");
}

/* A structure, union or enumeration has a name of its own kind, as in C:
 * `struct stat` is another thing than `stat`.  Such a tag is kept as a name
 * with a space in it, which no identifier has. */
Name *tag_name(int kind, Name *n)
{
    Buf b;
    Name *tag;

    if (strchr(n->s, ' '))
        return n;
    memset(&b, 0, sizeof b);
    buf_puts(&b, kind == K_STRUCT ? "struct " : kind == K_UNION ? "union "
             : "enum ");
    buf_puts(&b, n->s);
    tag = intern_str(b.p);
    free(b.p);
    return tag;
}

/* The name without the word of its kind. */
Name *plain_name(Name *n)
{
    const char *s;

    s = strchr(n->s, ' ');
    return s ? intern_str(s + 1) : n;
}

Item *own_item(Module *m, Name *n)
{
    Item *it;

    for (it = n->items; it; it = it->next)
        if (it->mod == m)
            return it;
    return NULL;
}

/* The item of this name in m, made if there is none. */
Item *add_item(Module *m, Token *name, int kind)
{
    Item *it;

    it = own_item(m, name->name);
    if (it) {
        if (it->kind != I_DECL || kind != I_DECL) {
            error_at(name, "'%s' is already declared in this module",
                     name->name->s);
            note_at(it->tok, "the other declaration is here");
        }
        return it;
    }
    it = xalloc(sizeof *it);
    it->name = name->name;
    it->kind = kind;
    it->mod = m;
    it->tok = name;
    it->next = name->name->items;
    name->name->items = it;
    it->in_module = m->items;
    m->items = it;
    return it;
}

static Module *new_module(Name *name, Module *parent, const char *file)
{
    Module *m;

    m = xalloc(sizeof *m);
    m->name = name;
    m->parent = parent;
    m->file = file;
    m->path = name ? name->s : "";
    if (parent && parent->path[0])
        m->path = join(parent->path, "::", name->s);
    m->is_std = parent && parent->is_std;
    return m;
}

/* ---- lookup ---- */

static void add_found(Found *f, Item *it)
{
    if (!f->item)
        f->item = it;
    else if (f->item != it && !f->other)
        f->other = it;
}

static void look_in(Module *m, Name *n, Found *f);

/* The items that n names among the exports of m: its own and, through
 * `export import`, those of other modules.  Of a whole module, that does not
 * pass on the modules in it: they are reached by their own path. */
static void exports(Module *m, Name *n, Found *f)
{
    Import *imp;
    Item *it;
    Found far;

    it = own_item(m, n);
    if (it && it->exported)
        add_found(f, it);
    if (m->busy)
        return;
    for (imp = m->imports; imp; imp = imp->next)
        if (imp->exported)
            resolve_import(imp);
    m->busy = 1;
    for (imp = m->imports; imp; imp = imp->next) {
        if (!imp->exported)
            continue;
        if (imp->target) {
            memset(&far, 0, sizeof far);
            exports(imp->target, n, &far);
            if (far.item && far.item->kind != I_MODULE)
                add_found(f, far.item);
            if (far.other && far.other->kind != I_MODULE)
                add_found(f, far.other);
        } else if (imp->from && imp->name == plain_name(n))
            exports(imp->from, n, f);
    }
    m->busy = 0;
}

/* m::n as cur_mod sees it. */
static void look_in(Module *m, Name *n, Found *f)
{
    Item *it;

    it = own_item(m, n);
    if (it && (it->exported || is_inside(cur_mod, m))) {
        add_found(f, it);
        return;
    }
    exports(m, n, f);
    if (!f->item && it) {
        f->item = it;
        f->hidden = 1;
    }
}

static Module *as_module(const Found *f)
{
    return f->item && f->item->kind == I_MODULE ? f->item->target : NULL;
}

/* The module that the first segment of a path names. */
static Module *head_module(Name *n, Found *f)
{
    Module *m;
    Import *imp;
    Item *it;

    it = own_item(cur_mod, n);
    if (it && it->kind == I_MODULE)
        return it->target;
    for (imp = cur_mod->imports; imp; imp = imp->next)
        if (imp->name == n && imp->state != 1) {
            resolve_import(imp);
            if (imp->target)
                return imp->target;
        }
    for (m = cur_mod; m; m = m->parent) {
        memset(f, 0, sizeof *f);
        look_in(m, n, f);
        if (as_module(f) && !f->hidden)
            return as_module(f);
    }
    memset(f, 0, sizeof *f);
    return n == std_mod->name ? std_mod : NULL;
}

/* A name without a path; f stays empty if nothing has it. */
static void find_plain(Name *n, Found *f)
{
    Import *imp;
    Module *m;
    Item *it;
    Found lib, here;

    it = own_item(cur_mod, n);
    if (it && it->kind != I_MODULE) {
        f->item = it;
        return;
    }
    for (imp = cur_mod->imports; imp; imp = imp->next)
        if (imp->name == plain_name(n)) {
            resolve_import(imp);
            if (!imp->from)
                continue;
            memset(&here, 0, sizeof here);
            look_in(imp->from, n, &here);
            if (here.item && !here.hidden && here.item->kind != I_MODULE)
                add_found(f, here.item);
        }
    if (f->item)
        return;
    memset(&lib, 0, sizeof lib);
    for (imp = cur_mod->imports; imp; imp = imp->next) {
        resolve_import(imp);
        if (!imp->target)
            continue;
        memset(&here, 0, sizeof here);
        exports(imp->target, n, &here);
        /* a module import brings no submodule, and the names of the
         * program come before those of std */
        if (here.item && here.item->kind != I_MODULE)
            add_found(here.item->mod->is_std ? &lib : f, here.item);
        if (here.other && here.other->kind != I_MODULE)
            add_found(here.other->mod->is_std ? &lib : f, here.other);
    }
    if (!f->item) {
        f->item = lib.item;
        f->other = lib.other;
    }
    for (m = cur_mod->parent; m && !f->item; m = m->parent) {
        memset(&here, 0, sizeof here);
        look_in(m, n, &here);
        if (!here.hidden && !as_module(&here)) {
            f->item = here.item;
            f->other = here.other;
        }
    }
}

/* Look up the name or path that starts at t, in cur_mod. */
static void find(Token *t, Found *f)
{
    Module *m;

    memset(f, 0, sizeof *f);
    f->at = t;
    if (t->next->id != P_SCOPE) {
        f->end = t->next;
        find_plain(t->name, f);
        return;
    }
    m = head_module(t->name, f);
    f->at = t;
    for (f->end = t; f->end->next->id == P_SCOPE
         && f->end->next->next->kind == TK_IDENT;)
        f->end = f->end->next->next;
    f->end = f->end->next;
    if (!m)
        return;
    for (;;) {
        t = t->next->next;
        f->at = t;
        f->in = m;
        f->item = f->other = NULL;
        if (t->kind != TK_IDENT || t->id)
            return;
        if (t->next->id != P_SCOPE) {
            look_in(m, t->name, f);
            return;
        }
        look_in(m, t->name, f);
        if (f->hidden)
            return;
        m = as_module(f);
        if (!m) {
            f->item = NULL;
            return;
        }
    }
}

/* The tag that the name or path at t would be with its word: `point` where
 * `struct point` is declared.  NULL if there is none. */
static Item *find_tag(Token *t, Found *f)
{
    static const int kinds[] = { K_STRUCT, K_UNION, K_ENUM };
    Token *last;
    Name *plain;
    int i;

    for (last = t; last->next->id == P_SCOPE
         && last->next->next->kind == TK_IDENT;)
        last = last->next->next;
    plain = last->name;
    if (last->kind != TK_IDENT || strchr(plain->s, ' '))
        return NULL;
    for (i = 0; i < 3; i++) {
        last->name = tag_name(kinds[i], plain);
        find(t, f);
        last->name = plain;
        if (f->item && !f->hidden && f->item->kind != I_MODULE)
            return f->item;
    }
    return NULL;
}

Item *tag_meant(Token *t)
{
    Found f;

    return find_tag(t, &f);
}

void find_item(Token *t, Found *f)
{
    find(t, f);
    if (f->item)
        f->item->used = 1;            /* the program names it */
}

/* What C has other names for. */
static const char *const renamed[][2] = {
    {"_Bool", "bool"}, {"nullptr", "NULL"},
    {"atomic_thread_fence", "atomic_fence"},
    /* everyday names of other programs and compilers */
    {"TRUE", "true"}, {"FALSE", "false"}, {"BOOL", "bool"},
    {"byte", "unsigned char"}, {"uchar", "unsigned char"},
    {"BYTE", "unsigned char"}, {"uint", "unsigned"},
    {"ulong", "unsigned long"}, {"ushort", "unsigned short"},
    {"u_char", "unsigned char"}, {"__int64", "long"},
    {"stricmp", "strcasecmp"}, {"_stricmp", "strcasecmp"},
    {"strcmpi", "strcasecmp"}, {"strnicmp", "strncasecmp"},
    {"_strnicmp", "strncasecmp"}, {"finite", "isfinite"},
    {"__FUNCTION__", "__func__"}, {"__PRETTY_FUNCTION__", "__func__"},
    {"SIGIOT", "SIGABRT"}, {"SIGCLD", "SIGCHLD"}, {"vfork", "fork"},
    {"M_PI_2", "M_PI / 2"}, {"M_PI_4", "M_PI / 4"}
};

/* RinkaC's name for what C calls s, or NULL. */
static const char *new_name(const char *s)
{
    size_t i;

    for (i = 0; i < sizeof renamed / sizeof renamed[0]; i++)
        if (strcmp(s, renamed[i][0]) == 0)
            return renamed[i][1];
    return NULL;
}

/* The type that another name is known for, as BOOL, so that the parser can
 * go on after saying so: T_BOOL and the like, or -1. */
int renamed_type(const Token *t)
{
    static const struct { const char *name; int kind; } types[] = {
        {"bool", T_BOOL}, {"unsigned char", T_UCHAR}, {"unsigned", T_UINT},
        {"unsigned long", T_ULONG}, {"unsigned short", T_USHORT},
        {"long", T_LONG}
    };
    const char *s;
    size_t i;

    s = new_name(t->name->s);
    for (i = 0; s && i < sizeof types / sizeof types[0]; i++)
        if (strcmp(s, types[i].name) == 0)
            return types[i].kind;
    return -1;
}

/* Say what would make the name known: a keyword, or an import. */
static void note_file(Module *m, const Token *name);

/* Functions of older C libraries and of gcc, and what does their work. */
static const char *const old_names[][2] = {
    {"bzero", "'memset(p, 0, n)' sets bytes to 0"},
    {"bcopy", "'memmove(to, from, n)' copies bytes, and names 'to' first"},
    {"bcmp", "'memcmp(a, b, n)' compares bytes"},
    {"index", "'strchr(s, c)' finds a character"},
    {"rindex", "'strrchr(s, c)' finds the last place of a character"},
    {"alloca", ("an array has a size that is known when the program is "
                "compiled, and 'malloc' gives memory of any size")},
    {"select", "'poll' waits for several files"},
    {"itoa", "'snprintf(s, sizeof(s), \"%d\", n)' writes a number as text"},
    {"min", "'a < b ? a : b' is the smaller of two"},
    {"max", "'a > b ? a : b' is the larger of two"},
    {"MIN", "'a < b ? a : b' is the smaller of two"},
    {"MAX", "'a > b ? a : b' is the larger of two"},
    {"typeof", "a type is written out: none is taken from a value"},
    {"__typeof__", "a type is written out: none is taken from a value"},
    {"asprintf", "'text_printf(&text, format, ...)' adds to a Text"},
    {"vasprintf", "'text_vprintf(&text, format, ap)' adds to a Text"},
    {"popcount", "'count_ones(x)' counts the bits that are 1"},
    {"ctz", "'lowest_bit(x)' is the number of the lowest bit that is 1"},
    {"clz", "'highest_bit(x)' is the number of the highest bit that is 1"},
    {"ffs", "'lowest_bit(x) + 1' is the same"},
    {"add_overflow", ("'checked_add(a, b, &n)' says whether the sum fits, "
                      "so it is true where this one is false")},
    {"sub_overflow", ("'checked_sub(a, b, &n)' says whether the difference "
                      "fits, so it is true where this one is false")},
    {"mul_overflow", ("'checked_mul(a, b, &n)' says whether the product "
                      "fits, so it is true where this one is false")},
    {"bswap32", "'htonl(x)' turns the order of the 4 bytes round"},
    {"bswap_32", "'htonl(x)' turns the order of the 4 bytes round"},
    {"bswap16", "'htons(x)' swaps the 2 bytes"},
    {"bswap_16", "'htons(x)' swaps the 2 bytes"},
    {"__builtin_expect", ("there is no such hint: write the condition alone")},
    {"likely", ("there is no such hint: write the condition alone")},
    {"unlikely", ("there is no such hint: write the condition alone")},
    {"__builtin_trap", "'abort()' ends the program and says where"},
    {"ARRAY_SIZE", "'len(a)' is the number of elements of an array"},
    {"countof", "'len(a)' is the number of elements of an array"},
    {"nitems", "'len(a)' is the number of elements of an array"},
    {"gethostbyname", "'getaddrinfo' finds the addresses of a name"},
    {"thrd_create", "'pthread_create' starts a thread, as in POSIX"},
    {"mtx_init", "'pthread_mutex_init' makes a mutex, as in POSIX"},
    {"mtx_lock", "'pthread_mutex_lock' locks a mutex, as in POSIX"},
    {"cnd_wait", "'pthread_cond_wait' waits for a condition, as in POSIX"},
    {"ATOMIC_VAR_INIT", ("the atomic operations work on any variable: write "
                         "the value alone")}
};

/* The same for what is not called. */
static const char *const old_objects[][2] = {
    {"PTHREAD_MUTEX_INITIALIZER", "a mutex of zeros is unlocked: write '{ 0 }'"},
    {"PTHREAD_COND_INITIALIZER", ("a condition of zeros is ready for use: "
                                  "write '{ 0 }'")},
    {"PTHREAD_RWLOCK_INITIALIZER", ("a lock of zeros is ready for use: "
                                    "write '{ 0 }'")},
    {"ATOMIC_FLAG_INIT", ("the atomic operations work on any variable, and "
        "'false' is a flag that is not set")},
    {"environ", ("'getenv' finds one entry, and all of them are the third "
        "parameter of 'main', a 'char **'")},
    {"__FILE__", "'here()->file' is the name of this file"},
    {"__LINE__", "'here()->line' is the number of this line"},
    {"O_BINARY", "every file is read and written as it is: leave it out"}
};

/* Is s the function `old`, or what gcc calls it: with __builtin_ before it,
 * and an l or ll behind it for a long? */
static int is_old_name(const char *s, const char *old)
{
    size_t n;

    if (strcmp(s, old) == 0)
        return 1;
    if (strncmp(s, "__builtin_", 10) == 0)
        s += 10;
    n = strlen(old);
    return strncmp(s, old, n) == 0
        && (!s[n] || strcmp(s + n, "l") == 0 || strcmp(s + n, "ll") == 0);
}

/* What does the work of the function s, or NULL. */
static const char *old_name(const char *s)
{
    size_t i;

    for (i = 0; i < sizeof old_names / sizeof old_names[0]; i++)
        if (is_old_name(s, old_names[i][0]))
            return old_names[i][1];
    return NULL;
}

static void suggest(const Token *t)
{
    Item *it;
    Import *imp;
    size_t i;

    if (new_name(t->name->s)) {
        note_at(t, "it is '%s' here", new_name(t->name->s));
        return;
    }
    if (strcmp(t->name->s, "gets") == 0)
        note_at(t, "'fgets(s, size, stdin)' cannot write past the end of s");
    if (t->next->id == P_LPAREN && old_name(t->name->s))
        note_at(t, "%s", old_name(t->name->s));
    for (i = 0; i < sizeof old_objects / sizeof old_objects[0]; i++)
        if (strcmp(t->name->s, old_objects[i][0]) == 0)
            note_at(t, "%s", old_objects[i][1]);
    for (it = t->name->items; it; it = it->next)
        if (it->exported && it->mod != cur_mod
            && it->mod != root_mod && it->kind != I_MODULE) {
            note_at(t, "'%s' is exported; write 'import %s;' or the full "
                    "name", item_path(it),
                    it->mod->is_std ? "std" : it->mod->path);
            return;
        }
    /* it is in a module that is imported here, and private there */
    for (it = t->name->items; it; it = it->next)
        for (imp = cur_mod ? cur_mod->imports : NULL; imp; imp = imp->next)
            if (imp->target == it->mod && !it->exported && !it->mod->is_std
                && it->mod != cur_mod && it->kind != I_MODULE) {
                note_at(t, "'%s' is private to its module: it is used "
                        "here if it is marked 'export'", item_path(it));
                return;
            }
}

/* Collects the names that are near a misspelled one. */
typedef struct Near {
    const char *s;
    Module *in;               /* the module that was searched, or NULL */
    const char *list[64];
    int n;
} Near;

static int is_word(int id)
{
    switch (id) {
    case 0: case K_AUTO: case K_REGISTER: case K_STATIC: case K_F80:
    case K_VA_LIST: case K_HUGE_VAL:
        return 0;
    }
    return !is_c_type(id);
}

static void consider(Name *n, void *arg)
{
    Near *near = arg;
    const char *one, *tag, *rest;
    Found f;

    one = n->s;
    tag = strchr(near->s, ' ');
    if (near->n == 64 || !tag != !strchr(one, ' '))
        return;                   /* a tag is meant to be a tag */
    if (tag) {
        /* "struct pont" is near "struct point": by the name, not the word */
        rest = one + (tag + 1 - near->s);
        if (strncmp(one, near->s, (size_t)(tag + 1 - near->s)) != 0
            || !nearest_name(tag + 1, &rest, 1))
            return;
    } else if (!nearest_name(near->s, &one, 1)) {
        return;
    }
    memset(&f, 0, sizeof f);
    if (near->in)
        look_in(near->in, n, &f);
    else if (!n->ident && !is_word(n->keyword))
        find_plain(n, &f);
    if (near->in ? f.item && !f.hidden : n->ident || is_word(n->keyword)
        || f.item)
        near->list[near->n++] = one;
}

/* The name that s is probably meant to be: one that can be used here, or one
 * of module `in`.  NULL if there is none. */
static const char *meant(const char *s, Module *in)
{
    Near near;

    near.s = s;
    near.in = in;
    near.n = 0;
    each_name(consider, &near);
    return nearest_name(s, near.list, near.n);
}

/* The modules named like t that are further inside of m, for a path that
 * leaves out what is between: a::b::c written as a::c.  With an item after
 * it, only those that have it.  NULL if there is none. */
static const char *deeper(const Module *m, const Token *t)
{
    const Item *it, *up;
    const Module *outer;
    Name *item;
    Found f;
    const char *list;

    item = t->next->id == P_SCOPE && t->next->next->kind == TK_IDENT
        ? t->next->next->name : NULL;
    list = NULL;
    for (it = t->name->items; it; it = it->next) {
        up = it;
        for (outer = it->mod; up && up->kind == I_MODULE && up->exported
             && outer && outer != m; outer = outer->parent)
            up = outer->parent ? own_item(outer->parent, outer->name) : NULL;
        if (!up || up->kind != I_MODULE || !up->exported || outer != m)
            continue;
        if (item) {
            memset(&f, 0, sizeof f);
            exports(it->target, item, &f);
            if (!f.item)
                continue;
        }
        list = list ? join(list, "' or '", it->target->path)
            : it->target->path;
    }
    return list;
}

/* C declares a tag by naming it, and so a misspelled one too. */
static void undeclared_tag(const Token *t, const char *s)
{
    if (strchr(s, ' '))
        note_at(t, "a tag has to be declared: '%s;' declares one whose "
                "members are elsewhere", s);
}

static void not_found(const Found *f)
{
    const char *s, *near, *list;
    Found mod;

    s = f->at->kind == TK_EOF ? "end of file" : f->at->name->s;
    if (f->at->kind != TK_IDENT || f->at->id)
        fatal_at(f->at, "expected a name before '%s'", s);
    if (f->hidden) {
        error_at(f->at, "'%s' is not exported", item_path(f->item));
        note_at(f->item->tok, "it is declared here; mark it 'export' to use "
                "it outside its module");
    } else if (f->in) {
        list = deeper(f->in, f->at);
        near = list ? NULL : meant(s, f->in);
        error_at(f->at, "module '%s' has no %s'%s'%s%s%s",
                 f->in->path[0] ? f->in->path : "<root>",
                 f->at->next->id == P_SCOPE ? "module " : "", s,
                 near ? "; did you mean '" : "", near ? near : "",
                 near ? "'?" : "");
        if (list)
            note_at(f->at, "write its whole path, '%s'", list);
    } else if (f->at->next->id == P_SCOPE) {
        error_at(f->at, "there is no module '%s' here", s);
    } else if (head_module(f->at->name, &mod)) {
        error_at(f->at, "'%s' is a module", s);
    } else {
        /* what an import that failed would have brought */
        if (cur_mod->lacks_import && !meant(s, NULL))
            poison_part();
        if (type_wanted
            || (f->at->next->kind == TK_IDENT && !f->at->next->id)) {
            /* a type, as in `Nmae x`: only a type stands before a name.
             * The parser can go on with one that is known by another name;
             * what any other is, nobody knows */
            near = new_name(s) ? NULL : meant(s, NULL);
            if (near)
                fatal_at(f->at, "'%s' undeclared; did you mean '%s'?", s,
                         near);
            error_at(f->at, "there is no type '%s'", s);
            undeclared_tag(f->at, s);
            suggest(f->at);
            if (!type_wanted || renamed_type(f->at) < 0)
                exit(1);
            return;
        }
        if (missing_again(f->at))
            return;
        near = new_name(s) || strcmp(s, "gets") == 0 || old_name(s) ? NULL
            : meant(s, NULL);
        if (near && intern_str(near)->keyword)
            fatal_at(f->at, "'%s' undeclared; did you mean '%s'?", s, near);
        if (near)
            error_at(f->at, "'%s' undeclared; did you mean '%s'?", s, near);
        else
            error_at(f->at, "'%s' undeclared", s);
        if (!near)
            undeclared_tag(f->at, s);
        suggest(f->at);
        poison_part();
        /* `retur x;`: after a name, only an operator can go on */
        if (f->at->next->kind != TK_PUNCT)
            exit(1);
    }
}

/* Like find_item, but reports a name that cannot be used.  Returns NULL if
 * there is nothing to go on with. */
Item *use_item(Token *t, Token **end)
{
    Found f;
    Item *tag;

    find_item(t, &f);
    *end = f.end;
    tag = f.item ? NULL : tag_meant(t);
    if (tag) {
        /* go on with it: every use is reported, and nothing else */
        error_at(f.at, "'%s' is not a type: write '%s'", f.at->name->s,
                 item_path(tag));
        tag->used = 1;
        return tag;
    }
    if (!f.item || f.hidden) {
        not_found(&f);
        while ((*end)->id == P_SCOPE && (*end)->next->kind == TK_IDENT)
            *end = (*end)->next->next;
        return f.item && f.item->kind != I_MODULE ? f.item : NULL;
    }
    if (f.other) {
        error_at(f.at, "'%s' is ambiguous: it can be '%s' or '%s'",
                 f.at->name->s, item_path(f.item), item_path(f.other));
        note_at(f.at, "write the one you mean in full");
    }
    if (f.item->kind == I_MODULE) {
        error_at(f.at, "'%s' is a module", f.at->name->s);
        return NULL;
    }
    return f.item;
}

/* Find what an import names, as the module that has it sees it. */
static void resolve_import(Import *imp)
{
    Found f;
    Module *saved;

    if (imp->state)
        return;
    imp->state = 1;
    saved = cur_mod;
    cur_mod = imp->mod;
    if (imp->path->next->id != P_SCOPE) {
        imp->target = head_module(imp->path->name, &f);
    } else {
        find_item(imp->path, &f);
        /* the name may be a tag: `import m::point;` brings struct point */
        if (!f.item && find_tag(imp->path, &f))
            f.item->used = 1;
        if (as_module(&f) && !f.hidden)
            imp->target = as_module(&f);
        else if (f.item && !f.hidden)
            imp->from = f.in;
    }
    cur_mod = saved;
    imp->state = 2;
}

/* Report imports that name nothing, and names that a re-export would give
 * to two different items. */
static void check_reexport(Module *m, Import *imp, Module *from)
{
    Import *in;
    Item *it, *mine;
    Found f;

    for (it = from->items; it; it = it->in_module) {
        if (!it->exported
            || (!imp->target && plain_name(it->name) != imp->name))
            continue;
        memset(&f, 0, sizeof f);
        exports(m, it->name, &f);
        mine = own_item(m, it->name);
        if (mine && f.item && mine != f.item)
            f.other = mine;
        if (f.other == it)
            f.other = f.item;
        if (f.other && !(it->clash && f.other->clash)) {
            error_at(imp->path, "this re-exports '%s', but the module "
                     "already has '%s'", item_path(it), item_path(f.other));
            it->clash = f.other->clash = 1;
        }
    }
    if (from->busy)
        return;
    from->busy = 1;
    for (in = from->imports; in; in = in->next)
        if (in->exported && (in->target || in->from))
            check_reexport(m, imp, in->target ? in->target : in->from);
    from->busy = 0;
}

void check_imports(void)
{
    Module *m;
    Import *imp;
    Found f;

    for (m = modules; m; m = m->next) {
        if (m->is_std)
            continue;
        cur_mod = m;
        for (imp = m->imports; imp; imp = imp->next) {
            resolve_import(imp);
            if (imp->target || imp->from)
                continue;
            find_item(imp->path, &f);
            if (f.item && !f.hidden)
                error_at(imp->path, "'%s' is not a module", f.at->name->s);
            else {
                if (!f.item && !f.in) {
                    error_at(imp->path, "there is no module '%s' here",
                             imp->path->name->s);
                    note_file(m, imp->path);
                    m->lacks_import = 1;
                } else
                    not_found(&f);
            }
        }
    }
    if (error_count)
        return;
    for (m = modules; m; m = m->next)
        for (imp = m->imports; imp && !m->is_std; imp = imp->next)
            if (imp->exported)
                check_reexport(m, imp, imp->target ? imp->target
                               : imp->from);
}

/* ---- the names of an external declaration ---- */

/* Only the brackets of t's kind count: if one of another kind is missing
 * inside, the group still ends where it does, and the parser reports what
 * is missing where it is. */
Token *skip_group(Token *t)
{
    int depth, open, close;

    open = t->id;
    close = open == P_LPAREN ? P_RPAREN : open == P_LBRACK ? P_RBRACK
        : P_RBRACE;
    depth = 0;
    for (;; t = t->next) {
        if (t->kind == TK_EOF)
            return t;
        if (t->kind != TK_PUNCT)
            continue;
        if (t->id == open)
            depth++;
        else if (t->id == close && --depth == 0)
            return t->next;
    }
}

static Token *last_of_group(Token *t)
{
    Token *end;

    end = skip_group(t);
    while (t->next != end && t->kind != TK_EOF)
        t = t->next;
    return t;
}

static int is_name(const Token *t)
{
    return t->kind == TK_IDENT && !t->id;
}

/* `packed` is only a word of its own before struct and union. */
int is_packed(const Token *t)
{
    static Name *packed;

    if (!packed)
        packed = intern_str("packed");
    return t->name == packed
        && (t->next->id == K_STRUCT || t->next->id == K_UNION);
}

/* `vector` is only a word of its own before the type of the elements: a
 * word of C's for one, or a name that the name of what is declared
 * follows. */
int is_vector_word(const Token *t)
{
    static Name *vector;

    if (!vector)
        vector = intern_str("vector");
    return t->name == vector
        && (is_c_type(t->next->id) || is_basic(t->next->id)
            || (is_name(t->next) && is_name(t->next->next)));
}

static Item *declares(Decl *d, Token *name)
{
    Item *it;
    DeclRef *r, **p;

    it = add_item(d->mod, name, I_DECL);
    if (d->exported)
        it->exported = 1;
    for (p = &it->decls; *p; p = &(*p)->next)
        if ((*p)->decl == d)
            return it;
    r = xalloc(sizeof *r);
    r->decl = d;
    *p = r;
    return it;
}

/* t is `struct`, `union` or `enum`; returns the token after the specifier.
 * Definitions inside it count too. */
static Token *scan_tag(Decl *d, Token *t)
{
    int kind;
    Token *tag;
    Item *it;

    kind = t->id;
    t = t->next;
    tag = NULL;
    while (is_name(t)) {
        tag = t;
        t = t->next;
        if (t->id != P_SCOPE)
            break;
        tag = NULL;                   /* a path declares nothing */
        t = t->next;
    }
    if (tag && (t->id == P_LBRACE || (t->id == P_SEMI && kind != K_ENUM))) {
        tag->name = tag_name(kind, tag->name);
        it = declares(d, tag);
        it->is_type = 1;
        if (!it->tag)
            it->tag = kind;
    }
    if (t->id != P_LBRACE)
        return t;
    t = t->next;
    while (t->kind != TK_EOF && t->id != P_RBRACE) {
        if (kind == K_ENUM && is_name(t)) {
            declares(d, t);
            while (t->kind != TK_EOF && t->id != P_COMMA
                   && t->id != P_RBRACE)
                t = t->id == P_LPAREN ? skip_group(t) : t->next;
            if (t->id == P_COMMA)
                t = t->next;
        } else if (t->id == K_STRUCT || t->id == K_UNION
                   || t->id == K_ENUM) {
            t = scan_tag(d, t);
        } else {
            t = t->id == P_LPAREN || t->id == P_LBRACK || t->id == P_LBRACE
                ? skip_group(t) : t->next;
        }
    }
    return t->kind == TK_EOF ? t : t->next;
}

/* Is the name at t, the first in its specifiers, a type?  If not, it is
 * the name of a function without a declared type. */
static int looks_like_type(const Token *t)
{
    const Token *n;

    n = t->next;
    if (n->id == P_SCOPE)
        return 1;
    if (n->id == P_LPAREN)
        return n->next->id == P_STAR || n->next->id == P_LPAREN
            || (is_name(n->next) && n->next->next->id == P_RPAREN
                && n->next->next->next->id == P_LPAREN);
    return is_name(n) || n->id == P_STAR || n->id == K_CONST
        || n->id == K_VOLATILE || n->id == K_TYPEDEF || n->id == K_STATIC
        || n->id == K_EXTERN
        || (n->id == P_LBRACK && n->next->id == P_RBRACK);
}

/* Skip a declarator; *func tells whether it declares a function. */
static Token *scan_declarator(Token *t, Token **name, int *func)
{
    int inner;

    while (t->id == P_STAR || t->id == K_CONST || t->id == K_VOLATILE
           || t->id == K_RESTRICT
           || (t->id == P_LBRACK && t->next->id == P_RBRACK))
        t = t->id == P_LBRACK ? t->next->next : t->next;
    inner = 0;
    if (t->id == P_LPAREN) {
        t = scan_declarator(t->next, name, func);
        if (t->id != P_RPAREN)
            return t;
        t = t->next;
        inner = 1;
    } else if (is_name(t)) {
        *name = t;
        t = t->next;
    }
    if (!inner || !*func)
        *func = t->id == P_LPAREN;
    while (t->id == P_LPAREN || t->id == P_LBRACK)
        t = skip_group(t);
    return t;
}

/* Skip to one of `;`, a body, or with commas also `,`. */
static Token *skip_to(Token *t, int commas)
{
    while (t->kind != TK_EOF && t->id != P_SEMI
           && !(commas && t->id == P_COMMA)) {
        if (t->id == K_MODULE || t->id == K_IMPORT || t->id == K_EXPORT)
            break;
        t = t->id == P_LPAREN || t->id == P_LBRACK || t->id == P_LBRACE
            ? skip_group(t) : t->next;
    }
    return t;
}

/* Note that the declaration d declares the name. */
static void declare_name(Decl *d, Token *name, int storage)
{
    Item *it;

    it = declares(d, name);
    it->is_type |= storage == K_TYPEDEF;
    it->has_extern |= storage == K_EXTERN;
}

/* Record the external declaration at t; returns the token after it. */
static Token *scan_decl(Module *m, Token *t, Decl ***end)
{
    Decl *d;
    Token *name, *n, *closed;
    int storage, seen, first, func, plain;

    d = xalloc(sizeof *d);
    d->mod = m;
    **end = d;
    *end = &d->next;
    if (t->id == K_EXPORT) {
        d->exported = 1;
        t = t->next;
    }
    d->start = t;
    if (t->id == K_STATIC_ASSERT) {
        if (d->exported)
            error_at(t, "'static_assert' cannot be exported");
        t = skip_to(t, 0);
        d->end = t->id == P_SEMI ? t->next : t;
        return d->end;
    }
    if (t->id == K_UNITTEST) {
        if (d->exported)
            error_at(t, "a 'unittest' cannot be exported");
        t = t->next;
        if (t->kind == TK_STR)
            t = t->next;
        if (t->id != P_LBRACE)
            fatal_at(t, "expected '{' after 'unittest', or a name and '{'");
        d->end = skip_group(t);
        return d->end;
    }
    storage = seen = 0;
    for (;; t = t->next) {
        switch (t->id) {
        case K_TYPEDEF: case K_EXTERN:
            storage = t->id;
            continue;
        case K_STATIC:
            if (d->exported)
                error_at(t, "'static' keeps a name to its file and 'export' "
                         "gives it to others: leave one of them out");
            continue;
        case K_AUTO: case K_REGISTER: case K_CONST:
        case K_VOLATILE: case K_NORETURN: case K_NODISCARD:
        case K_THREAD_LOCAL:
            continue;
        case K_VOID: case K_VA_LIST:
            seen = 1;
            continue;
        case K_ALIGNAS:
            if (t->next->id == P_LPAREN)
                t = last_of_group(t->next);
            continue;
        }
        if (is_packed(t) || is_vector_word(t))
            continue;
        if (is_basic(t->id) || is_c_type(t->id)) {
            seen = 1;
            continue;
        }
        break;
    }
    plain = 0;
    closed = NULL;
    while (t->kind != TK_EOF) {
        if (t->id == K_STRUCT || t->id == K_UNION || t->id == K_ENUM) {
            /* typedef struct { ... } T; */
            if (storage == K_TYPEDEF && t->id != K_ENUM
                && t->next->id == P_LBRACE)
                plain = t->id;
            t = scan_tag(d, t);
            closed = t;
        } else if (t->id == K_ALIGNAS && t->next->id == P_LPAREN) {
            t = skip_group(t->next);
            continue;
        } else if (is_packed(t) || is_vector_word(t)) {
            t = t->next;
            continue;
        } else if (!seen && is_name(t) && looks_like_type(t)) {
            for (t = t->next; t->id == P_SCOPE;)
                t = t->next->next ? t->next->next : t->next;
        } else if (t->id == K_TYPEDEF || t->id == K_EXTERN) {
            storage = t->id;
            t = t->next;
            continue;
        } else if (t->id == K_CONST || t->id == K_VOLATILE
                   || is_basic(t->id) || t->id == K_NORETURN
                   || t->id == K_NODISCARD
                   || t->id == K_THREAD_LOCAL
                   || (t->id >= K_AUTO && t->id <= K_VOLATILE)) {
            t = t->next;
            continue;
        } else {
            break;
        }
        seen = 1;
    }
    for (first = 1; t->kind != TK_EOF && t->id != P_SEMI; first = 0) {
        name = NULL;
        func = 0;
        t = scan_declarator(t, &name, &func);
        if (!name) {                  /* the parser will complain */
            t = skip_to(t, 0);
            break;
        }
        declare_name(d, name, storage);
        /* such a T is known before its members are, as a tag is: so two of
         * them can refer to each other */
        if (first && plain && name == closed && t->id == P_SEMI)
            own_item(m, name->name)->tag = plain;
        if (first && func && storage != K_TYPEDEF && t->id != P_COMMA
            && t->id != P_SEMI && t->id != P_ASSIGN) {
            /* a definition: its body follows */
            while (t->id != P_LBRACE && t->kind != TK_EOF
                   && t->id != K_EXPORT && t->id != K_MODULE
                   && t->id != K_IMPORT)
                t = t->next;
            d->end = t->id == P_LBRACE ? skip_group(t) : t;
            return d->end;
        }
        t = skip_to(t, 1);
        if (t->id != P_COMMA)
            break;
        t = t->next;
    }
    n = t->id == P_SEMI ? t->next : t;
    if (n == d->start)
        n = n->next;
    d->end = n;
    return n;
}

/* ---- loading ---- */

/* The path of a module's file, relative to the file that declares it, with
 * `.` and `..` removed so that each file has one name. */
static const char *resolve_path(const char *base, const char *rel)
{
    Buf b;
    const char *slash, *s, *e;
    char *q;
    size_t n;

    memset(&b, 0, sizeof b);
    slash = strrchr(base, '/');
    if (rel[0] != '/' && slash)
        buf_put(&b, base, (size_t)(slash - base) + 1);
    buf_puts(&b, rel);
    s = b.p;
    q = xalloc(b.len + 1);
    n = 0;
    if (*s == '/')
        q[n++] = '/';
    while (*s) {
        for (; *s == '/'; s++)
            ;
        for (e = s; *e && *e != '/'; e++)
            ;
        if (e - s == 1 && s[0] == '.') {
            s = e;
            continue;
        }
        if (e - s == 2 && s[0] == '.' && s[1] == '.' && n > 0
            && strcmp(q, "/") != 0
            && !(n >= 2 && q[n - 1] == '.' && q[n - 2] == '.'
                 && (n == 2 || q[n - 3] == '/'))) {
            while (n > 0 && q[n - 1] != '/')
                n--;
            if (n > 1)
                n--;
            q[n] = 0;
            s = e;
            continue;
        }
        if (e > s) {
            if (n > 0 && q[n - 1] != '/')
                q[n++] = '/';
            memcpy(q + n, s, (size_t)(e - s));
            n += (size_t)(e - s);
        }
        s = e;
    }
    q[n] = 0;
    free(b.p);
    return q;
}

/* An import of a module that nobody has declared: is its file there?  Then
 * what is missing is the line that says so. */
static void note_file(Module *m, const Token *name)
{
    const char *file;
    FILE *f;

    file = join(name->name->s, ".", "rkc");
    f = fopen(resolve_path(m->file ? m->file : "", file), "rb");
    if (!f)
        return;
    fclose(f);
    note_at(name, "the file '%s' is there: declare the module before it is "
            "imported, with 'module %s \"%s\";'", file, name->name->s, file);
}

static void scan_module(Module *m, Token *t);

/* Read the file at path as the body of m; at is the declaration, or NULL
 * for the program itself. */
/* A `)`, `]` or `}` that closes nothing is reported before the file is taken
 * apart, as the declarations would not end where they do.  What is left
 * open is for the parser to report: it knows what it expects, and where.
 *
 * A brace too many or too few shows only at the end of the file, or where
 * the last `}` is.  The indentation knows more, where the lines are laid
 * out as the formatter does it: a `}` that begins its line belongs to a `{`
 * in a line that begins at the same column, and a `}` in a line does not
 * close a `{` that begins or ends another.  The first that does not is where
 * a mistake is looked for; but only once the braces are known not to pair,
 * as a layout is not wrong. */

/* The beginning of the last line before end that begins at the column of
 * end, in the block that end is in, whose blocks are of the given depth, if
 * the lines after it begin further right: what a `}` at end looks like it
 * closes. */
static const Token *line_above(const Token *t, const Token *end, int depth)
{
    const Token *found;
    int d, more;

    found = NULL;
    d = more = 0;
    for (; t != end; t = t->next) {
        if (t->kind == TK_PUNCT && t->id == P_RBRACE && --d < depth) {
            /* that block is over, and so is what was found in it */
            found = NULL;
            more = 0;
        }
        if (t->bol && d == depth && t->id != K_CASE && t->id != K_DEFAULT
            && !(t->kind == TK_IDENT && t->next->id == P_COLON)) {
            if (t->col > end->col)
                more = 1;
            else {
                /* a `}` begins something only before `else` */
                found = t->col == end->col
                    && (t->id != P_RBRACE || t->next->id == K_ELSE)
                    ? t : NULL;
                more = 0;
            }
        }
        if (t->kind == TK_PUNCT && t->id == P_LBRACE)
            d++;
    }
    return more ? found : NULL;
}

/* A bracket that is open, and the signs of a mistake in it that are good
 * for as long as it is open. */
struct Open {
    const Token *t;
    int indent;                 /* the column where its line begins */
    int list;                   /* a `{` of an initializer */
    const Token *deep;          /* a `{` that begins no further right */
    const Token *deep_open;     /* ... than this `{`, which it is in */
    const Token *left;          /* a `}` in it that stands left of the line */
    const Token *left_open;     /* ... of this `{`, which it closes */
};

static void check_brackets(const Token *t)
{
    struct Open *open, *o;
    const Token *first, *above, *before;
    const Token *right, *right_open;    /* a `}` too far right, or in a line */
    const Token *sign, *sign_open;
    int n, room, id, column, i, braces, right_depth, is_left;

    first = t;
    before = NULL;
    open = NULL;
    right = right_open = NULL;
    n = room = column = braces = right_depth = 0;
    for (; t->kind != TK_EOF; before = t, t = t->next) {
        if (t->bol)
            column = t->col;
        id = t->kind == TK_PUNCT ? t->id : 0;
        switch (id) {
        case P_LPAREN: case P_LBRACK: case P_LBRACE:
            if (n == room) {
                room = room * 2 + 64;
                open = open ? realloc(open, (size_t)room * sizeof *open)
                    : malloc((size_t)room * sizeof *open);
                if (!open)
                    die("out of memory");
            }
            /* a block in a block begins further right; the block of a
             * case may begin below its switch */
            if (id == P_LBRACE && n > 0 && open[n - 1].t->id == P_LBRACE
                && open[n - 1].t->line != t->line
                && column <= open[n - 1].indent && before->id != P_COLON
                && !open[n - 1].deep) {
                open[n - 1].deep = t;
                open[n - 1].deep_open = open[n - 1].t;
            }
            braces += id == P_LBRACE;
            o = &open[n++];
            o->t = t;
            o->indent = column;
            /* the lines of a list in braces are filled, and its `}`
             * stands where the last of them ends */
            o->list = id == P_LBRACE && before
                && (before->id == P_ASSIGN || before->id == P_COMMA
                    || (before->id == P_LBRACE && o[-1].list));
            o->deep = o->deep_open = o->left = o->left_open = NULL;
            break;
        case P_RBRACE:
            while (n > 0 && open[n - 1].t->id != P_LBRACE)
                n--;
            if (n == 0) {
                if (right && right->bol
                    && (above = line_above(first, right, right_depth)) != NULL)
                    error_at(right, "this '}' stands below the beginning of "
                             "line %d, where no '{' is open, and so closes "
                             "the '{' in line %d: a '{' is missing there, or "
                             "this '}' is one too many",
                             above->line, right_open->line);
                else if (right)
                    error_at(right, "this '}' closes the '{' in line %d, but "
                             "%s: a '{' is missing before it, or a '}' is "
                             "one too many", right_open->line,
                             right->bol ? "does not stand below the "
                             "beginning of that line"
                             : "stands in the middle of a line");
                else if (t->bol
                         && (above = line_above(first, t, 0)) != NULL)
                    error_at(t, "this '}' has no '{' that it closes: does "
                             "what begins in line %d lack its '{'?",
                             above->line);
                else
                    error_at(t, "this '}' has no '{' that it closes");
                exit(1);
            }
            o = &open[--n];
            /* in a line, a `}` that ends a statement closes a `{` of the
             * line */
            if (t->bol ? t->col > o->indent
                : o->t->line != t->line && !o->list
                  && (o->t->bol || o->t->next->bol)
                  && (before->id == P_SEMI || before->id == P_RBRACE
                      || before->id == P_LBRACE)) {
                if (!right) {
                    right = t;
                    right_open = o->t;
                    right_depth = braces;
                }
            } else if (t->bol && t->col < o->indent && n > 0
                       && !o[-1].left) {
                /* the `{` around them is the one that stays open; if
                 * this one was left open in the same way, that was the
                 * first sign */
                o[-1].left = o->left ? o->left : t;
                o[-1].left_open = o->left ? o->left_open : o->t;
                if (o->deep && (!o[-1].deep
                                || o->deep->line < o[-1].deep->line)) {
                    o[-1].deep = o->deep;
                    o[-1].deep_open = o->deep_open;
                }
            }
            braces--;
            break;
        case P_RPAREN: case P_RBRACK:
            if (n > 0 && open[n - 1].t->id == (id == P_RPAREN ? P_LPAREN
                                               : P_LBRACK)) {
                n--;
                break;
            }
            /* is there one that it would close, behind what is open? */
            for (i = n; i > 0 && open[i - 1].t->id
                 != (id == P_RPAREN ? P_LPAREN : P_LBRACK); i--)
                ;
            if (n > 0 && (i > 0 || open[n - 1].t->id != P_LBRACE))
                fatal_at(t, "this '%s' closes nothing: the '%s' in line %d "
                         "is open", t->name->s, open[n - 1].t->name->s,
                         open[n - 1].t->line);
            fatal_at(t, "this '%s' has no '%s' that it closes", t->name->s,
                     id == P_RPAREN ? "(" : "[");
        }
    }
    /* a '{' is open at the end: the first sign in one that is says where */
    sign = sign_open = NULL;
    is_left = 0;
    for (i = 0; i < n; i++) {
        o = &open[i];
        if (o->t->id != P_LBRACE)
            continue;
        if (o->left && (!sign || o->left->line < sign->line)) {
            sign = o->left;
            sign_open = o->left_open;
            is_left = 1;
        }
        if (o->deep && (!sign || o->deep->line < sign->line)) {
            sign = o->deep;
            sign_open = o->deep_open;
            is_left = 0;
        }
    }
    if (sign && is_left) {
        error_at(sign, "this '}' closes the '{' in line %d, but does not "
                 "stand below the beginning of that line: a '}' is missing "
                 "before it, or a '{' is one too many", sign_open->line);
        exit(1);
    }
    if (sign) {
        error_at(sign, "the '{' in line %d is not closed before this: a '}' "
                 "is missing, or a '{' is one too many", sign_open->line);
        exit(1);
    }
    for (; n > 0; n--)
        if (open[n - 1].t->id == P_LBRACE)
            fatal_at(open[n - 1].t, "this '{' is not closed before the end of "
                     "the file");
    free(open);
}

static void load_file(Module *m, const char *path, Token *at)
{
    File *f;
    char *src;
    size_t len;
    Token *t;

    for (f = files; f; f = f->next)
        if (strcmp(f->path, path) == 0) {
            if (f->loading)
                fatal_at(at, "module file '%s' contains itself", path);
            error_at(at, "'%s' is already the file of another module", path);
            note_at(f->declared, "it was declared here");
            return;
        }
    src = read_file(path, &len);
    if (!src) {
        if (!at)
            die("cannot read '%s'", path);
        fatal_at(at, "cannot read module file '%s'", path);
    }
    f = xalloc(sizeof *f);
    f->path = path;
    f->declared = at;
    f->loading = 1;
    *files_end = f;
    files_end = &f->next;
    keep_source(intern_str(path)->s, src, len);
    t = read_tokens(intern_str(path)->s, src, len);
    check_brackets(t);
    scan_module(m, t);
    f->loading = 0;
}

static const char *file_name(const Token *t)
{
    Buf b;
    const char *s;
    unsigned long part[4];
    int k, n;

    if (t->name->s[0] != '"')
        fatal_at(t, "a file name cannot be a wide string");
    memset(&b, 0, sizeof b);
    for (s = t->name->s + 1; *s != '"';) {
        n = char_escape(&s, t, 0, part);
        for (k = 0; k < n; k++)
            buf_putc(&b, (int)part[k]);
    }
    if (b.len < 5 || strcmp(b.p + b.len - 4, ".rkc") != 0)
        error_at(t, "the name of a module file must end in '.rkc'");
    return b.p ? b.p : "";
}

static Token *scan_submodule(Module *m, Token *t, int exported)
{
    Token *name;
    Item *it;
    Module *sub;
    const char *path;

    name = t->next;
    if (!is_name(name))
        fatal_at(t, "expected a name after 'module'");
    if (m == root_mod && name->name == std_mod->name)
        error_at(name, "'std' is the standard library's module");
    it = add_item(m, name, I_MODULE);
    it->exported = exported;
    t = name->next;
    if (t->id == P_LBRACE)
        fatal_at(t, "a module is a file: put what these braces hold in "
                 "'%s.rkc', and write 'module %s \"%s.rkc\";' here",
                 name->name->s, name->name->s, name->name->s);
    if (t->kind != TK_STR)
        fatal_at(t, "expected the name of its file after 'module %s', as in "
                 "'module %s \"%s.rkc\";'", name->name->s, name->name->s,
                 name->name->s);
    path = resolve_path(m->file, file_name(t));
    sub = new_module(name->name, m, path);
    if (it->kind == I_MODULE)
        it->target = sub;
    if (t->next->id != P_SEMI)
        fatal_at(t->next, "expected ';' after the file of module '%s'",
                 name->name->s);
    load_file(sub, path, t);
    return t->next->next;
}

/* Is t the path of a module and nothing else, as in `std;` or `a::b;`?
 * That is no declaration, and an import that has lost its first word. */
static int is_bare_path(const Token *t)
{
    if (t->next->id != P_SCOPE && !(is_name(t) && strcmp(t->name->s, "std") == 0))
        return 0;
    for (; is_name(t); t = t->next->next)
        if (t->next->id != P_SCOPE)
            return t->next->id == P_SEMI;
    return 0;
}

/* t is the first name after `import`. */
static Token *scan_import(Module *m, Token *t, int exported)
{
    Import *imp, **p;

    imp = xalloc(sizeof *imp);
    imp->exported = exported;
    imp->mod = m;
    imp->path = t;
    for (;; t = t->next) {
        if (!is_name(t))
            fatal_at(t, "expected a name in 'import'");
        imp->name = t->name;
        t = t->next;
        if (t->id != P_SCOPE)
            break;
    }
    if (t->id != P_SEMI)
        fatal_at(t, "expected ';' after 'import %s'", imp->name->s);
    for (p = &m->imports; *p; p = &(*p)->next)
        ;
    *p = imp;
    return t->next;
}

/* Split a module, which is the file that begins at t, into declarations. */
static void scan_module(Module *m, Token *t)
{
    Token *n;
    Decl **end;

    end = &m->decls;
    while (t->kind != TK_EOF) {
        n = t->id == K_EXPORT ? t->next : t;
        if (n->kind == TK_EOF)
            fatal_at(t, "expected a declaration after 'export'");
        if (n->id == K_MODULE)
            t = scan_submodule(m, n, n != t);
        else if (n->id == K_IMPORT)
            t = scan_import(m, n->next, n != t);
        else if (is_bare_path(n)) {
            error_at(n, "expected 'import' before '%s'", n->name->s);
            t = scan_import(m, n, n != t);
        } else
            t = scan_decl(m, t, &end);
    }
    *modules_end = m;
    modules_end = &m->next;
}

/* The module of std with this path, such as "stdc::core". */
Item *std_module(const char *path)
{
    Module *m;
    Item *it;
    const char *p;
    size_t n;

    m = std_mod;
    for (p = path;; p += n + 2) {
        n = strcspn(p, ":");
        it = own_item(m, intern(p, n));
        if (!it || it->kind != I_MODULE)
            die("the standard library has no module '%s'", path);
        m = it->target;
        if (!p[n])
            return it;
    }
}

/* The operations of std that no function can be. */
static void add_intrinsics(void)
{
    static const struct { const char *in, *name; int id; } list[] = {
        {"stdc::core", "va_start", K_VA_START},
        {"stdc::core", "va_arg", K_VA_ARG},
        {"stdc::core", "va_end", K_VA_END},
        {"stdc::core", "va_copy", K_VA_COPY},
        {"stdc::core", "offsetof", K_OFFSETOF},
        {"rinka::core", "len", K_LEN},
        {"stdc::core", "alignof", K_ALIGNOF},
        {"stdc::core", "assert", K_ASSERT},
        {"rinka::core", "here", K_HERE},
        {"stdc::atomics", "atomic_load", K_ATOMIC_LOAD},
        {"stdc::atomics", "atomic_store", K_ATOMIC_STORE},
        {"stdc::atomics", "atomic_exchange", K_ATOMIC_EXCHANGE},
        {"stdc::atomics", "atomic_compare_exchange_strong", K_ATOMIC_CAS},
        {"stdc::atomics", "atomic_compare_exchange_weak", K_ATOMIC_CAS},
        {"rinka::atomics", "atomic_fence", K_ATOMIC_FENCE},
        {"stdc::atomics", "atomic_fetch_add", K_ATOMIC_ADD},
        {"stdc::atomics", "atomic_fetch_sub", K_ATOMIC_SUB},
        {"stdc::atomics", "atomic_fetch_and", K_ATOMIC_AND},
        {"stdc::atomics", "atomic_fetch_or", K_ATOMIC_OR},
        {"stdc::atomics", "atomic_fetch_xor", K_ATOMIC_XOR},
        {"rinka::numbers", "checked_add", K_CHECKED_ADD},
        {"rinka::numbers", "checked_sub", K_CHECKED_SUB},
        {"rinka::numbers", "checked_mul", K_CHECKED_MUL},
        {"rinka::vectors", "vector_min", K_VECTOR_MIN},
        {"rinka::vectors", "vector_max", K_VECTOR_MAX},
        {"rinka::vectors", "vector_sqrt", K_VECTOR_SQRT},
        {"rinka::vectors", "vector_signs", K_VECTOR_SIGNS},
        {"rinka::vectors", "vector_choose", K_VECTOR_CHOOSE},
        {"rinka::vectors", "vector_order", K_VECTOR_ORDER},
        {"rinka::vectors", "vector_convert", K_VECTOR_CONVERT},
        {"stdc::errors", "errno", K_ERRNO}
    };
    size_t i;
    Item *m, *it;
    Token *t;

    for (i = 0; i < sizeof list / sizeof list[0]; i++) {
        m = std_module(list[i].in);
        t = xalloc(sizeof *t);
        *t = *m->tok;
        t->name = intern_str(list[i].name);
        it = add_item(m->target, t, I_INTRINSIC);
        it->intrinsic = list[i].id;
        it->exported = 1;
    }
}

void load_program(const char *path)
{
    const char *std;
    File *f;

    std = resolve_path("", join(std_dir, "/", "std.rkc"));
    std_mod = new_module(intern_str("std"), NULL, std);
    std_mod->is_std = 1;
    load_file(std_mod, std, NULL);
    add_intrinsics();
    if (std_file) {
        std_file = resolve_path("", join(std_dir, "/", std_file));
        for (f = files; f && strcmp(f->path, std_file) != 0; f = f->next)
            ;
        if (!f)
            die("'%s' is not a file of the standard library", std_file);
    }
    if (path) {
        path = resolve_path("", path);
        root_mod = new_module(NULL, NULL, path);
        load_file(root_mod, path, NULL);
    }
}

/* The files of the program, without those of std. */
void print_files(FILE *out)
{
    File *f;
    size_t n;

    n = strlen(std_mod->file) - strlen("std.rkc");
    for (f = files; f; f = f->next)
        if (strncmp(f->path, std_mod->file, n) != 0)
            fprintf(out, "%s\n", f->path);
}
