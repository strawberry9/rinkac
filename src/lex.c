/* lex.c - line splicing, and splitting the source into tokens */
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include "cc.h"

static const struct { const char *s; int id; } puncts[] = {
    /* longest first */
    {"...", P_ELLIPSIS}, {"<<=", P_SHLEQ}, {">>=", P_SHREQ},
    {"..", P_DOTDOT}, {"->", P_ARROW}, {"++", P_INC}, {"--", P_DEC}, {"<<", P_SHL},
    {">>", P_SHR}, {"<=", P_LE}, {">=", P_GE}, {"==", P_EQ},
    {"!=", P_NE}, {"&&", P_ANDAND}, {"||", P_OROR}, {"*=", P_MULEQ},
    {"/=", P_DIVEQ}, {"%=", P_MODEQ}, {"+=", P_ADDEQ}, {"-=", P_SUBEQ},
    {"&=", P_ANDEQ}, {"^=", P_XOREQ}, {"|=", P_OREQ}, {"::", P_SCOPE},
    {"[", P_LBRACK}, {"]", P_RBRACK}, {"(", P_LPAREN}, {")", P_RPAREN},
    {"{", P_LBRACE}, {"}", P_RBRACE}, {".", P_DOT}, {"&", P_AND},
    {"*", P_STAR}, {"+", P_PLUS}, {"-", P_MINUS}, {"~", P_TILDE},
    {"!", P_NOT}, {"/", P_SLASH}, {"%", P_PERCENT}, {"<", P_LT},
    {">", P_GT}, {"^", P_XOR}, {"|", P_OR}, {"?", P_QUEST},
    {":", P_COLON}, {";", P_SEMI}, {"=", P_ASSIGN}, {",", P_COMMA},
    {"#", P_HASH}
};

static const struct { const char *s; int id; } keywords[] = {
    {"auto", K_AUTO}, {"break", K_BREAK}, {"case", K_CASE},
    {"char", K_CHAR}, {"const", K_CONST}, {"continue", K_CONTINUE},
    {"default", K_DEFAULT}, {"do", K_DO}, {"double", K_DOUBLE},
    {"else", K_ELSE}, {"enum", K_ENUM}, {"extern", K_EXTERN},
    {"float", K_FLOAT}, {"for", K_FOR}, {"goto", K_GOTO}, {"if", K_IF},
    {"int", K_INT}, {"long", K_LONG}, {"register", K_REGISTER},
    {"return", K_RETURN}, {"short", K_SHORT}, {"signed", K_SIGNED},
    {"sizeof", K_SIZEOF}, {"static", K_STATIC}, {"struct", K_STRUCT},
    {"switch", K_SWITCH}, {"typedef", K_TYPEDEF}, {"union", K_UNION},
    {"unsigned", K_UNSIGNED}, {"void", K_VOID}, {"volatile", K_VOLATILE},
    {"while", K_WHILE},
    {"bool", K_BOOL}, {"__int128", K_INT128},
    {"__builtin_f80", K_F80}, {"true", K_TRUE},
    {"false", K_FALSE}, {"static_assert", K_STATIC_ASSERT},
    {"defer", K_DEFER}, {"unittest", K_UNITTEST},
    {"fallthrough", K_FALLTHROUGH}, {"alignas", K_ALIGNAS},
    {"restrict", K_RESTRICT}, {"asm", K_ASM},
    {"thread_local", K_THREAD_LOCAL},
    {"noreturn", K_NORETURN}, {"nodiscard", K_NODISCARD},
    {"__func__", K_FUNC_NAME},
    {"export", K_EXPORT}, {"import", K_IMPORT}, {"module", K_MODULE},
    {"__builtin_va_list", K_VA_LIST}, {"__builtin_huge_val", K_HUGE_VAL}
};

void lex_init(void)
{
    size_t i;

    for (i = 0; i < sizeof puncts / sizeof puncts[0]; i++)
        intern_str(puncts[i].s)->punct = puncts[i].id;
    for (i = 0; i < sizeof keywords / sizeof keywords[0]; i++)
        intern_str(keywords[i].s)->keyword = keywords[i].id;
}

