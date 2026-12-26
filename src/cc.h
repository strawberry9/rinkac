/* cc.h - shared declarations for the RinkaC compiler.
 *
 * Pipeline:  lex.c (tokens) -> module.c (files, modules, names) ->
 * parse.c + expr.c (building a typed and constant-folded tree) -> ir.c,
 * opt.c and x86.c, or gen.c without optimization (x86-64 System V
 * assembly) -> as.c -> ld.c.  main.c drives them.
 *
 * The host must have a 64-bit long, like the target.
 */
#ifndef CC_H
#define CC_H

#include <stddef.h>
#include <stdio.h>

typedef struct Name Name;
typedef struct Token Token;
typedef struct Type Type;
typedef struct Record Record;
typedef struct Member Member;
typedef struct Enum Enum;
typedef struct Param Param;
typedef struct Sym Sym;
typedef struct Binding Binding;
typedef struct Condition Condition;
typedef struct Node Node;
typedef struct Reloc Reloc;
typedef struct Data Data;
typedef struct Func Func;
typedef struct Module Module;
typedef struct Item Item;
typedef struct Decl Decl;

/* ---- util.c ---- */

/* An interned spelling.  Identical spellings share one Name, so names are
 * compared by address; symbol and tag lookups are field accesses. */
struct Name {
    char *s;
    int len;
    unsigned hash;
    Name *next;
    int keyword;              /* K_* or 0 */
    int missing;              /* where it is reported as not declared */
    int no_member;            /* ... or as a member that is not there */
    int punct;                /* P_* or 0 */
    Binding *ident;           /* innermost local identifier */
    Item *items;              /* module items with this name */
    Sym *linked;              /* object/function known to C by this name */
    struct AsmOp *op;         /* instruction */
    struct AsmSym *asym;      /* symbol of the current assembly */
    struct Section *asec;     /* section of the current assembly */
    struct LinkSym *lsym;     /* symbol of the link */
};

typedef struct Buf {
    char *p;
    size_t len, cap;
} Buf;

void *xalloc(size_t n);       /* zeroed, never freed */
void buf_putc(Buf *b, int c);
void buf_puts(Buf *b, const char *s);
void buf_put(Buf *b, const char *s, size_t n);
Name *intern(const char *s, size_t n);
Name *intern_str(const char *s);

extern int error_count;
extern int error_part;        /* set by new_part; 0: report every error */
int new_part(void);
int new_whole(void);
void end_whole(int outer);
int missing_again(const Token *t);
void lacks_name(void);
int member_missing_again(const Token *t, Record *r);
void check_shown(void);
int is_poisoned(void);
void poison_part(void);
extern int opt_warn;
extern int opt_errors;        /* how many errors are shown; 0 for all */
void error_at(const Token *t, const char *fmt, ...);
void fatal_at(const Token *t, const char *fmt, ...);
void warn_at(const Token *t, const char *fmt, ...);
void note_at(const Token *t, const char *fmt, ...);
void die(const char *fmt, ...);
void keep_source(const char *file, const char *text, size_t len);
int indented_alike(const Token *guard, const Token *body, const Token *next);
/* the name of names[0..n-1] that s is most likely a slip for, or NULL */
const char *nearest_name(const char *s, const char *const *names, int n);
/* calls f for every name there is */
void each_name(void (*f)(Name *n, void *arg), void *arg);

/* ---- lex.c ---- */

enum { TK_EOF, TK_IDENT, TK_NUM, TK_CHAR, TK_STR, TK_PUNCT, TK_OTHER };

struct Token {
    int kind;
    int id;                   /* P_* for punctuators, K_* for keywords */
    Name *name;               /* spelling */
    Token *next;
    const char *file;
    int line;
    int col;                  /* the byte of the line where it begins, from 1 */
    char bol;                 /* first on its line */
    char space;               /* white space before */
};

