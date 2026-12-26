# Threads

A computer of today has several processors, and a program that does one
thing after the other uses one of them. A **thread** is a path of execution
through a program. A program can have several threads that run at the same
time: all of them see the same global variables and the same heap, and each
has a stack of its own, so each has its own local variables.

Threads make programs faster, and they make them harder. This chapter shows
both.

## Starting threads and waiting for them

The threads of POSIX, the standard of Unix systems, are in the library.
`pthread_create(&thread, NULL, function, argument)` starts a thread that runs
the function with the argument. `pthread_join(thread, &result)` waits until
it ends, and gets what the function returned. Both the argument and the
result are a `void *`: a pointer to whatever the two sides have agreed on.

**Program 15.1** — `parallel.rkc`

```c
// Four threads add up the four quarters of an array.
import std;

enum { COUNT = 4000000, THREADS = 4 };

double values[COUNT];

typedef struct
{
    const double[] part;              // what this thread adds up
    double sum;                       // its result
} Job;

void *add_up(void *argument)
{
    Job *job = argument;

    for (size_t i = 0; i < len(job->part); i++)
        job->sum += job->part[i];
    return NULL;
}

int main(void)
{
    pthread_t threads[THREADS];
    Job jobs[THREADS];
    double total = 0;

    for (int i = 0; i < COUNT; i++)
        values[i] = (i % 100) / 4.0;
    for (int i = 0; i < THREADS; i++)
    {
        int from = i * (COUNT / THREADS);

        jobs[i] = (Job){ values[from..from + COUNT / THREADS], 0 };
        if (pthread_create(&threads[i], NULL, add_up, &jobs[i]) != 0)
            return 1;
    }
    for (int i = 0; i < THREADS; i++)
    {
        pthread_join(threads[i], NULL);
        printf("thread %v: %v\n", i, jobs[i].sum);
        total += jobs[i].sum;
    }
    printf("total: %v\n", total);
    return 0;
}
```

<!-- output: parallel -->
```
thread 0: 12375000.0
thread 1: 12375000.0
thread 2: 12375000.0
thread 3: 12375000.0
total: 49500000.0
```

This is the easy kind of parallel work, and the kind to aim for. Each
thread reads its own slice of the array and writes its own `Job`. Nothing is
written by two threads, so nothing can go wrong. `main` reads the results
only after `pthread_join` has said that their thread is done.

The functions of `pthread` return 0 for success and a number for the reason
otherwise; they do not use `errno`.

## What goes wrong: a race

Now let all threads write the same variable.

**Program 15.2** — `race.rkc`

```c
// Four threads count in one variable, without care and with it.
import std;

enum { TIMES = 100000, THREADS = 4 };

int careless, atomic, locked;
pthread_mutex_t lock;

void *count(void *unused)
{
    for (int i = 0; i < TIMES; i++)
    {
        careless++;
        atomic_fetch_add(&atomic, 1);
        pthread_mutex_lock(&lock);
        locked++;
        pthread_mutex_unlock(&lock);
    }
    return unused;
}

int main(void)
{
    pthread_t threads[THREADS];

    for (int i = 0; i < THREADS; i++)
        pthread_create(&threads[i], NULL, count, NULL);
    for (int i = 0; i < THREADS; i++)
        pthread_join(threads[i], NULL);
    printf("it should be %v\n", THREADS * TIMES);
    printf("careless: %v\n", careless < THREADS * TIMES ? "less than that" : "that, by luck");
    printf("atomic:   %v\n", atomic);
    printf("locked:   %v\n", locked);
    return 0;
}
```

<!-- output: race -->
```
it should be 400000
careless: less than that
atomic:   400000
locked:   400000
```

`careless++` looks like one step, and is three: read the variable, add one,
write it back. When two threads read the same value, both add one and both
write, one of the additions is lost. How many are lost differs from run to
run, which is why the program does not print the number. This is a **race**:
the result depends on which thread gets where first. Races are the worst
kind of mistake, since the program is right most of the time, and wrong on
the day of the demonstration.

