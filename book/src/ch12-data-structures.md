# Data structures

An array has a size that is fixed when the program is written. Much of what
programs handle has no such size: the lines of a file, the customers in a
queue, the words of a language. This chapter builds structures that grow and
shrink while the program runs: lists, stacks, queues and trees. All of them
are made of two things, memory that is asked for when it is needed, and
pointers that connect the pieces.

## Memory on request

`malloc(n)` asks for a block of n bytes and returns its address, or `NULL`
if there is no memory left. The block belongs to the program until it is
handed back with `free`. It is not tied to any function: it outlives the one
that asked for it, which is exactly the point. The memory that these blocks
come from is called the **heap**.

**Program 12.1** — `heap.rkc`

```c
// An array whose size is known only when the program runs.
import std;

int main(void)
{
    size_t count = 0;
    double *marks;
    double total = 0;

    if (scanf("%zu", &count) != 1 || count == 0)
        return 1;
    marks = malloc(count * sizeof *marks);
    if (!marks)
    {
        fprintf(stderr, "no memory for %v marks\n", count);
        return 1;
    }
    defer free(marks);
    for (size_t i = 0; i < count; i++)
    {
        if (scanf("%lf", &marks[i]) != 1)
            return 1;
        total += marks[i];
    }
    printf("%v marks, %.2f on average, the last was %v\n", count, total / (double)count, marks[count - 1]);
    return 0;
}
```

<!-- file: heap.in -->
```
4
2.5 1.0 3.5 2.0
```

<!-- output: heap -->
```
4 marks, 2.25 on average, the last was 2.0
```

- `count * sizeof *marks` is the number of bytes for `count` elements of the
  type that `marks` points to. Writing `sizeof *marks`, and not
  `sizeof(double)`, keeps the line right if the type changes.
- `malloc` returns a `void *`, which becomes a `double *` by the assignment.
- The memory is not cleared. `calloc(count, size)` gives memory that is all
  zeros, and `realloc(block, size)` changes the size of a block.
- `defer free(marks);` gives the block back on every way out.

Most programs can do nothing sensible when memory runs out except stop. For
them RinkaC has `need(size)`: it returns a block of zeros, or ends the
program with a message, so its result needs no test. The rest of this
chapter uses it.

### What can go wrong

Memory by hand is the price of C's speed, and it has three classic mistakes:
a block that is never given back (a **leak**), a block that is used after it
was given back, and a block that is given back twice. RinkaC cannot rule them
out, as that would take the control away that the language is for. It
catches what it can see.

The compiler follows a pointer through its function. The loop below is the
most frequent mistake in freeing a list: it reads `p->next` from a block that
is already gone.

**Program 12.2** — `after.rkc`

```c
import std;

typedef struct Node Node;
struct Node
{
    int value;
    Node *next;
};

void release(Node *first)
{
    for (Node *p = first; p; p = p->next)
        free(p);
}

int main(void)
{
    release(NULL);
    return 0;
}
```

<!-- errors: after -->
```
after.rkc:12:34: error: 'p' is used after it was given to 'free'
    for (Node *p = first; p; p = p->next)
                                 ^
after.rkc:13:14: note: that happens here: take what is needed from 'p' before, or assign to it after
    free(p);
         ^
```

What the compiler cannot follow, the heap itself looks at while the program
runs. Here two pointers lead to one block, and both are freed:

**Program 12.3** — `twice.rkc`

```c
// One block, given back twice.
import std;

int main(void)
{
    int *numbers = need(10 * sizeof *numbers);
    int *same = numbers;

    numbers[0] = 1;
    free(numbers);
    free(same);
    return 0;
}
```

<!-- output: twice -->
```
free: the block is not one that malloc gave, or it is freed already
    called from twice.rkc:11
Aborted
```

> **Good practice.** Decide for every block who gives it back: the function
> that asked for it, or the structure that it is stored in. "The owner frees"
> is a rule that people can follow; "whoever uses it last" is not.

