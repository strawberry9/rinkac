/* library.c - mistakes in calls of std's functions
 *
 * Only what cannot be right whatever the program does is reported, and so
 * only for arguments that say it themselves: a constant, a literal, a whole
 * array.  Formats are the matter of format.c. */
#include <limits.h>
#include <string.h>
#include "cc.h"

/* The functions of the library that write as many bytes as they are told,
 * or as a text has: where they write to, and where the number is.  The first
 * ones are for bytes, and can fill an object from its first row or member
 * on. */
enum { FOR_BYTES = 6 };
static const struct Room {
    const char *name;
    int to, size, times, text;
} rooms[] = {
    {"memcpy", 0, 2, -1, -1}, {"memmove", 0, 2, -1, -1},
    {"memset", 0, 2, -1, -1}, {"read", 1, 2, -1, -1},
    {"recv", 1, 2, -1, -1}, {"fread", 0, 1, 2, -1},
    {"strncpy", 0, 2, -1, -1}, {"fgets", 0, 1, -1, -1},
    {"snprintf", 0, 1, -1, -1}, {"vsnprintf", 0, 1, -1, -1},
    {"getcwd", 0, 1, -1, -1}, {"strftime", 0, 1, -1, -1},
    {"strlcpy", 0, 2, -1, -1}, {"strlcat", 0, 2, -1, -1},
    {"strcpy", 0, -1, -1, 1}, {"strcat", 0, -1, -1, 1}
};

static Node *argument(Node *args, int k)
{
    while (args && k-- > 0)
        args = args->next;
    while (args && args->kind == N_CAST)
        args = args->a;
    return args;
}

/* memset(p, sizeof x, 0): nothing is set. */
static void check_memset(const Node *call)
{
    const Node *value, *size;

    value = argument(call->b, 1);
    size = argument(call->b, 2);
    if (size && size->kind == N_NUM && size->tok->kind == TK_NUM
        && size->num == 0 && value
        && !(value->kind == N_NUM && value->num == 0))
        error_at(size->tok, "this lets 'memset' set 0 bytes: what they are "
                 "set to comes before how many there are");
}

/* How many bytes are there from the place n to the end of the object that it
 * is a part of?  LONG_MAX if that is not known. */
static long room_from(const Node *n)
{
    const Node *at;
    long room, before;

    before = 0;
    if (n->kind == N_MEMBER) {
        room = room_from(n->a);
        before = n->mem->offset;
    } else if (n->kind == N_DEREF) {
        at = n->a;
        if (at->kind == N_ADD) {
            before = at->b->kind == N_NUM ? at->b->num : 0;
            at = at->a;
        }
        while (at->kind == N_CAST)
            at = at->a;
        if (at->kind != N_ADDR)       /* what a pointer points to */
            return n->type->kind == T_ARRAY ? LONG_MAX : type_size(n->type);
        room = room_from(at->a);
    } else {
        return is_complete(n->type) ? type_size(n->type) : LONG_MAX;
    }
    return room == LONG_MAX ? room : room - before;
}

/* A call of such a function with a whole array to write to, and a number
 * of bytes that is known: the array has to have them. */
static void check_room(const Node *call, const Sym *callee)
{
    const struct Room *r;
    Node *to, *size, *times, *text;
    long room, bytes;
    size_t i;

    for (i = 0; i < sizeof rooms / sizeof rooms[0]; i++)
        if (strcmp(callee->name->s, rooms[i].name) == 0)
            break;
    if (i == sizeof rooms / sizeof rooms[0])
        return;
    r = &rooms[i];
    to = argument(call->b, r->to);
    if (!to || to->kind != N_ADDR || to->a->type->kind != T_ARRAY
        || to->a->type->len <= 1 || !is_complete(to->a->type))
        return;                       /* [1] may stand for more, at an end */
    room = type_size(to->a->type);
    if (r->text >= 0) {
        text = argument(call->b, r->text);
        if (!text || text->kind != N_ADDR || text->a->kind != N_VAR
            || !text->a->sym->is_string)
            return;
        bytes = (long)strlen(text->a->sym->data->p) + 1;
        if (bytes > room)
            error_at(text->tok, "the text takes %ld bytes with the 0 that "
                     "ends it, and the array that it is copied to has %ld",
                     bytes, room);
        return;
    }
    size = argument(call->b, r->size);
    times = r->times >= 0 ? argument(call->b, r->times) : NULL;
    if (!size || size->kind != N_NUM || (times && times->kind != N_NUM))
        return;
    bytes = size->num;
    if (times && bytes > 0 && times->num > LONG_MAX / bytes)
        return;
    if (times)
        bytes *= times->num;
    if (bytes > room && (i >= FOR_BYTES || bytes > room_from(to->a)))
        error_at(size->tok, "this lets '%s' write %ld bytes, and the array "
                 "that it writes to has %ld", r->name, bytes, room);
}

