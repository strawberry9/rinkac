/* blocks.c - blocks of malloc that are one element too short
 *
 * After p = malloc(n), p[n] is not in the block; and after
 * p = malloc(strlen(s)), strcpy(p, s) has no room for the 0 that ends the
 * text.  Both are looked for in the statements that follow in the same list,
 * for as long as those assign neither to p nor to a variable that the size
 * reads.  Only local variables count whose address nobody has, so no call
 * can change them. */
#include <string.h>
#include "cc.h"

#define MAX_LOOKED_AT 100     /* statements after the malloc */
#define MAX_TEXTS 4

typedef struct Block {
    Sym *p;
    const Node *count;        /* how many elements it has, */
    long more;                /* and so many more; count is NULL without */
    const Node *lengths[MAX_TEXTS];   /* or: the texts whose lengths they are */
    int nlengths;
    const Node *texts[MAX_TEXTS];     /* those that were copied to it */
    int ntexts;
    long letters;             /* characters of literals that were */
} Block;

static int is_own(const Sym *s)
{
    return s->kind == S_VAR && s->is_local && s->name && s->flow >= 0
        && is_scalar(s->type) && !(s->type->quals & Q_VOLATILE);
}

static int is_word(const Type *t)
{
    return (is_integer(t) && t->kind != T_BOOL) || t->kind == T_PTR;
}

/* Without conversions that keep all bits. */
static const Node *bare(const Node *n)
{
    while (n->kind == N_CAST && is_word(n->type) && is_word(n->a->type)
           && type_size(n->type) >= type_size(n->a->type))
        n = n->a;
    return n;
}

/* The function of std that n calls, or NULL. */
static const char *called(const Node *n)
{
    const Sym *f;

    if (n->kind != N_CALL || n->a->kind != N_ADDR || n->a->a->kind != N_VAR)
        return NULL;
    f = n->a->a->sym;
    return f->foreign && f->name ? f->name->s : NULL;
}

/* Is n made of numbers and of variables that only assignments change? */
static int is_fixed(const Node *n)
{
    if (!n)
        return 1;
    switch (n->kind) {
    case N_NUM:
        return 1;
    case N_VAR:
        return is_own(n->sym);
    case N_CAST: case N_ADD: case N_SUB: case N_MUL: case N_DIV: case N_MOD:
    case N_SHL: case N_SHR: case N_AND: case N_OR: case N_XOR:
        return is_fixed(n->a) && is_fixed(n->b);
    }
    return 0;
}

static int reads(const Node *n, const Sym *s)
{
    return n && (n->kind == N_VAR ? n->sym == s
                 : reads(n->a, s) || reads(n->b, s));
}

/* Take the constant that is added to n away from it. */
static const Node *without_constant(const Node *n, long *more)
{
    *more = 0;
    for (n = bare(n); n->kind == N_ADD || n->kind == N_SUB; n = bare(n->a)) {
        if (n->b->kind != N_NUM || n->b->num > 1000000000
            || n->b->num < -1000000000)
            break;
        *more += n->kind == N_ADD ? n->b->num : -n->b->num;
    }
    return n;
}

/* n is so many bytes: how many elements of `size` bytes are they? */
static const Node *elements(const Node *n, long size)
{
    n = bare(n);
    if (n->kind != N_MUL)
        return size == 1 ? n : NULL;
    if (bare(n->b)->kind == N_NUM && bare(n->b)->num == size)
        return n->a;
    if (bare(n->a)->kind == N_NUM && bare(n->a)->num == size)
        return n->b;
    return size == 1 ? n : NULL;
}

/* A sum of the lengths of texts and of a constant. */
static int find_lengths(const Node *n, Block *b)
{
    const Node *text;
    const char *f;

    n = bare(n);
    if (n->kind == N_ADD)
        return find_lengths(n->a, b) && find_lengths(n->b, b);
    if (n->kind == N_NUM) {
        b->more += n->num;
        return n->num >= 0 && n->num < 1000000000;
    }
    f = called(n);
    if (!f || strcmp(f, "strlen") != 0 || b->nlengths == MAX_TEXTS)
        return 0;
    text = bare(n->b);
    if (!has_no_effect(text) || reads(text, b->p))
        return 0;
    b->lengths[b->nlengths++] = text;
    return 1;
}