char *read_file(const char *path, size_t *len)
{
    FILE *f;
    Buf b;
    char tmp[4096];
    size_t n;

    f = fopen(path, "rb");
    if (!f)
        return NULL;
    memset(&b, 0, sizeof b);
    while ((n = fread(tmp, 1, sizeof tmp, f)) > 0)
        buf_put(&b, tmp, n);
    if (ferror(f)) {
        fclose(f);
        return NULL;
    }
    fclose(f);
    buf_putc(&b, 0);
    *len = b.len - 1;
    return b.p;
}

/* Join lines that end in a backslash.  Deleted newlines are remembered in
 * `lines`, which maps each output character to its physical line. */
static char *splice(const char *src, size_t n, int **lines, int **cols,
                    size_t *outlen)
{
    char *out;
    int *ln, *cl, line;
    size_t i, o, start;
    char c;

    out = malloc(n + 3);
    ln = malloc((n + 3) * sizeof *ln);
    cl = malloc((n + 3) * sizeof *cl);
    if (!out || !ln || !cl)
        die("out of memory");
    line = 1;
    i = o = start = 0;
    while (i < n) {
        cl[o] = (int)(i - start) + 1;
        c = src[i++];
        if (c == '\r' && i < n && src[i] == '\n')
            c = src[i++];
        if (c == '\\' && i < n
            && (src[i] == '\n'
                || (src[i] == '\r' && i + 1 < n && src[i + 1] == '\n'))) {
            i += src[i] == '\r' ? 2 : 1;
            line++;
            start = i;
            continue;
        }
        out[o] = c;
        ln[o++] = line;
        if (c == '\n') {
            line++;
            start = i;
        }
    }
    if (o > 0 && out[o - 1] != '\n') {
        out[o] = '\n';
        cl[o] = (int)(i - start) + 1;
        ln[o++] = line;
    }
    out[o] = 0;
    ln[o] = line;
    cl[o] = (int)(i - start) + 1;
    *lines = ln;
    *cols = cl;
    *outlen = o;
    return out;
}

static int is_id(int c)
{
    return isalnum((unsigned char)c) || c == '_';
}

/* Where the line before a token ends, for each token that begins a line:
 * what is missing before it is missing there. */
static struct LineEnd {
    const Token *at;
    int line, col;
} *line_ends;
static int line_end_count, line_end_room;

static void add_line_end(const Token *at, int line, int col)
{
    if (line_end_count == line_end_room) {
        line_end_room = line_end_room * 2 + 256;
        line_ends = line_ends
            ? realloc(line_ends, (size_t)line_end_room * sizeof *line_ends)
            : malloc((size_t)line_end_room * sizeof *line_ends);
        if (!line_ends)
            die("out of memory");
    }
    line_ends[line_end_count].at = at;
    line_ends[line_end_count].line = line;
    line_ends[line_end_count].col = col;
    line_end_count++;
}

/* For a token that begins a line: the place after the token before it, if
 * that is in the same file.  This is looked up for an error only. */
int end_before(const Token *t, int *line, int *col)
{
    int i;

    for (i = line_end_count - 1; i >= 0; i--)
        if (line_ends[i].at == t) {
            *line = line_ends[i].line;
            *col = line_ends[i].col;
            return 1;
        }
    return 0;
}

static void reject_directive(const Token *hash);