/* strncat's number is how much of the text is added, not the room. */
static void check_strncat(const Node *call)
{
    const Node *to, *size;

    to = argument(call->b, 0);
    size = argument(call->b, 2);
    if (to && to->kind == N_ADDR && to->a->type->kind == T_ARRAY
        && is_complete(to->a->type) && size && size->kind == N_NUM
        && size->num > 1 && size->num == type_size(to->a->type))
        error_at(size->tok, "'strncat' adds up to this many bytes and a 0 to "
                 "what the array has already: 'strlcat' takes the size of the "
                 "array");
}

/* The mode of fopen: r, w or a, then + and b in any order, and x to make a
 * file that must not exist. */
static void check_mode(const Node *call, int k)
{
    const Node *mode;
    const char *s, *p;

    mode = argument(call->b, k);
    if (!mode || mode->kind != N_ADDR || mode->a->kind != N_VAR
        || !mode->a->sym->is_string)
        return;
    s = mode->a->sym->data->p;
    if (*s && strchr("rwa", *s)) {
        for (p = s + 1; *p && strchr("+bxetcm", *p); p++)
            ;
        if (!*p)
            return;
    }
    error_at(mode->tok, "this is no mode to open a file in: 'r' reads, 'w' "
             "writes a new file, 'a' adds at the end, and a '+' after it "
             "does both");
}

/* free(&x), free(array): neither comes from malloc. */
static void check_free(const Node *call, const char *name)
{
    const Node *p, *whole;

    p = argument(call->b, 0);
    if (!p || p->kind != N_ADDR)
        return;
    for (whole = p->a; whole->kind == N_MEMBER; whole = whole->a)
        ;
    if (whole->kind == N_VAR && whole->sym->name && !whole->sym->is_string)
        error_at(p->tok, "'%s' takes what 'malloc' gave, and this is a part "
                 "of '%s' itself", name, whole->sym->name->s);
}

/* The block that `value` asks for becomes the target of a pointer to `type`:
 * it has to have room for one, as malloc(sizeof(Item *)) does not for an
 * Item. */
void check_block(const Node *value, Type *type)
{
    static const struct { const char *name; int size; } makers[] = {
        {"malloc", 0}, {"realloc", 1}, {"calloc", 0}, {"need", 0},
        {"resize", 1}, {"arena_alloc", 1}, {"grow", 2}, {"map_add", 2}
    };
    const Node *n, *size, *times;
    const Sym *f;
    long bytes;
    int i;

    for (n = value; n->kind == N_CAST; n = n->a)
        ;
    if (n->kind != N_CALL || n->a->kind != N_ADDR || n->a->a->kind != N_VAR
        || !is_complete(type) || type->kind == T_FUNC)
        return;
    f = n->a->a->sym;
    if (!f->foreign || !f->name)
        return;
    for (i = 0; strcmp(f->name->s, makers[i].name) != 0; i++)
        if (i + 1 == (int)(sizeof makers / sizeof makers[0]))
            return;
    size = argument(n->b, makers[i].size);
    times = strcmp(f->name->s, "calloc") == 0 ? argument(n->b, 1) : NULL;
    if (!size || size->kind != N_NUM || size->num <= 0
        || (times && (times->kind != N_NUM || times->num <= 0
                      || times->num > LONG_MAX / size->num)))
        return;
    bytes = times ? size->num * times->num : size->num;
    if (bytes < type_size(type))
        error_at(size->tok, "this block has %ld byte%s, and the '%s' that it "
                 "is for has %ld", bytes, bytes == 1 ? "" : "s",
                 type_name(unqual(type)), type_size(type));
}

/* Has this argument alone no effect, whatever those after it do? */
static int is_plain(const Node *arg)
{
    Node one;

    one = *arg;
    one.next = NULL;
    return has_no_effect(&one);
}

/* The text of a literal, or NULL. */
static const char *literal(const Node *n)
{
    return n && n->kind == N_ADDR && n->a->kind == N_VAR
        && n->a->sym->is_string ? n->a->sym->data->p : NULL;
}

/* A text that is copied to itself. */
static void check_itself(const Node *call)
{
    const Node *to, *from;

    to = argument(call->b, 0);
    from = argument(call->b, 1);
    if (to && from && is_plain(to) && same_thing(to, from))
        error_at(from->tok, "this is where '%s' writes to: the two must "
                 "not overlap", call->a->a->sym->name->s);
}