enum {
    P_NONE = 256,
    P_LBRACK, P_RBRACK, P_LPAREN, P_RPAREN, P_LBRACE, P_RBRACE,
    P_DOT, P_ARROW, P_INC, P_DEC, P_AND, P_STAR, P_PLUS, P_MINUS,
    P_TILDE, P_NOT, P_SLASH, P_PERCENT, P_SHL, P_SHR, P_LT, P_GT,
    P_LE, P_GE, P_EQ, P_NE, P_XOR, P_OR, P_ANDAND, P_OROR, P_QUEST,
    P_COLON, P_SEMI, P_ELLIPSIS, P_ASSIGN, P_MULEQ, P_DIVEQ, P_MODEQ,
    P_ADDEQ, P_SUBEQ, P_SHLEQ, P_SHREQ, P_ANDEQ, P_XOREQ, P_OREQ,
    P_COMMA, P_SCOPE, P_HASH, P_DOTDOT,

    K_AUTO, K_BREAK, K_CASE, K_CHAR, K_CONST, K_CONTINUE, K_DEFAULT,
    K_DO, K_DOUBLE, K_ELSE, K_ENUM, K_EXTERN, K_FLOAT, K_FOR, K_GOTO,
    K_IF, K_INT, K_INT128, K_LONG, K_REGISTER, K_RETURN, K_SHORT, K_SIGNED,
    K_SIZEOF, K_STATIC, K_STRUCT, K_SWITCH, K_TYPEDEF, K_UNION,
    K_UNSIGNED, K_VOID, K_VOLATILE, K_WHILE,
    /* the basic types, in the order of parse.c's basic_type[] */
    K_BOOL, K_F80,
    K_TRUE, K_FALSE, K_STATIC_ASSERT, K_NORETURN, K_NODISCARD, K_DEFER,
    K_UNITTEST,
    K_FALLTHROUGH, K_ALIGNAS, K_RESTRICT, K_ASM, K_THREAD_LOCAL,
    K_FUNC_NAME,
    K_EXPORT, K_IMPORT, K_MODULE,
    /* only for the standard library */
    K_VA_LIST, K_HUGE_VAL,
    /* intrinsics: not keywords but items that std's modules export */
    K_VA_START, K_VA_ARG, K_VA_END, K_VA_COPY, K_OFFSETOF, K_ALIGNOF, K_LEN,
    K_ASSERT, K_ERRNO, K_HERE,
    K_ATOMIC_LOAD, K_ATOMIC_STORE, K_ATOMIC_EXCHANGE, K_ATOMIC_CAS,
    K_ATOMIC_FENCE,
    K_ATOMIC_ADD, K_ATOMIC_SUB, K_ATOMIC_AND, K_ATOMIC_OR, K_ATOMIC_XOR,
    K_CHECKED_ADD, K_CHECKED_SUB, K_CHECKED_MUL,
    K_VECTOR_MIN, K_VECTOR_MAX, K_VECTOR_SQRT, K_VECTOR_SIGNS,
    K_VECTOR_CHOOSE, K_VECTOR_ORDER, K_VECTOR_CONVERT
};

void lex_init(void);
Token *lex_buffer(const char *file, const char *src, size_t len);
int end_before(const Token *t, int *line, int *col);
Token *read_tokens(const char *file, const char *src, size_t len);
char *read_file(const char *path, size_t *len);   /* NULL if unreadable */
int digit_value(int c);
int int_literal(const Token *t, unsigned long *v);  /* T_* */
int char_escape(const char **s, const Token *t, int wide, unsigned long *out);
long char_literal(const Token *t);    /* value; type is int */

/* ---- module.c ---- */

/* A module: the root (the file given to the compiler), std, or one that a
 * `module` declaration made. */
struct Module {
    Name *name;               /* NULL for the root */
    Module *parent;           /* NULL for the root and std */
    const char *path;         /* a::b, or "" for the root */
    const char *file;
    int is_std;               /* std or inside it */
    int busy;                 /* guards against re-export cycles */
    Item *items;
    Decl *decls;
    struct Import *imports;
    int lacks_import;         /* one of them names a module that is not
                                 there */
    Module *next;             /* all modules, the inner ones first */
};

enum { I_DECL, I_MODULE, I_INTRINSIC };