Token *lex_buffer(const char *file, const char *src, size_t len)
{
    Token head, *last, *t, err, *first_hash;
    char *text, *p, *q, *end, *last_end;
    int *lines, *cols, bol, space, kind, id, quote;
    size_t n, i;

    /* the mark that some editors begin a file of UTF-8 with */
    if (len >= 3 && memcmp(src, "\357\273\277", 3) == 0) {
        src += 3;
        len -= 3;
    }
    text = splice(src, len, &lines, &cols, &n);
    memset(&head, 0, sizeof head);
    memset(&err, 0, sizeof err);
    err.file = file;
    last = &head;
    first_hash = NULL;
    bol = 1;
    space = 0;
    p = text;
    last_end = text;
    end = text + n;
    for (;;) {
        if (p < end && *p == '\n') {
            bol = 1;
            space = 0;
            p++;
            continue;
        }
        if (p < end && (*p == ' ' || *p == '\t' || *p == '\v'
                        || *p == '\f' || *p == '\r')) {
            space = 1;
            p++;
            continue;
        }
        if (p < end && p[0] == '/' && p[1] == '*') {
            err.line = lines[p - text];
            err.col = cols[p - text];
            for (p += 2; p < end && !(p[0] == '*' && p[1] == '/'); p++)
                ;
            if (p >= end)
                fatal_at(&err, "unterminated comment");
            p += 2;
            space = 1;
            continue;
        }
        if (p + 1 < end && p[0] == '/' && p[1] == '/') {
            while (p < end && *p != '\n')
                p++;
            continue;
        }
        q = p;
        id = 0;
        if (p >= end) {
            kind = TK_EOF;
        } else if (isdigit((unsigned char)*p)
                   || (*p == '.' && isdigit((unsigned char)p[1]))) {
            kind = TK_NUM;
            /* 1..n is not a number that begins with 1. */
            while (is_id(*q) || (*q == '.' && q[1] != '.')
                   || ((*q == '+' || *q == '-')
                       && strchr("eEpP", q[-1])))
                q++;
        } else if (*p == '"' || *p == '\''
                   || (*p == 'L' && (p[1] == '"' || p[1] == '\''))) {
            if (*q == 'L')
                q++;
            quote = *q++;
            kind = quote == '"' ? TK_STR : TK_CHAR;
            while (*q != quote && *q != '\n' && q < end) {
                if (*q == '\\' && q[1] != '\n')
                    q++;
                q++;
            }
            if (*q == quote) {
                q++;
            } else {
                /* what follows it in the line is no code: nothing can be
                 * said about the rest */
                if (first_hash && first_hash->next) {
                    reject_directive(first_hash);
                    if (error_count)
                        exit(EXIT_FAILURE);
                }
                err.line = lines[p - text];
                err.col = cols[p - text];
                fatal_at(&err, quote == '"' ? "this string is not closed: "
                         "there is no '\"' after it in its line"
                         : "this character is not closed: there is no \"'\" "
                         "after it in its line");
            }
        } else if (is_id(*p)) {
            kind = TK_IDENT;
            while (is_id(*q))
                q++;
        } else {
            kind = TK_OTHER;
            q = p + 1;
            for (i = 0; i < sizeof puncts / sizeof puncts[0]; i++)
                if (*p == puncts[i].s[0]
                    && strncmp(p, puncts[i].s, strlen(puncts[i].s)) == 0) {
                    kind = TK_PUNCT;
                    id = puncts[i].id;
                    q = p + strlen(puncts[i].s);
                    break;
                }
        }
        t = xalloc(sizeof *t);
        t->kind = kind;
        t->id = id;
        t->name = intern(p, (size_t)(q - p));
        t->file = file;
        t->line = lines[p - text];
        t->col = cols[p - text];
        t->bol = (char)bol;
        t->space = (char)space;
        /* the token before may have been written in more than one line */
        if (bol && last != &head)
            add_line_end(t, lines[last_end - 1 - text],
                         cols[last_end - 1 - text] + 1);
        last->next = t;
        last = t;
        last_end = q;
        if (bol && id == P_HASH && !first_hash)
            first_hash = t;
        if (kind == TK_EOF) {
            t->bol = 1;
            t->next = t;              /* so that looking ahead ends there */
            break;
        }
        bol = space = 0;
        p = q;
    }
    free(text);
    free(lines);
    free(cols);
    return head.next;
}

/* RinkaC has no preprocessor: say what to write instead. */
/* '#define NAME value' has one thing to become, and the message can write
 * it; 0 if this is another kind of macro. */
static int reject_define(const Token *hash)
{
    const Token *name, *v;
    const char *s, *type;
    int minus;

    name = hash->next->next;
    if (name->bol || name->kind != TK_IDENT)
        return 0;
    v = name->next;
    if (!v->bol && !v->space && v->id == P_LPAREN) {
        error_at(hash, "'#define' is not RinkaC: there are no macros; "
                 "write '%s' as a function", name->name->s);
        return 1;
    }
    minus = !v->bol && v->id == P_MINUS;
    if (minus)
        v = v->next;
    if (v->bol || !v->next->bol)
        return 0;
    if (v->kind == TK_STR && !minus) {
        error_at(hash, "'#define' is not RinkaC: there are no macros; "
                 "write 'const char %s[] = %s;'", name->name->s, v->name->s);
        return 1;
    }
    if (v->kind != TK_NUM)
        return 0;
    s = v->name->s;
    type = "int";
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        if (!s[2] || s[2 + strspn(s + 2, "0123456789abcdefABCDEF")])
            return 0;
        if (strlen(s) > 10 || (strlen(s) == 10 && s[2] >= '8'))
            type = strlen(s) > 10 ? "long" : "unsigned";
    } else if (s[strspn(s, "0123456789")] == 0) {
        if (strlen(s) > 10 || (strlen(s) == 10 && strcmp(s, "2147483647") > 0))
            type = "long";
    } else if (s[strspn(s, "0123456789.eE+-")] == 0) {
        type = "double";
    } else {
        return 0;
    }
    error_at(hash, "'#define' is not RinkaC: there are no macros; write "
             "'const %s %s = %s%s;'", type, name->name->s, minus ? "-" : "",
             s);
    return 1;
}