The program shows the two cures.

## Atomic operations

An **atomic** operation happens in one step that no other thread can get
into. `atomic_fetch_add(&n, 1)` adds to a variable in that way, and returns
the value from before.

| Operation | Result |
|---|---|
| `atomic_load(p)`, `atomic_store(p, v)` | reads; writes |
| `atomic_exchange(p, v)` | writes, and returns the old value |
| `atomic_fetch_add(p, n)`, also `_sub`, `_and`, `_or`, `_xor` | changes, and returns the old value |
| `atomic_compare_exchange_strong(p, &expected, v)` | writes `v` if the value is the expected one, and says whether it did |

They work on ordinary variables: whole numbers, `bool`s and pointers.
Atomics are right for one counter or one flag. When two variables have to
change together, they are not enough.

## Mutexes

A **mutex** is a lock. `pthread_mutex_lock` takes it, and if another thread
has it, waits until that one calls `pthread_mutex_unlock`. So the code
between the two is run by one thread at a time, however long it is. In
RinkaC a mutex that is all zeros is ready for use, as `lock` above is.

A mutex protects data, not code: every place that touches the data has to
take the same lock. The bank below has one lock for all its accounts. A
transfer changes two accounts, and no thread may see the moment between,
when the money has left one and not yet reached the other.

**Program 15.3** — `bank.rkc`

```c
// Transfers between accounts from several threads: no money is lost or made.
import std;

enum { ACCOUNTS = 5, THREADS = 4, TRANSFERS = 50000 };

long balance[ACCOUNTS] = { 1000, 1000, 1000, 1000, 1000 };
pthread_mutex_t lock;
thread_local unsigned seed;
int refused;

// A sequence of numbers that each thread has for itself.
unsigned next(void)
{
    seed = seed * 1103515245 + 12345;
    return seed >> 16;
}

bool transfer(int from, int to, long amount)
{
    pthread_mutex_lock(&lock);
    defer pthread_mutex_unlock(&lock);
    if (balance[from] < amount)
        return false;
    balance[from] -= amount;
    balance[to] += amount;
    return true;
}

void *teller(void *number)
{
    seed = *(const unsigned *)number;
    for (int i = 0; i < TRANSFERS; i++)
    {
        int from = (int)(next() % ACCOUNTS), to = (int)(next() % ACCOUNTS);

        if (!transfer(from, to, next() % 300))
            atomic_fetch_add(&refused, 1);
    }
    return NULL;
}

int main(void)
{
    pthread_t threads[THREADS];
    unsigned numbers[THREADS];
    long total = 0;

    for (int i = 0; i < THREADS; i++)
    {
        numbers[i] = (unsigned)i + 1;
        pthread_create(&threads[i], NULL, teller, &numbers[i]);
    }
    for (int i = 0; i < THREADS; i++)
        pthread_join(threads[i], NULL);
    for (int i = 0; i < ACCOUNTS; i++)
        total += balance[i];
    printf("%v transfers; were some refused? %v\n", THREADS * TRANSFERS, refused > 0 ? "yes" : "no");
    printf("the bank still has %v\n", total);
    return 0;
}
```

<!-- output: bank -->
```
200000 transfers; were some refused? yes
the bank still has 5000
```

- `defer pthread_mutex_unlock(&lock);` right after the lock is the same
  idea as with files. The function has two ways out, and both release the
  lock. A lock that is never released stops every other thread for good.
- `thread_local unsigned seed;` is a global variable of which each thread
  has its own. The tellers do not share their sequence of numbers, so it
  needs no lock.
- Which transfers are refused depends on the order in which the threads
  run, so the program prints only what is the same in every run: the total.