## Linked lists

A **linked list** is a chain of **nodes**. Each node holds a value and a
pointer to the next node, and the last one points to `NULL`. A pointer to the
first node is all that the program keeps.

    first → [3 | •] → [8 | •] → [15 | NULL]

Inserting a node does not move the others, as it would in an array. Two
pointers change, and that is all. In return, there is no way to reach the
hundredth node except through the ninety-nine before it.

**Program 12.4** — `list.rkc`

```c
// A list of numbers that is kept in order.
import std;

typedef struct Node Node;
struct Node
{
    int value;
    Node *next;
};

// Puts a value where it belongs.  `first` is the caller's pointer to the list.
void insert(Node **first, int value)
{
    Node *n = need(sizeof *n);
    Node **link = first;              // the pointer that will point to n

    while (*link && (*link)->value < value)
        link = &(*link)->next;
    n->value = value;
    n->next = *link;
    *link = n;
}

// Takes a value out.  False if it was not there.
bool take_out(Node **first, int value)
{
    Node **link = first;
    Node *n;

    while (*link && (*link)->value != value)
        link = &(*link)->next;
    n = *link;
    if (!n)
        return false;
    *link = n->next;
    free(n);
    return true;
}

void print(const Node *first)
{
    for (const Node *n = first; n; n = n->next)
        printf("%v -> ", n->value);
    printf("end\n");
}

void release(Node *first)
{
    while (first)
    {
        Node *next = first->next;     // read it before the node is gone

        free(first);
        first = next;
    }
}

int main(void)
{
    const int values[] = { 15, 3, 42, 8, 23 };
    Node *list = NULL;

    for (int i = 0; i < len(values); i++)
        insert(&list, values[i]);
    print(list);
    printf("took out 15: %v, took out 16: %v\n", take_out(&list, 15), take_out(&list, 16));
    print(list);
    release(list);
    return 0;
}
```

<!-- output: list -->
```
3 -> 8 -> 15 -> 23 -> 42 -> end
took out 15: true, took out 16: false
3 -> 8 -> 23 -> 42 -> end
```

The structure names itself: a `Node` has a pointer to a `Node`. That is why
the `typedef` stands before the structure, and why the structure has a tag.

`insert` and `take_out` both walk along the list with `link`, a pointer to a
pointer. It points to the place where the address of the current node is
stored: first to the caller's `list`, then to the `next` of one node after
the other. So the new node can be hooked in by `*link = n`, whether it comes
first, in the middle or last. Without this, each function would need a
special case for the first node.

## Stacks

A **stack** is a pile: what is put on last comes off first. It has two
operations, `push` and `pop`, and both work at the same end. As a linked
list, that end is the first node. Stacks are everywhere where something has
to be finished in the reverse order of beginning it, as with brackets:

**Program 12.5** — `brackets.rkc`

```c
// Do the brackets of a text fit together?
import std;

typedef struct Item Item;
struct Item
{
    char bracket;
    Item *below;
};

void push(Item **top, char bracket)
{
    Item *item = need(sizeof *item);

    item->bracket = bracket;
    item->below = *top;
    *top = item;
}

// The bracket on top, which is taken off; 0 if the stack is empty.
char pop(Item **top)
{
    Item *item = *top;
    char bracket;

    if (!item)
        return 0;
    bracket = item->bracket;
    *top = item->below;
    free(item);
    return bracket;
}

bool balanced(const char *text)
{
    Item *open = NULL;
    bool good = true;

    for (; *text && good; text++)
    {
        switch (*text)
        {
        case '(': push(&open, ')'); break;
        case '[': push(&open, ']'); break;
        case '{': push(&open, '}'); break;
        case ')': case ']': case '}':
            good = pop(&open) == *text;
            break;
        default:
            break;
        }
    }
    if (open)
        good = false;                 // something was never closed
    while (pop(&open)) {}
    return good;
}

int main(void)
{
    const char *const texts[] = { "a[i] = f(x, { 1, 2 });", "(a + b]", "((a)", "a)" };

    for (int i = 0; i < len(texts); i++)
        printf("%-24s %v\n", texts[i], balanced(texts[i]) ? "fits" : "does not fit");
    return 0;
}
```