/* A text that is printed into itself.  Its address, with %p, can be. */
static void check_printed(const Node *call, int format)
{
    const Node *to;
    const char *p;
    Node *arg;

    to = argument(call->b, 0);
    p = literal(argument(call->b, format));
    if (!to || !p || !is_plain(to))
        return;
    for (arg = call->b; format-- >= 0; )
        arg = arg->next;
    for (; *p && arg; p++) {
        if (*p != '%')
            continue;
        for (p++; *p && strchr("-+ #0123456789.*lhjztL", *p); p++)
            if (*p == '*' && arg)
                arg = arg->next;
        if (!*p || !arg)
            return;
        if (*p == '%')
            continue;
        if (*p == 's' && same_thing(to, argument(arg, 0)))
            error_at(arg->tok, "this is where '%s' writes to while it reads "
                     "it: print to another array, or add to the end",
                     call->a->a->sym->name->s);
        arg = arg->next;
    }
}

/* The fewest characters that the format makes, without what texts add. */
static long least_length(const char *p)
{
    long n, width;

    for (n = 0; *p; p++) {
        if (*p != '%') {
            n++;
            continue;
        }
        for (p++; *p && strchr("-+ #0", *p); p++)
            ;
        for (width = 0; *p >= '0' && *p <= '9' && width < 100000; p++)
            width = width * 10 + *p - '0';
        if (*p == '*')
            p++;
        if (*p == '.') {
            for (p++; (*p >= '0' && *p <= '9') || *p == '*'; p++)
                ;
            if (*p != 'f' && *p != 'e' && *p != 'g' && *p != 'a')
                width += width == 0 ? -1 : 0;     /* %.0d of 0 is nothing */
        }
        for (; *p == 'l' || *p == 'h'; p++)
            ;
        if (!*p)
            break;
        if (width > 0)
            n += width;
        else if (width == 0 && *p != 's' && *p != 'n')
            n++;
    }
    return n;
}

/* sprintf to an array that cannot hold even the shortest result. */
static void check_sprintf(const Node *call)
{
    const Node *to, *format;
    long least;

    to = argument(call->b, 0);
    format = argument(call->b, 1);
    if (!to || to->kind != N_ADDR || to->a->type->kind != T_ARRAY
        || to->a->type->len <= 1 || !is_complete(to->a->type) || !format
        || format->kind != N_ADDR || format->a->kind != N_VAR
        || !format->a->sym->is_string)
        return;
    least = least_length(format->a->sym->data->p) + 1;
    if (least > type_size(to->a->type))
        error_at(format->tok, "this makes at least %ld bytes with the 0 that "
                 "ends them, and the array that it is printed to has %ld",
                 least, type_size(to->a->type));
}

/* open with O_CREAT takes whatever stands in a register as the rights. */
static void check_open(const Node *call)
{
    const Node *flags;

    flags = argument(call->b, 1);
    if (flags && flags->kind == N_NUM && (flags->num & 0100)
        && !argument(call->b, 2))
        error_at(flags->tok, "with 'O_CREAT', 'open' takes a third argument, "
                 "who may do what with the file: 0o644 lets others read it");
}

/* execl("ls", "ls", "-l"): without a NULL it takes what comes after them. */
static void check_execl(const Node *call)
{
    const Node *arg, *last;

    last = NULL;
    for (arg = call->b->next; arg; arg = arg->next) {
        for (last = arg; last->kind == N_CAST; last = last->a)
            ;
        if (last->kind == N_NUM)
            return;
    }
    if (last && last->kind == N_ADDR && last->a->kind == N_VAR
        && last->a->sym->is_string)
        error_at(last->tok, "a NULL has to follow the last argument: '%s' "
                 "cannot know how many there are", call->a->a->sym->name->s);
}

/* fseek(f, SEEK_END, 0): the constant's name says where it belongs. */
static void check_seek(const Node *call)
{
    const Node *offset;

    offset = argument(call->b, 1);
    if (offset && offset->kind == N_NUM && offset->tok->name
        && strncmp(offset->tok->name->s, "SEEK_", 5) == 0)
        error_at(offset->tok, "'%s' says from where, and comes last: the "
                 "offset comes before it", offset->tok->name->s);
}