> **Slip.** With two locks, two threads can each hold one and wait for the
> other, for ever. This is a **deadlock**. The cure is a rule: all threads
> take the locks in the same order.

## Waiting for something to happen

A thread sometimes has to wait until another one has done something: until
there is work in the queue. Looking again and again in a loop would use a
processor for nothing. A **condition variable** lets a thread sleep until it
is woken.

- `pthread_cond_wait(&condition, &lock)` releases the lock, sleeps, and has
  the lock again when it returns.
- `pthread_cond_signal(&condition)` wakes one thread that waits, and
  `pthread_cond_broadcast` wakes them all.

**Program 15.4** — `workers.rkc`

```c
// A queue of work: one thread fills it, three empty it.
import std;

enum { ROOM = 8, WORKERS = 3, JOBS = 20 };

int queue[ROOM], count, first;
bool closed;
pthread_mutex_t lock;
pthread_cond_t changed;
long sum_of_squares;

void put(int job)
{
    pthread_mutex_lock(&lock);
    defer pthread_mutex_unlock(&lock);
    while (count == ROOM)
        pthread_cond_wait(&changed, &lock);
    queue[(first + count++) % ROOM] = job;
    pthread_cond_broadcast(&changed);
}

// The next job; false when there will be no more.
bool get(int *job)
{
    pthread_mutex_lock(&lock);
    defer pthread_mutex_unlock(&lock);
    while (count == 0 && !closed)
        pthread_cond_wait(&changed, &lock);
    if (count == 0)
        return false;
    *job = queue[first];
    first = (first + 1) % ROOM;
    count--;
    pthread_cond_broadcast(&changed);
    return true;
}

void *worker(void *unused)
{
    int job = 0;

    while (get(&job))
        atomic_fetch_add(&sum_of_squares, (long)job * job);
    return unused;
}

int main(void)
{
    pthread_t threads[WORKERS];

    for (int i = 0; i < WORKERS; i++)
        pthread_create(&threads[i], NULL, worker, NULL);
    for (int job = 1; job <= JOBS; job++)
        put(job);
    pthread_mutex_lock(&lock);
    closed = true;
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&lock);
    for (int i = 0; i < WORKERS; i++)
        pthread_join(threads[i], NULL);
    printf("the squares of 1 to %v add up to %v\n", JOBS, sum_of_squares);
    return 0;
}
```

<!-- output: workers -->
```
the squares of 1 to 20 add up to 2870
```

The waiting stands in a `while`, not an `if`. When a thread wakes up,
another may have been faster and taken the job, so it has to look again.
The queue is the array of chapter 6 used as a ring: the index wraps around
at the end.

## Advice

- Share as little as possible. Data that one thread owns needs no lock.
- Where data is shared, decide which lock protects it, and write that down
  beside the data.
- Hold a lock for a short time, and do not call unknown code while holding
  it.
- A parallel program that is wrong is of no use, however fast. Make the
  program right with one thread first.

## Summary

- Threads run at the same time and share the global variables and the heap.
- `pthread_create` starts a thread, `pthread_join` waits for it.
- When two threads write the same data without care, the result is a race.
- Atomic operations are for single variables, a mutex for everything
  larger; `defer` releases it.
- `thread_local` gives each thread its own copy of a global variable.
- A condition variable lets a thread sleep until something has changed.

## Exercises

1. Change Program 15.1 to find the largest value and its index.
2. Run Program 15.2 several times with `printf("%v\n", careless);` added.
   What do you see? Does it change with `-O0`?
3. Write a program in which four threads count the prime numbers below a
   million, each taking a quarter of the range. Why do the threads not take
   equally long?
4. Give each account of Program 15.3 its own mutex. In which order does
   `transfer` have to take the two locks?
5. Change Program 15.4 so that the workers put their results into a second
   queue, from which `main` prints them.
6. Write a function `bool once(bool *done)` with
   `atomic_exchange`, which is `true` for exactly one of the threads that
   call it.