/* A name that a module declares. */
struct Item {
    Name *name;
    int kind;
    Module *mod;              /* where it is declared */
    Token *tok;
    int exported;
    int clash;                /* a conflict of re-exports is reported */
    int is_type;
    int has_extern;           /* some declaration of it says so */
    int used;                 /* the program names it somewhere */
    int tag;                  /* K_STRUCT, K_UNION, K_ENUM, or 0 */
    int intrinsic;            /* K_* */
    Module *target;           /* of I_MODULE */
    struct DeclRef *decls;    /* every declaration of the name, in order */
    /* what parsing the declarations found */
    Sym *sym;
    Item *next;               /* same name, other modules */
    Item *in_module;
};

/* An external declaration.  It is parsed when first needed. */
struct Decl {
    Module *mod;
    Token *start, *end;
    int state;                /* 0, 1 being parsed, 2 done */
    int exported;
    Decl *next;
};

typedef struct DeclRef {
    Decl *decl;
    struct DeclRef *next;
} DeclRef;

/* The outcome of looking up a name or a path a::b::c. */
typedef struct Found {
    Item *item;               /* NULL if nothing has the name */
    Item *other;              /* another candidate: ambiguous */
    int hidden;               /* item is not exported */
    Token *at;                /* the segment that failed */
    Module *in;               /* the module searched for it, if a path */
    Token *end;               /* the token after the path */
} Found;

extern Module *cur_mod;       /* of the declaration being parsed */
extern int type_wanted;       /* the name that is looked up has to be one */
extern Module *root_mod;
extern Module *std_mod;
Item *std_module(const char *path);
extern Module *modules;
extern const char *std_dir;

void load_program(const char *path);
void print_files(FILE *out);
Name *tag_name(int kind, Name *n);
Name *plain_name(Name *n);
Item *own_item(Module *m, Name *n);
Item *add_item(Module *m, Token *name, int kind);
void find_item(Token *t, Found *f);
Item *use_item(Token *t, Token **end);  /* reports errors */
Item *tag_meant(Token *t);
int renamed_type(const Token *t);
void check_imports(void);
int is_inside(const Module *m, const Module *outer);
int used_inside(const Item *it);
const char *item_path(const Item *it);
Token *skip_group(Token *t);  /* t is an opening bracket */

/* ---- type.c ---- */

enum {
    T_VOID, T_BOOL, T_SCHAR, T_UCHAR, T_SHORT, T_USHORT, T_INT, T_UINT,
    T_LONG, T_ULONG, T_I128, T_U128, T_FLOAT, T_DOUBLE,
    T_LDOUBLE,                /* only for std, as __builtin_f80 */
    T_PTR, T_ARRAY, T_FUNC, T_STRUCT, T_UNION,
    T_VECTOR                  /* len numbers of type base in 16 bytes, that
                                 are one value */
};

enum { Q_CONST = 1, Q_VOLATILE = 2, Q_RESTRICT = 4 };

struct Type {
    int kind;
    int quals;
    Type *base;               /* pointee, element or return type */
    long len;                 /* array length, -1 if unknown */
    Param *params;
    int variadic;
    int unknown;              /* function whose parameters nobody knows */
    Record *rec;
    Enum *en;                 /* T_INT: what enumeration it is, or NULL */
    Binding *scope;           /* names declared in the parameter list */
    int element;              /* of a vector, before its [n] has been read */
};

struct Param {
    Name *name;
    Type *type;
    Token *tok;
    int array;                /* written as one: it is a pointer */
    int bad;                  /* its declaration has an error */
    int literal;              /* a call was told that it takes no literal */
    int starred;              /* its function uses it with a `*` too few or
                                 too many */
    int here;                 /* not in calls: they pass where they are */
    int format;               /* checked like the format of printf */
    Param *next;
};

struct Record {
    Name *tag;
    int complete;
    int open;                 /* its members are being read */
    int shown;                /* other modules know its members too: its
                                 declaration with them is exported */
    long size;
    int align;
    int has_const;            /* some member is const, recursively */
    Type *outer;              /* what it is an anonymous member of */
    int flexible;             /* ends in an array without a size */
    Member *members;
    int lost_members;         /* a member has an error and is not there */
    Name *missing;            /* a member that it does not have and that was
                                 reported */
    Module *mod;              /* sees the members that are not exported */
    Item *item;               /* declares it, or NULL if it is local */
    Item *known_as;           /* the typedef that names it as its tag does,
                                 as FILE does struct FILE, or NULL */
    Type *slice;              /* what it is a slice of: see slice_of */
    Type *type;               /* of a slice: the type itself */
    Record *next;             /* the other slices */
};