static void reject_directive(const Token *hash)
{
    static const struct { const char *name, *advice; } known[] = {
        {"include", ""},
        {"define", "there are no macros; use a const object, an enum or a "
                   "function"},
        {"undef", "there are no macros"},
        {"if", "there is no conditional compilation"},
        {"ifdef", "there is no conditional compilation"},
        {"ifndef", "there is no conditional compilation"},
        {"elif", ""}, {"else", ""}, {"endif", ""}
    };
    static const char *included[2];   /* the file that was told */
    const char *s;
    size_t i;
    int own;

    s = hash->next->bol ? "" : hash->next->name->s;
    if (strcmp(s, "include") == 0) {
        /* once for a file, for the library's and for the program's own:
         * they all go for the same reason */
        own = hash->next->next->kind == TK_STR;
        if (included[own] != hash->file)
            error_at(hash, "'#include' is not RinkaC: there are no header "
                     "files; %s", own ? "a module is imported by its name, "
                     "as 'import parts;'"
                     : "'import std;' has all of the library");
        included[own] = hash->file;
        return;
    }
    if (strcmp(s, "define") == 0 && reject_define(hash))
        return;
    for (i = 0; i < sizeof known / sizeof known[0]; i++)
        if (strcmp(s, known[i].name) == 0) {
            if (known[i].advice[0])
                error_at(hash, "'#%s' is not RinkaC: %s", s,
                         known[i].advice);
            return;
        }
    error_at(hash, "'#%s' is not RinkaC: there is no preprocessor", s);
}

/* A character that no token is made of.  Nothing after it can be relied
 * on: a letter outside of ASCII is several of them. */
static void reject_character(const Token *t)
{
    int c;

    c = (unsigned char)t->name->s[0];
    if (c >= 0x80)
        fatal_at(t, "a character outside of ASCII: those stand in strings "
                 "and comments, and a name is made of ASCII letters, digits "
                 "and '_'");
    if (c < ' ' || c == 0x7f)
        fatal_at(t, "the character with the code %d is none that RinkaC "
                 "uses", c);
    fatal_at(t, "'%s' is no character that RinkaC uses outside of strings "
             "and comments", t->name->s);
}

/* The tokens of a source file, keywords marked. */
Token *read_tokens(const char *file, const char *src, size_t len)
{
    /* words of C11 that are plain words here */
    static const char *const c11[][2] = {
        {"_Static_assert", "static_assert"}, {"_Alignof", "alignof"},
        {"_Alignas", "alignas"}, {"_Thread_local", "thread_local"},
        {"__thread", "thread_local"}, {"__restrict", "restrict"},
        {"__restrict__", "restrict"}, {"__volatile__", "volatile"},
        {"__const", "const"}, {"__alignof__", "alignof"},
        {"__asm__", "asm"}
    };
    /* and what is done in another way, or not at all */
    static const char *const others[][2] = {
        {"_Atomic", ("the functions 'atomic_load', 'atomic_fetch_add' and so "
                     "on take the address of any variable")},
        {"_Generic", "no expression depends on a type"},
        {"_Complex", "a structure of two floating numbers does it"},
        {"__inline", ("the compiler finds out which calls to replace by the "
                      "function")},
        {"__inline__", ("the compiler finds out which calls to replace by "
                        "the function")},
        {"__extension__", "there are no extensions to warn of"}
    };
    Token *t, **p;
    size_t i;

    t = lex_buffer(file, src, len);
    for (p = &t; (*p)->kind != TK_EOF;) {
        if ((*p)->bol && (*p)->id == P_HASH) {
            reject_directive(*p);
            do
                *p = (*p)->next;
            while (!(*p)->bol);
            continue;
        }
        if ((*p)->kind == TK_OTHER)
            reject_character(*p);
        if ((*p)->kind == TK_IDENT && (*p)->name->s[0] == '_'
            && (strcmp((*p)->name->s, "__attribute__") == 0
                || strcmp((*p)->name->s, "__declspec") == 0))
            fatal_at(*p, "'%s' is not RinkaC: what it has of the kind are "
                     "the words 'noreturn', 'nodiscard', 'packed' and "
                     "'alignas'", (*p)->name->s);
        if ((*p)->kind == TK_IDENT && (*p)->name->s[0] == '_')
            for (i = 0; i < sizeof c11 / sizeof c11[0]; i++)
                if (strcmp((*p)->name->s, c11[i][0]) == 0)
                    fatal_at(*p, "'%s' is how C writes it: the word is '%s'",
                             c11[i][0], c11[i][1]);
        if ((*p)->kind == TK_IDENT && (*p)->name->s[0] == '_')
            for (i = 0; i < sizeof others / sizeof others[0]; i++)
                if (strcmp((*p)->name->s, others[i][0]) == 0)
                    fatal_at(*p, "there is no '%s': %s", others[i][0],
                             others[i][1]);
        if ((*p)->kind == TK_IDENT && (*p)->name->keyword)
            (*p)->id = (*p)->name->keyword;
        p = &(*p)->next;
    }
    return t;
}