/* Is the statement p = malloc(...), with a size that can be followed? */
static int gets_block(const Node *n, Block *b)
{
    const Node *call, *size;
    const char *f;
    long bytes;

    if (n->kind != N_EXPR || !n->a || n->a->kind != N_ASSIGN
        || n->a->a->kind != N_VAR || n->a->a->type->kind != T_PTR
        || !is_own(n->a->a->sym) || !is_complete(n->a->a->type->base)
        || n->a->a->type->base->kind == T_FUNC)
        return 0;
    memset(b, 0, sizeof *b);
    b->p = n->a->a->sym;
    bytes = type_size(b->p->type->base);
    call = n->a->b;
    while (call->kind == N_CAST)
        call = call->a;
    f = called(call);
    if (!f || bytes <= 0)
        return 0;
    if (strcmp(f, "malloc") == 0) {
        size = elements(call->b, bytes);
    } else if (strcmp(f, "realloc") == 0) {
        size = elements(call->b->next, bytes);
    } else if (strcmp(f, "calloc") == 0) {
        size = bare(call->b);
        if (size->kind == N_NUM && size->num == bytes)
            size = call->b->next;
        else if (bare(call->b->next)->kind != N_NUM
                 || bare(call->b->next)->num != bytes)
            return 0;
    } else {
        return 0;
    }
    if (!size)
        return 0;
    if (bytes == 1 && strcmp(f, "malloc") == 0 && find_lengths(size, b)
        && b->nlengths > 0)
        return 1;
    b->nlengths = 0;
    b->count = without_constant(size, &b->more);
    return b->count->kind != N_NUM && is_fixed(b->count)
        && !reads(b->count, b->p);
}

/* Can the statements or the expression n change what the block is about, or
 * be reached from elsewhere? */
static int changes(const Node *n, const Block *b)
{
    int k;

    for (; n; n = n->next) {
        if (n->kind == N_LABEL || n->kind == N_ASM || n->kind == N_SWITCH)
            return 1;
        if (n->kind == N_VAR)
            continue;
        if (n->kind == N_ASSIGN && n->a->kind == N_VAR) {
            if (n->a->sym == b->p || reads(b->count, n->a->sym))
                return 1;
            for (k = 0; k < b->nlengths; k++)
                if (reads(b->lengths[k], n->a->sym))
                    return 1;
        }
        if (changes(n->a, b) || changes(n->b, b) || changes(n->c, b))
            return 1;
    }
    return 0;
}

/* n is a place whose address is taken: the element it is in, or NULL. */
static const Node *element_of(const Node *n)
{
    while (n->kind == N_MEMBER)
        n = n->a;
    return n->kind == N_DEREF ? n : NULL;
}

/* Report n if it is p[count] or comes after it.  In p[count].list[0], where
 * the address of the list is taken first, that is a part of n. */
static void check_access(const Node *n, const Block *b)
{
    const Node *at;
    long more, size;

    size = type_size(b->p->type->base);
    for (; n; n = at->kind == N_ADDR ? element_of(at->a) : NULL) {
        if (n->a->kind == N_ADD
            && bare(n->a->a)->kind == N_VAR && bare(n->a->a)->sym == b->p
            && n->a->a->type->kind == T_PTR
            && type_size(n->a->a->type->base) == size
            && (at = elements(n->a->b, size)) != NULL) {
            at = without_constant(at, &more);
            if (more >= b->more && same_thing(at, b->count))
                error_at(n->tok, "this element comes after the end of the "
                         "block that '%s' points to: its first is number 0",
                         b->p->name->s);
            return;
        }
        at = without_constant(n->a, &more);
        if (more < 0)
            return;
    }
}

/* Look for elements after the end that are read or written.  Their address,
 * as in &p[count] and &p[count].member, is that of the end. */