/* The call of a function of std, after its arguments were converted. */
void check_library_call(const Node *call, const Sym *callee)
{
    const char *s;

    if (!callee->has_linkage || !callee->foreign)
        return;                       /* the program's own has its own rules */
    s = callee->name->s;
    check_room(call, callee);
    if (strcmp(s, "sprintf") == 0 || strcmp(s, "snprintf") == 0)
        check_printed(call, s[1] == 'n' ? 2 : 1);
    else if (strncmp(s, "strcpy", 6) == 0 || strncmp(s, "strcat", 6) == 0
             || strcmp(s, "strncpy") == 0 || strcmp(s, "strncat") == 0
             || strcmp(s, "strlcpy") == 0 || strcmp(s, "strlcat") == 0
             || strcmp(s, "memcpy") == 0)
        check_itself(call);
    if (strcmp(s, "memset") == 0)
        check_memset(call);
    else if (strcmp(s, "strftime") == 0)
        check_time_format(argument(call->b, 2));
    else if (strcmp(s, "strncat") == 0)
        check_strncat(call);
    else if (strcmp(s, "sprintf") == 0)
        check_sprintf(call);
    else if (strcmp(s, "fopen") == 0 || strcmp(s, "freopen") == 0
             || strcmp(s, "fdopen") == 0)
        check_mode(call, 1);
    else if (strcmp(s, "free") == 0 || strcmp(s, "realloc") == 0)
        check_free(call, s);
    else if (strcmp(s, "execl") == 0 || strcmp(s, "execlp") == 0)
        check_execl(call);
    else if (strcmp(s, "open") == 0)
        check_open(call);
    else if (strcmp(s, "fseek") == 0 || strcmp(s, "lseek") == 0
             || strcmp(s, "fseeko") == 0)
        check_seek(call);
}

/* Functions whose result is 0 or not 0, but no certain number: returns what
 * to say of n, or NULL. */
const char *loose_truth(const Node *n)
{
    static const char *const orders[] = {
        "strcmp", "strncmp", "memcmp", "strcoll", "strcasecmp",
        "strncasecmp", "wcscmp", "wcsncmp", "wmemcmp", "slice_compare"
    };
    static const char *const kinds[] = {
        "isalpha", "isdigit", "isalnum", "isspace", "isupper", "islower",
        "ispunct", "isprint", "isgraph", "iscntrl", "isxdigit", "isblank",
        "feof", "ferror"
    };
    const Sym *f;
    size_t i;

    while (n->kind == N_CAST)
        n = n->a;
    if (n->kind != N_CALL || n->a->kind != N_ADDR || n->a->a->kind != N_VAR)
        return NULL;
    f = n->a->a->sym;
    if (!f->foreign || !f->name)
        return NULL;
    for (i = 0; i < sizeof orders / sizeof orders[0]; i++)
        if (strcmp(f->name->s, orders[i]) == 0)
            return "is below 0, 0 or above 0: compare it with 0";
    for (i = 0; i < sizeof kinds / sizeof kinds[0]; i++)
        if (strcmp(f->name->s, kinds[i]) == 0)
            return "is 0 or any other number: compare it with 0";
    return NULL;
}

/* The types that threads wait for are in these modules. */
int is_lock_module(const char *path)
{
    return strcmp(path, "std::posix::threads::mutexes") == 0
        || strcmp(path, "std::posix::threads::rwlocks") == 0
        || strcmp(path, "std::posix::threads::semaphores") == 0;
}

/* The structures of these modules are RinkaC's own: only their functions
 * change the members, and none of them sets one up, so that one of zeros is
 * an empty one. */
int is_zeros_module(const char *path)
{
    return strcmp(path, "std::rinka::memory::arenas") == 0
        || strcmp(path, "std::rinka::text::builder") == 0
        || strcmp(path, "std::rinka::collections") == 0;
}

/* Does this function of std expect that a structure which begins as zeros is
 * set?  Those of RinkaC's own do, and those for locks but the ones that set
 * them. */
int takes_zeros(const Sym *f)
{
    static const char *const names[] = {
        "pthread_mutex_", "pthread_cond_", "pthread_rwlock_", "sem_"
    };
    size_t i, n;

    if (f->rinkas)
        return 1;
    if (!f->foreign || !f->name)
        return 0;
    for (i = 0; i < sizeof names / sizeof names[0]; i++) {
        n = strlen(names[i]);
        if (strncmp(f->name->s, names[i], n) == 0)
            return strcmp(f->name->s + n, "init") != 0;
    }
    return 0;
}

/* The variable whose block or file this call of std ends, or NULL. */
Sym *freed_by(const Node *call)
{
    static const char *const names[] = {
        "free", "fclose", "pclose", "closedir"
    };
    const Node *arg;
    const Sym *f;
    size_t i;

    if (call->a->kind != N_ADDR || call->a->a->kind != N_VAR || !call->b)
        return NULL;
    f = call->a->a->sym;
    if (!f->foreign || !f->name)
        return NULL;
    for (arg = call->b; arg->kind == N_CAST; arg = arg->a)
        ;
    if (arg->kind != N_VAR || arg->sym->bare)
        return NULL;
    for (i = 0; i < sizeof names / sizeof names[0]; i++)
        if (strcmp(f->name->s, names[i]) == 0)
            return arg->sym;
    return NULL;
}