/* An enumeration.  Its type is an int that knows the constants. */
struct Enum {
    Name *tag;                /* NULL: only constants, which are ints */
    Type *type;
    Item *item;               /* declares it, or NULL if it is local */
    struct EnumConst *consts;
    int nconsts;
    Sym *table;               /* the names for %v, if it was needed */
};

typedef struct EnumConst {
    Sym *sym;
    struct EnumConst *next;
} EnumConst;

struct Member {
    Name *name;               /* NULL for unnamed bit-fields, and for
                                 structures whose members count as those
                                 of the whole */
    Type *type;
    long offset;
    int is_bits;
    int bit_off, bit_width;   /* within the int, or bool, at offset */
    Member *next;
};

extern Type *ty_void, *ty_bool, *ty_uchar, *ty_int, *ty_uint, *ty_long;
extern Type *ty_ulong;
extern Type *ty_float, *ty_double, *ty_ldouble, *ty_wchar;
extern Type *ty_va_list;
extern Type *ty_basic[T_LDOUBLE + 1];

Type *new_type(int kind, Type *base);
Type *ptr_to(Type *t);
Type *array_of(Type *t, long len);
Type *vector_of(Type *t, long len);
Type *slice_of(Type *t);
int is_slice(const Type *t);
Type *qualified(Type *t, int quals);
Type *unqual(Type *t);
long type_size(const Type *t);
int type_align(const Type *t);
int is_integer(const Type *t);
int is_unsigned(const Type *t);
int is_floating(const Type *t);
int is_arith(const Type *t);
int is_scalar(const Type *t);
Enum *enum_of(const Type *t);        /* NULL if it has no name */
int is_record(const Type *t);
int is_wide(const Type *t);          /* __int128, unsigned __int128 */
int is_vector(const Type *t);
int is_block(const Type *t);         /* one that is handled in memory */
int is_complete(const Type *t);
int has_layout(const Type *t);
int compatible(Type *a, Type *b);     /* top-level qualifiers count */
Type *composite(Type *a, Type *b);
Type *promoted(Type *t);
Type *arg_promoted(Type *t);
const char *type_name(Type *t);

/* ---- tree ---- */

enum { S_VAR, S_FUNC, S_TYPEDEF, S_ENUMCONST };

struct Sym {
    int kind;
    Name *name;
    Type *type;
    const char *label;        /* assembler name when static storage */
    int is_static;            /* internal linkage or static local */
    int vreg;                 /* ir.c: its address, when local */
    struct Fn *code;          /* ir.c: function that can be inlined */
    struct FnText *text;      /* gen.c: its code, when all are put out */
    int needed;               /* gen.c: something refers to it */
    int has_linkage;
    int no_return;            /* function that never returns */
    int no_discard;           /* function whose result has to be used */
    int is_tls;               /* an object that each thread has */
    int is_main;              /* what the program begins with */
    int void_main;            /* main without a result, which returns 0 */
    int format;               /* see format_argument */
    int is_local;             /* lives in the frame at offset */
    int align;                /* asked for by alignas, or 0 */
    Sym *room;                /* what it is in, if the frame has less */
    long offset;
    long value;               /* enumeration constant */
    int defined;              /* body or initializer seen */
    int tentative;
    int referenced;           /* number of uses that need the object */
    int is_string;
    int foreign;              /* part of std, already compiled */
    int hidden;               /* and nothing outside of its file can name it */
    int rinkas;               /* and no other library has one of this name */
    int tag;                  /* of a type: the K_STRUCT, K_UNION or K_ENUM
                                 that declares it, or 0 */
    int is_param;
    int array_param;          /* a pointer that is written as an array */
    int bad;                  /* declared with an error: what is said of its
                                 uses is not worth reporting */
    int starred;              /* a use of it had a `*` too few or too many:
                                 a second says that it is the declaration */
    int shown;                /* a note showed its declaration */
    int used;                 /* how often the program names it */
    int stored;               /* ... as what a plain `=` assigns to */
    int flow;                 /* flow.c: its number, or -1 */
    int bare;                 /* a structure of std's that has to be zeros
                                 before its first use, and is not; 2 for a
                                 structure that has such a member */
    int loop;                 /* flow.c: the loop whose condition reads it */
    struct Body *body;        /* parse.c: of a function still to compile */
    Data *data;
    Node *constant;           /* the value of a const scalar, if known */
    Token *tok;
    Sym *next;                /* list of all static-storage objects */
};

