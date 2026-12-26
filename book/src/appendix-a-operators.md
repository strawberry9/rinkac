# Appendix A: The operators

The operators, from those that bind most tightly to those that bind least.
Operators in one row bind equally. "Left" means that `a - b - c` is
`(a - b) - c`; "right" means that `a = b = c` is `a = (b = c)`.

| Operators | What they are | Grouping |
|---|---|---|
| `a[i]`  `f(x)`  `s.m`  `p->m`  `x++`  `x--`  `(T){ ... }` | element, call, member, increment after, value of a type | left |
| `++x`  `--x`  `+x`  `-x`  `!x`  `~x`  `*p`  `&x`  `(T)x`  `sizeof`  `alignof` | the operators with one operand, and the cast | right |
| `*`  `/`  `%` | multiply, divide, remainder | left |
| `+`  `-` | add, subtract | left |
| `<<`  `>>` | shift | left |
| `<`  `<=`  `>`  `>=` | compare | left |
| `==`  `!=` | equal, not equal | left |
| `&` | and, bit by bit | left |
| `^` | exclusive or, bit by bit | left |
| `\|` | or, bit by bit | left |
| `&&` | and | left |
| `\|\|` | or | left |
| `c ? a : b` | one of two values | right |
| `=`  `+=`  `-=`  `*=`  `/=`  `%=`  `<<=`  `>>=`  `&=`  `^=`  `\|=` | assign | right |
| `,` | one after the other | left |

This is C's table. Some of its rows are in an order that has misled
programmers since the 1970s, and RinkaC asks for parentheses there, where a
C compiler says nothing:

| Written | Means | RinkaC |
|---|---|---|
| `x & 1 == 0` | `x & (1 == 0)` | an error: put the parentheses where they are meant |
| `a << 2 + 1` | `a << (2 + 1)` | an error, for the same reason |
| `a && b \|\| c && d` | `(a && b) \|\| (c && d)` | an error without the parentheses |
| `0 < x < 10` | `(0 < x) < 10`, which is always true | an error: write `0 < x && x < 10` |
| `x == 1 \|\| 2` | `(x == 1) \|\| 2`, which is always true | an error: write `x == 1 \|\| x == 2` |

**The order of evaluation.** In C, the order in which the operands of most
operators and the arguments of a call are computed is left to the compiler.
In RinkaC it is from left to right, always. `f() + g()` calls `f` first, and
`print(next(), next())` passes the first result first. `&&`, `||` and
`? :` compute their right side only if it is needed, as in C.

**When in doubt,** use parentheses. They cost nothing, and the next reader
does not have to know this table.