<!-- output: brackets -->
```
a[i] = f(x, { 1, 2 });   fits
(a + b]                  does not fit
((a)                     does not fit
a)                       does not fit
```

For each opening bracket, the stack remembers the closing one that has to
come. A closing bracket has to be the one on top.

## Queues

A **queue** is a line of people: who comes first is served first. Nodes are
added at one end and taken away at the other, so a queue keeps two pointers.

**Program 12.6** — `queue.rkc`

```c
// A queue of print jobs.
import std;

typedef struct Job Job;
struct Job
{
    const char *name;
    int pages;
    Job *next;
};

typedef struct
{
    Job *first, *last;
} Queue;

void add(Queue *q, const char *name, int pages)
{
    Job *job = need(sizeof *job);

    job->name = name;
    job->pages = pages;
    if (q->last)
        q->last->next = job;
    else
        q->first = job;
    q->last = job;
}

// Takes the first job off the queue; the caller frees it.  NULL if there is none.
Job *next_job(Queue *q)
{
    Job *job = q->first;

    if (job)
    {
        q->first = job->next;
        if (!q->first)
            q->last = NULL;
    }
    return job;
}

int main(void)
{
    Queue q = { NULL, NULL };
    Job *job;
    int minute = 0;

    add(&q, "letter", 2);
    add(&q, "thesis", 120);
    add(&q, "ticket", 1);
    while ((job = next_job(&q)) != NULL)
    {
        minute += (job->pages + 29) / 30;    // thirty pages a minute
        printf("%-8s %3d pages, ready after %v min\n", job->name, job->pages, minute);
        if (job->pages > 100)
            add(&q, "invoice", 3);    // comes in while the long one prints
        free(job);
    }
    return 0;
}
```

<!-- output: queue -->
```
letter     2 pages, ready after 1 min
thesis   120 pages, ready after 5 min
ticket     1 pages, ready after 6 min
invoice    3 pages, ready after 7 min
```

## Trees

A list has one way on from each node. A **binary tree** has two: each node
has a left and a right child, and each child is the root of a smaller tree.
In a **binary search tree**, everything in the left subtree of a node is
smaller than the node's value and everything in the right one is larger. So
finding a value means going left or right at each node, and a tree with a
million values that is well balanced is only twenty levels deep.

A tree is recursive by its nature, and so are the functions for it.

**Program 12.7** — `tree.rkc`

```c
// A binary search tree: sorting and searching in one structure.
import std;

typedef struct Tree Tree;
struct Tree
{
    int value;
    Tree *left, *right;
};

// Adds a value to the tree, and returns the tree.  A value is kept once.
Tree *insert(Tree *t, int value)
{
    if (!t)
    {
        t = need(sizeof *t);
        t->value = value;
    }
    else if (value < t->value)
        t->left = insert(t->left, value);
    else if (value > t->value)
        t->right = insert(t->right, value);
    return t;
}

bool contains(const Tree *t, int value)
{
    while (t && t->value != value)
        t = value < t->value ? t->left : t->right;
    return t != NULL;
}

// Left subtree, the node, right subtree: that is ascending order.
void print(const Tree *t)
{
    if (!t)
        return;
    print(t->left);
    printf("%v ", t->value);
    print(t->right);
}

int depth(const Tree *t)
{
    int left, right;

    if (!t)
        return 0;
    left = depth(t->left);
    right = depth(t->right);
    return 1 + (left > right ? left : right);
}

void release(Tree *t)
{
    if (!t)
        return;
    release(t->left);
    release(t->right);
    free(t);
}

int main(void)
{
    const int values[] = { 50, 30, 70, 20, 40, 60, 80, 30, 65 };
    Tree *tree = NULL;

    for (int i = 0; i < len(values); i++)
        tree = insert(tree, values[i]);
    print(tree);
    printf("\n%v levels; 65 is %v, 66 is %v\n", depth(tree), contains(tree, 65) ? "there" : "missing",
           contains(tree, 66) ? "there" : "missing");
    release(tree);
    return 0;
}
```