struct Binding {
    Name *name;
    int depth;
    Sym *sym;
    Binding *outer;           /* shadowed binding */
    Binding *next;            /* others in this scope */
};

struct Reloc {
    long offset;
    Sym *sym;
    long addend;
    Reloc *next;
};

/* Contents of an initialized static object. */
struct Data {
    char *p;
    long len, cap;
    Reloc *relocs;
};

enum {
    /* expressions */
    N_NUM, N_FNUM, N_VAR, N_MEMBER, N_DEREF, N_ADDR, N_CAST, N_NEG,
    N_BITNOT, N_NOT, N_MUL, N_DIV, N_MOD, N_ADD, N_SUB, N_SHL, N_SHR,
    N_LT, N_LE, N_EQ, N_NE, N_AND, N_XOR, N_OR, N_ANDAND, N_OROR,
    N_COND, N_COMMA, N_ASSIGN, N_CALL, N_VASTART, N_VAARG,
    N_ASM,                    /* the values for it are in b */
    N_PAIR,                   /* see wide.c */
    N_PACKED,                 /* see vector.c */
    /* statements */
    N_EXPR, N_BLOCK, N_IF, N_LOOP, N_SWITCH, N_LABEL, N_JUMP, N_RETURN
};

struct Node {
    int kind;
    Type *type;
    Token *tok;
    Node *a, *b, *c;          /* operands; N_COND, N_IF: a ? b : c;
                                 N_LOOP: for (; a; b) c; N_CAST: c is the
                                 vector of which a is element num, or NULL */
    Node *next;               /* argument or statement list */
    Node *unused;             /* cheaper form when the value is unused */
    long num;                 /* N_NUM; N_VAR: counted in sym->referenced;
                                 N_COND: checks an index of so many elements,
                                 or, if it is -1, one of a slice;
                                 N_COMMA: its value has to be used */
    long double fnum;         /* N_FNUM */
    Sym *sym;                 /* N_VAR, temporary of N_CALL/N_VAARG */
    Member *mem;              /* N_MEMBER */
    int label;                /* N_LABEL, N_JUMP target; N_SWITCH default */
    int brk, cont;            /* labels of loops and switches */
    int post;                 /* N_LOOP: test after the body */
    int overflow;             /* N_NUM, N_FNUM: folding overflowed */
    int inexact;              /* N_NUM: a division that had a remainder */
    int effects;              /* ir.c: 1 has none, 2 has some */
    struct Case *cases;       /* N_SWITCH */
    struct Variable *locals;  /* N_BLOCK, with -g */
    struct Asm *text;         /* N_ASM */
};

typedef struct Variable {
    Sym *sym;
    struct Variable *next;
} Variable;

typedef struct Case {
    long value;
    int label;
    struct Case *next;
} Case;

struct Func {
    Sym *sym;
    Param *params;
    Sym **param_syms;
    int nparams;
    Node *body;
    Token *end;               /* the last brace */
    long frame;               /* bytes of locals allocated so far */
    Sym *name;                /* __func__, if it is used */
    Type *misfit;             /* what a `return` had that is not the result */
};

/* ---- debug.c ---- */

extern int opt_debug;

enum { FRAME_KEEP = -1, FRAME_BACK = -2 };    /* instead of an offset */

void debug_function(Func *f, int simple);
void debug_start(Func *f);
void debug_line(const Token *t);
int debug_block(Node *n, int end);
void debug_locals(Node *n);
void debug_frame(long offset, int reg, int saved);
void debug_code_end(void);
struct FnDebug *debug_end(void);
void debug_keep(struct FnDebug *d);
void debug_object(Sym *s);
void debug_finish(const char *root);