int digit_value(int c)
{
    static const char digits[] = "0123456789abcdef";
    const char *q;

    if (!c)
        return 99;
    q = strchr(digits, tolower((unsigned char)c));
    return q ? (int)(q - digits) : 99;
}

/* Returns the T_* kind of an integer constant. */
int int_literal(const Token *t, unsigned long *v)
{
    const char *s;
    unsigned long n;
    int base, d, over, us, ls;

    s = t->name->s;
    base = 10;
    n = 0;
    over = us = ls = 0;
    if (*s == '0') {
        if ((s[1] == 'x' || s[1] == 'X') && digit_value(s[2]) < 16) {
            base = 16;
            s += 2;
        } else if (s[1] == 'o' && digit_value(s[2]) < 8) {
            base = 8;
            s += 2;
        } else if (digit_value(s[1]) < 10) {
            for (d = 0; digit_value(s[d]) < 8; d++)
                ;
            while (*s == '0' && digit_value(s[1]) < 10)
                s++;
            if (digit_value(s[d]) < 10 || digit_value(*s) >= 8
                || strcmp(s, "0") == 0)
                error_at(t, "'%s' begins with a 0: write '%s'", t->name->s,
                         s);
            else
                error_at(t, "'%s' begins with a 0: write '0o%s' if it is "
                         "octal, or '%s'", t->name->s, s, s);
        }
    }
    while ((d = digit_value(*s)) < base) {
        if (n > (~0UL - (unsigned long)d) / (unsigned long)base)
            over = 1;
        n = n * (unsigned long)base + (unsigned long)d;
        s++;
    }
    for (; *s; s++) {
        if ((*s == 'u' || *s == 'U') && !us)
            us = 1;
        else if ((*s == 'l' || *s == 'L') && !ls) {
            ls = 1;
            if (s[1] == *s)           /* C's long long, which is long */
                s++;
        } else {
            error_at(t, "invalid integer constant '%s'", t->name->s);
            break;
        }
    }
    if (over)
        error_at(t, "integer constant '%s' is too large", t->name->s);
    *v = n;
    if (!ls) {
        if (!us && n <= 0x7fffffffUL)
            return T_INT;
        if ((us || base != 10) && n <= 0xffffffffUL)
            return T_UINT;
    }
    return us || n > ~0UL >> 1 ? T_ULONG : T_LONG;
}

/* The bytes of character c in UTF-8. */
static int utf8_bytes(unsigned long c, unsigned long *out)
{
    int n, i;

    if (c < 0x80) {
        out[0] = c;
        return 1;
    }
    n = c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
    for (i = n - 1; i > 0; i--, c >>= 6)
        out[i] = 0x80 | (c & 0x3f);
    out[0] = c | (0xf00UL >> n & 0xff);
    return n;
}