<!-- output: tree -->
```
20 30 40 50 60 65 70 80 
4 levels; 65 is there, 66 is missing
```

`need` returns zeros, so the two children of a new node are `NULL` already.
`release` frees the children before the node, since afterwards it could not
find them any more.

If the values arrive in ascending order, every node gets only a right child
and the tree is a list in disguise. Trees that keep themselves balanced
exist, and are the next subject in any book on algorithms.

## What the library has ready

Lists, stacks and trees are worth building once, to understand them. For
daily work, two things from `std::rinka` cover most needs:

- `grow(list, n, size)` makes room for one more element in an array on the
  heap. The array starts as `NULL` and doubles its room as it fills.
- A `Map` keeps a value for each text: a dictionary. `map_add` returns the
  place of the value for a key, and makes a new one, of zeros, if the key is
  not there yet.

**Program 12.8** — `counts.rkc`

```c
// How often does each word occur?  A map, and an array that grows.
import std;

int by_count(const void *a, const void *b)
{
    const MapItem *x = *(MapItem *const *)a, *y = *(MapItem *const *)b;

    int more = *(const int *)y->value - *(const int *)x->value;

    return more ? more : slice_compare(x->key, y->key);
}

int main(void)
{
    Text input = { NULL };
    Map counts = { 0 };
    MapItem **order = NULL;
    size_t n = 0;
    const char[] rest, word;

    if (!read_all(stdin, &input))
        return 1;
    rest = text_slice(&input);
    while (next_word(&rest, &word))
    {
        int *count = map_add(&counts, word, sizeof *count);

        ++*count;
    }
    for (MapItem *i = map_first(&counts); i; i = map_next(i))
    {
        order = grow(order, n, sizeof order[0]);
        order[n++] = i;
    }
    qsort(order, n, sizeof order[0], by_count);
    for (size_t i = 0; i < n && i < 4; i++)
        printf("%v %v\n", *(const int *)order[i]->value, order[i]->key);
    printf("%v different words\n", counts.count);
    free(order);
    map_free(&counts);
    text_free(&input);
    return 0;
}
```

<!-- file: counts.in -->
```
the quick brown fox jumps over the lazy dog
and the dog does not mind the fox at all
the fox minds the dog a little
```

<!-- output: counts -->
```
6 the
3 dog
3 fox
1 a
17 different words
```

## Summary

- `malloc` gives memory that lasts until `free`; `need` does the same and
  never returns `NULL`.
- Every block has one owner who frees it, once, and nobody uses it after.
- A linked list is nodes joined by pointers. Inserting and removing change
  pointers, and move nothing.
- A stack gives back the newest first, a queue the oldest.
- A binary search tree keeps its values in order, and finds one in as many
  steps as it is deep.
- `grow` and `Map` are the ready-made tools for lists and dictionaries.

## Exercises

1. Write a function that returns the number of nodes of a list, with a loop
   and with recursion.
2. Write a function that turns a list around by changing its pointers, with
   no new nodes.
3. Write a function that joins two sorted lists into one sorted list.
4. Use a stack to print the lines of the input in reverse order.
5. Write a program that evaluates expressions in postfix form, such as
   `3 4 + 2 *`, with a stack of numbers.
6. Change Program 12.7 to hold words in place of numbers, and use it to
   print the different words of the input in alphabetical order.
7. Write a function that prints a tree level by level. (Use a queue of
   pointers to nodes.)
8. Write a function that removes a value from a binary search tree. The
   hard case is a node with two children.
9. In Program 12.8, why are the map's items put into an array before they
   are sorted?