/* gen.c: where the text goes; returns where it went before */
Buf *emit_to(Buf *b);
void emit_buf(const Buf *b);
void emit(const char *fmt, ...);      /* %s %c %d %u %ld %+ld %lu %% */
void emit_line(const char *fmt, ...);
void emit_label(int l);
#define PROBED_FRAME 32768L   /* frames from this size on are entered by pages */
void make_frame(long frame);
extern int opt_places;        /* make the list that gen.c describes: 1 without lines */
void place_row(const Token *t);
void place_frame(long size, int pushed);

/* ---- machine.c ---- */

typedef struct AsmLine {
    char *s;
    Token *tok;
    struct AsmLine *next;
} AsmLine;

/* An asm statement.  Registers are numbered as in ir.h. */
typedef struct Asm {
    AsmLine *line, **end;
    Node *args;               /* the values for in[], in order */
    int nin, nout, nchanged;
    int in[32], out[32], changed[32];
    Sym *to[32];              /* objects for what is in out[] afterwards */
} Asm;

extern const char *const reg_names[4][17];
Asm *new_asm(void);
void asm_line(Asm *a, const char *s, size_t n, Token *t);
void asm_in(Asm *a, Node *n, int reg);
Node *asm_out(Asm *a, Type *ty, int reg, Token *t);
Node *asm_node(Asm *a, Token *t);
Node *asm_statement(void);
Node *atomic(int what, Token *t);
Node *checked(int what, Token *t);
int asm_changes(const Asm *a, int *reg);
void emit_asm(const Asm *a);

/* ---- wide.c ---- */

/* a, then b; either may be NULL */
Node *then(Node *a, Node *b);
/* n, or an object with its value that *pre sets, so that the result can be
 * used more than once */
Node *keep_value(Node *n, Node **pre, Token *t);
/* ---- vector.c ---- */

enum { PK_TWO, PK_ONE, PK_SELF, PK_IMM = 4 };

typedef struct Packed {
    const char *name;         /* of the instruction */
    int form;                 /* PK_TWO: a = a op b; PK_ONE: result = op a;
                                 PK_SELF: a = a op n; with PK_IMM it has a
                                 number too */
} Packed;

const Packed *packed_op(long num);
Node *vector_binary(int kind, Node *a, Node *b, Token *t);
Node *vector_unary(int negative, Node *n, Token *t);
Node *vector_spread(Node *n, Type *v, Token *t);
Node *vector_element(Node *n, long i, Token *t);
Node *vector_function(int what, Token *t);

int is_wide_const(const Node *n);
int wide_fits(const Node *n, const Type *to);
Node *wide_again(const Node *n, Token *t);
Node *wide_binary(int kind, Node *a, Node *b, Token *t);
Node *wide_not(Node *n, Token *t);
Node *wide_cast(Node *n, Type *type, Token *t);
Node *wide_store(Node *lhs, Node *rhs, Token *t);
Node *wide_cond(Node *c, Node *a, Node *b, Token *t);
Node *checked_wide(int what, Node *a, Node *b, const Type *to, Sym *v,
                   Token *t);
Node *wide_text(Node *n, int c, Token *t);

/* ---- expr.c ---- */

extern Token *tok;            /* current token */
extern Func *cur_func;
extern int unevaluated;       /* inside sizeof */
extern int only_checked;      /* inside a unittest that is not compiled */