/* The character that a wide string has for the bytes of UTF-8 at *s. */
static unsigned long utf8_char(const char **s, const Token *t)
{
    static const unsigned long least[] = {0, 0, 0x80, 0x800, 0x10000};
    const char *p;
    unsigned long c, first;
    int n, i;

    p = *s;
    first = c = (unsigned char)*p++;
    *s = p;
    if (c < 0x80)
        return c;
    n = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : 2;
    c &= 0x7fUL >> n;
    for (i = 1; i < n && ((unsigned char)*p & 0xc0) == 0x80; i++)
        c = c << 6 | ((unsigned char)*p++ & 0x3f);
    if (i < n || first < 0xc0 || first > 0xf4 || c < least[n]
        || c > 0x10ffffUL || (c >= 0xd800UL && c < 0xe000UL)) {
        error_at(t, "this has a character that is not UTF-8");
        return 0xfffdUL;
    }
    *s = p;
    return c;
}

/* The character that \uXXXX or \UXXXXXXXX names; *s is behind the u. */
static unsigned long named_char(const char **s, const Token *t, int digits)
{
    unsigned long v;
    int i;

    v = 0;
    for (i = 0; i < digits && digit_value(**s) < 16; i++)
        v = v * 16 + (unsigned long)digit_value(*(*s)++);
    if (i < digits)
        error_at(t, "\\%c needs %d hex digits", digits == 4 ? 'u' : 'U',
                 digits);
    else if (v > 0x10ffffUL || (v >= 0xd800UL && v < 0xe000UL))
        error_at(t, "there is no character with the number 0x%lX", v);
    else
        return v;
    return 0xfffdUL;
}

/* Decode one source character or escape sequence, advancing *s, into the
 * elements of the string: one, but \u can stand for up to four bytes. */
int char_escape(const char **s, const Token *t, int wide, unsigned long *out)
{
    static const char from[] = "'\"?\\abfnrtv";
    static const char to[] = "'\"?\\\a\b\f\n\r\t\v";
    const char *p, *q;
    unsigned long v, max;
    int c, i, over;

    p = *s;
    c = (unsigned char)*p++;
    if (c != '\\') {
        *s = p - wide;
        out[0] = wide ? utf8_char(s, t) : (unsigned long)c;
        return 1;
    }
    max = wide ? 0xffffffffUL : 0xffUL;
    v = 0;
    over = 0;
    c = *p++;
    if (c >= '0' && c <= '7') {
        v = (unsigned long)(c - '0');
        for (i = 0; i < 2 && *p >= '0' && *p <= '7'; i++)
            v = v * 8 + (unsigned long)(*p++ - '0');
        over = v > max;
    } else if (c == 'x') {
        if (digit_value(*p) > 15)
            error_at(t, "\\x used with no following hex digits");
        while (digit_value(*p) < 16) {
            v = v * 16 + (unsigned long)digit_value(*p++);
            if (v > max) {
                over = 1;
                v &= max;
            }
        }
    } else if (c == 'u' || c == 'U') {
        *s = p;
        out[0] = named_char(s, t, c == 'u' ? 4 : 8);
        return wide ? 1 : utf8_bytes(out[0], out);
    } else if (c && (q = strchr(from, c)) != NULL) {
        v = (unsigned long)(unsigned char)to[q - from];
    } else {
        error_at(t, "unknown escape sequence '\\%c'", c);
        v = (unsigned long)(unsigned char)c;
    }
    if (over)
        error_at(t, "escape sequence out of range");
    *s = p;
    out[0] = v & max;
    return 1;
}

long char_literal(const Token *t)
{
    const char *s;
    int wide, n, k, i, size;
    unsigned long v, part[4], first;

    s = t->name->s;
    wide = *s == 'L';
    s += wide + 1;
    v = first = 0;
    for (n = 0; *s != '\''; n += k) {
        k = char_escape(&s, t, wide, part);
        if (n == 0)
            first = part[0];
        for (i = 0; i < k; i++)
            v = wide ? part[i] : v << 8 | part[i];
    }
    if (n == 0)
        error_at(t, "empty character constant");
    if (n == 1 && !wide)
        return (long)v;
    size = first >= 0xf0 ? 4 : first >= 0xe0 ? 3 : first >= 0xc0 ? 2 : 0;
    if (n > 1 && !wide && n == size)
        warn_at(t, "this character has %d bytes, and the value is made of "
                "all of them: with an L before it, L%s, it is the "
                "character's number", n, t->name->s);
    else if (n > 1)
        warn_at(t, "multi-character character constant");
    return (long)(int)(unsigned)v;
}