static void check_elements(const Node *n, const Block *b)
{
    const Node *element;

    for (; n; n = n->next) {
        if (n->kind == N_VAR)
            continue;
        if (n->kind == N_ADDR && (element = element_of(n->a)) != NULL) {
            check_elements(element->a, b);
            continue;
        }
        if (n->kind == N_DEREF)
            check_access(n, b);
        check_elements(n->a, b);
        check_elements(n->b, b);
        check_elements(n->c, b);
    }
}

/* Note what strcpy or strcat adds to the block, and report it if that is
 * all the block has room for.  Returns 0 for any other expression. */
static int adds_text(const Node *n, Block *b)
{
    const Node *to, *text;
    const char *f;
    int i, k, used[MAX_TEXTS];

    while (n && n->kind == N_CAST)
        n = n->a;
    f = n ? called(n) : NULL;
    if (!f || (strcmp(f, "strcpy") != 0 && strcmp(f, "strcat") != 0))
        return 0;
    to = bare(n->b);
    text = bare(n->b->next);
    if (to->kind != N_VAR || to->sym != b->p || !has_no_effect(text)
        || (strcmp(f, "strcpy") == 0) != (b->ntexts == 0 && !b->letters))
        return 0;
    if (text->kind == N_ADDR && text->a->kind == N_VAR
        && text->a->sym->is_string) {
        b->letters += (long)strlen(text->a->sym->data->p);
    } else {
        if (b->ntexts == MAX_TEXTS)
            return 0;
        b->texts[b->ntexts++] = text;
    }
    memset(used, 0, sizeof used);
    for (i = 0; i < b->nlengths; i++) {
        for (k = 0; k < b->ntexts; k++)
            if (!used[k] && same_thing(b->lengths[i], b->texts[k]))
                break;
        if (k == b->ntexts)
            return 1;                 /* room that something else has */
        used[k] = 1;
    }
    if (b->more <= b->letters) {
        error_at(n->tok, "the block that '%s' points to has no room for the "
                 "0 that ends this text: 'strlen' does not count it",
                 b->p->name->s);
        return 0;
    }
    return 1;
}

static int is_null_test(const Node *n, const Block *b, int *positive)
{
    const Node *a;

    n = bare(n);
    *positive = 1;
    for (; n->kind == N_NOT; n = bare(n->a))
        *positive = !*positive;
    if ((n->kind == N_EQ || n->kind == N_NE)
        && bare(n->b)->kind == N_NUM) {
        if (n->kind == N_EQ)
            *positive = !*positive;
        a = bare(n->a);
    } else {
        a = n;
    }
    return a->kind == N_VAR && a->sym == b->p;
}

/* Follow the texts that are copied to the block, one after the other. */
static void check_texts(const Node *n, Block *b)
{
    int positive;

    for (; n; n = n->next) {
        if (n->kind == N_IF && is_null_test(n->a, b, &positive)) {
            if (positive) {
                check_texts(n->b, b);
                return;
            }
            if (n->c || changes(n->b, b))
                return;
        } else if (n->kind == N_BLOCK) {
            check_texts(n->a, b);
            return;
        } else if ((n->kind != N_EXPR && n->kind != N_RETURN)
                   || !adds_text(n->a, b)) {
            return;
        }
    }
}

void check_blocks(const Node *n)
{
    Block b;
    const Node *after;
    int k;

    for (; n; n = n->next)
        switch (n->kind) {
        case N_BLOCK:
            check_blocks(n->a);
            break;
        case N_IF:
            check_blocks(n->b);
            check_blocks(n->c);
            break;
        case N_SWITCH:
            check_blocks(n->b);
            break;
        case N_LOOP:
            check_blocks(n->c);
            break;
        case N_EXPR:
            if (!gets_block(n, &b))
                break;
            if (b.nlengths > 0) {
                check_texts(n->next, &b);
                break;
            }
            for (after = n->next, k = 0; after && k < MAX_LOOKED_AT;
                 after = after->next, k++) {
                Node one;

                one = *after;         /* it alone, without those after it */
                one.next = NULL;
                if (changes(&one, &b))
                    break;
                check_elements(&one, &b);
            }
            break;
        }
}