Node *new_node(int kind, Type *type, Token *t);
Node *new_num(long v, Type *type, Token *t);
Node *new_fnum(long double v, Type *type, Token *t);
Node *truth(Node *n, Token *t);      /* n as a condition */
Node *reusable(Node *n, Node **pre);  /* an lvalue to be used twice */
Node *new_var(Sym *s, Token *t);
Node *new_binary(int kind, Node *a, Node *b, Token *t);
Node *new_cast(Node *n, Type *type, Token *t);
Node *decay(Node *n);                 /* value of n, arrays to pointers */
Node *assign_conv(Node *n, Type *to, Token *t, const char *what);
int slice_parts(Node *n, Type *to, Node **ptr, Node **len);
Node *slice_conv(Node *n, Type *to, Token *t);
Node *slice_arguments(Node *n, Token *t);
Node *discard(Node *n);
Node *new_store(Node *lhs, Node *rhs, Token *t);  /* same types */
Node *condition(const char *what);
int has_no_effect(const Node *n);
extern int may_wrap;          /* the constants folded now, without an error */
void check_condition(void);   /* that it is no assignment by mistake */
Node *effect_expression(void);        /* its value is not used */
Node *statement_expression(void);
Node *returned_expression(void);
int ends_expression(const Token *t);
extern int mismatches;        /* initial values that differ by a `*` */
int is_local_address(const Node *n);
int is_local_slice(const Node *n);
Node *expression(void);
Node *assignment(void);
Node *conditional(void);
int modifiable(Node *n, Token *t);    /* or it reports an error */
Node *new_deref(Node *p, Token *t);
Member *find_member(const Record *r, const Name *name);
const char *member_meant(const Record *r, const char *s);
Node *new_comma(Node *a, Node *b);
long const_int(const char *what);     /* parse a constant expression */
void check_overflow(Node *n);
int const_addr(Node *n, Sym **sym, long *off);
Type *string_type(Token *t, Data *d); /* consume adjacent literals */
Sym *new_static(Type *type, const char *stem);
long wrap(long v, const Type *t);

/* ---- parse.c ---- */

int begins_as_zeros(const Type *ty);
int accept(int id);
Token *expect(int id);
int is_basic(int id);
int is_c_type(int id);
int is_typename(const Token *t);
int is_packed(const Token *t);        /* packed struct, packed union */
int is_vector_word(const Token *t);   /* vector float */
Type *type_name_decl(void);
Node *compound_literal(Type *ty, Token *t);
Sym *lookup(Name *n);
Sym *new_temp(Type *type);
int new_label(void);
void data_put(Data *d, long off, const char *p, long n);
void parse_program(void);
void complete_record(Record *r);      /* parse its definition, if any */
void complete_enum(Enum *e);
Sym *item_sym(Item *it, Token *t);
Node *text_node(const char *s, Token *t);
Node *place_of(Token *t);       /* the place of t, as a constant Location */
Type *std_type(const char *mod, const char *name);
Node *name_of_file(Token *t);    /* the name of its file, as a string */
Node *parse_in(Module *m, const char *text, Token *t);

int has_effects(Node *n);
int calls_noreturn(const Node *n);

/* ---- flow.c ---- */

void check_values(Node *body);

/* blocks.c */
void check_blocks(const Node *n);

/* ---- format.c ---- */

int format_argument(const char *name);
void check_time_format(const Node *f);

/* conditions.c */
int same_thing(const Node *a, const Node *b);
const Node *without_casts(const Node *n);
Condition *add_condition(Condition *before, const Node *n, Token *first,
                         Token *end, int op);

/* library.c */
void check_library_call(const Node *call, const Sym *callee);
const char *loose_truth(const Node *n);
void check_block(const Node *value, Type *type);
Sym *freed_by(const Node *call);
int is_lock_module(const char *path);
int is_zeros_module(const char *path);
int takes_zeros(const Sym *f);
void check_format(Node **args, int which);
int members_known(const Record *r);
void note_hidden(Type *ty, Token *t);
extern Sym *statics;          /* every object with static storage */

/* ---- gen.c ---- */

extern int opt_level;
extern int opt_absolute;      /* addresses are known, and below 2 GB */
extern int opt_expand_std;    /* the program has std's own functions */
extern int check_only;
void gen_begin(Buf *out);
void gen_function(Func *f);
void gen_end(const char *root);

/* ---- as.c ---- */

void assemble(const char *file, char *text, Buf *out);

/* ---- main.c ---- */

extern int opt_assert;
extern int opt_bounds;
extern int opt_trap;          /* a failed check stops at an invalid
                                 instruction, as there is no system */
extern int opt_unittest;      /* make a program that runs the unittests */
extern const char *test_filter;       /* only those with this in their name */
extern const char *std_file;  /* the file of std to compile, from
                                  std_dir; or NULL */

void shell_quote(Buf *b, const char *s);

/* ---- ld.c ---- */

void link_input(const char *name, char *data, size_t len);
void link_std(int no_system);     /* the next library is std */
void link_library(const char *name, char *data, size_t len);
void link_output(const char *path, const char *entry, unsigned long base,
                 int flat);

#endif
