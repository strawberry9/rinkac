/* as.c - x86-64 assembler, AT&T syntax, writing ELF64 relocatable objects.
 *
 * It covers what gen.c emits and what the library's .s files need, plus the
 * obvious neighbors of those instructions.  Encodings are the ones GNU as
 * chooses, so that the two can be compared byte for byte.
 *
 * Instructions are encoded in one pass.  Only branches to labels of the
 * same section (short or long) and alignment have sizes that are not known
 * at once; these are "items", which take no room in the section's raw
 * bytes until layout() has settled their sizes. */
#include <stdlib.h>
#include <string.h>
#include "cc.h"
#include "elf.h"

typedef struct Section Section;

struct AsmSym {
    Name *name;
    Section *sec;             /* NULL if undefined */
    long pos;                 /* raw position */
    int items;                /* items of the section before it */
    int defined, is_abs;
    int is_tls;               /* used by its offset from %fs:0 */
    int global, weak, hidden, type;
    long common, common_align;
    long value;               /* after layout */
    struct AsmSym *size_end;  /* .size name, end - name + size */
    long size;
    int index;                /* in the symbol table */
    struct AsmSym *next;
};
typedef struct AsmSym AsmSym;

typedef struct Expr {
    AsmSym *sym, *minus;      /* sym - minus + num */
    long num;
    int gotpcrel, tpoff, dtpoff;
} Expr;

typedef struct Entry {
    long pos;                 /* raw position it is inserted at */
    int cc;                   /* condition, JMP or ALIGN */
    AsmSym *target;
    long num;                 /* offset from target, or the alignment */
    int size;
    int reloc;                /* cannot be resolved here */
} Entry;
enum { JMP = 16, ALIGN = 17 };

typedef struct Fix {
    long pos;
    int items;
    int type;                 /* R_X86_64_* */
    Expr e;
} Fix;

struct Section {
    Name *name;
    int type;
    long flags;
    long align;
    Buf data;
    long pos;                 /* raw size; data.len except in .bss */
    Entry *item;
    int nitems, item_cap;
    long *before;             /* total size of the items before each */
    Fix *fix;
    int nfixes, fix_cap;
    int index;
    Buf rela;
    long final_size;
    int run;                  /* the assembly that it is of */
    Section *next;
};

enum {
    R_NONE_, R_B, R_BH, R_W, R_L, R_Q, R_X, R_ST, R_RIP, R_SEG, R_CR, R_DR
};
enum { O_REG = 1, O_IMM, O_MEM };

typedef struct Operand {
    int kind;
    int star;                 /* written with '*' */
    int cls, reg;             /* O_REG */
    Expr e;                   /* O_IMM, O_MEM */
    int base, index, scale;   /* registers or -1 */
    int rip;
    int seg;                  /* prefix for %fs: and %gs:, or 0 */
} Operand;

enum {
    OP_ALU, OP_MOV, OP_MOVABS, OP_LEA, OP_TEST, OP_UNARY, OP_SHIFT,
    OP_SHIFT2, OP_IMUL, OP_PUSH, OP_POP, OP_CALL, OP_JMP, OP_JCC, OP_SETCC,
    OP_RM, OP_EXTEND, OP_BT, OP_XCHG, OP_PLAIN, OP_SSE, OP_SSEMOV, OP_SSEIMM,
    OP_CMPSSE, OP_TOSSE, OP_FROMSSE, OP_MOVD, OP_MOVMSK, OP_FMEM, OP_FREG,
    OP_FARITH, OP_FARITHP, OP_FSTSW, OP_PREFIX,
    OP_XADD,                  /* also cmpxchg */
    OP_BSWAP, OP_IN, OP_OUT, OP_INT, OP_ONE, OP_PSHIFT, OP_EXTRACT, OP_INSERT
};

struct AsmOp {
    int kind;
    int size;                 /* operand size, 0 to infer it */
    int code;                 /* opcode, high bytes first */
    int ext;                  /* /digit, condition or a second opcode */
    int prefix;               /* 0x66, 0xf2, 0xf3 or 0 */
};
typedef struct AsmOp AsmOp;

static Section *sections, **sections_end, *cur;
static int nsections, run;    /* how many, and in which assembly */
static AsmSym *syms, **syms_end;
static Token here;            /* file and line for messages */
static const char *p;         /* the rest of the current line */
static long numbered[10];     /* how often each label 0: to 9: was seen */
static int initialized;
static int repeat;            /* a rep or lock prefix that is due */

static void bad(const char *what)
{
    fatal_at(&here, "%s near '%.40s'", what, p);
}

/* ---- instruction names ---- */

static void op(const char *name, int kind, int size, int code, int ext,
               int prefix)
{
    AsmOp *o;

    o = xalloc(sizeof *o);
    o->kind = kind;
    o->size = size;
    o->code = code;
    o->ext = ext;
    o->prefix = prefix;
    intern_str(name)->op = o;
}

/* name, nameb, namew, namel, nameq */
static void op_sizes(const char *name, int kind, int code, int ext,
                     int bytes)
{
    char s[16];
    int i;

    op(name, kind, 0, code, ext, 0);
    for (i = bytes ? 0 : 1; i < 4; i++) {
        sprintf(s, "%s%c", name, "bwlq"[i]);
        op(s, kind, 1 << i, code, ext, 0);
    }
}

static const char *const conditions[] = {
    "o", "no", "b", "ae", "e", "ne", "be", "a", "s", "ns", "p", "np", "l",
    "ge", "le", "g"
};
static const struct { const char *name; int cc; } synonyms[] = {
    {"c", 2}, {"nae", 2}, {"nc", 3}, {"nb", 3}, {"z", 4}, {"nz", 5},
    {"na", 6}, {"nbe", 7}, {"pe", 10}, {"po", 11}, {"nge", 12}, {"nl", 13},
    {"ng", 14}, {"nle", 15}
};

static void condition_ops(const char *cc, int n)
{
    char s[16];

    sprintf(s, "j%s", cc);
    op(s, OP_JCC, 8, 0, n, 0);
    sprintf(s, "set%s", cc);
    op(s, OP_SETCC, 1, 0x0f90 + n, 0, 0);
    sprintf(s, "cmov%s", cc);
    op_sizes(s, OP_RM, 0x0f40 + n, 0, 0);
}

/* An opcode after its escape byte 0f; it may have two bytes itself. */
static int two_bytes(int code)
{
    return code > 255 ? 0x0f0000 + code : 0x0f00 + code;
}

static void init(void)
{
    static const char *const alu[] = {
        "add", "or", "adc", "sbb", "and", "sub", "xor", "cmp"
    };
    static const struct { const char *name; int code; } plain[] = {
        {"cltq", 0x4898}, {"cqto", 0x4899}, {"cltd", 0x99}, {"cwtl", 0x98},
        {"ret", 0xc3}, {"leave", 0xc9}, {"nop", 0x90}, {"hlt", 0xf4},
        {"cmc", 0xf5}, {"clc", 0xf8}, {"stc", 0xf9}, {"cld", 0xfc},
        {"std", 0xfd}, {"syscall", 0x0f05}, {"ud2", 0x0f0b}, {"int3", 0xcc},
        {"pause", 0xf390}, {"cpuid", 0x0fa2}, {"rdtsc", 0x0f31},
        {"movsb", 0xa4}, {"movsw", 0x66a5}, {"movsl", 0xa5},
        {"movsq", 0x48a5}, {"stosb", 0xaa}, {"stosw", 0x66ab},
        {"stosl", 0xab}, {"stosq", 0x48ab}, {"lodsb", 0xac},
        {"lodsq", 0x48ad}, {"scasb", 0xae}, {"cmpsb", 0xa6},
        {"fchs", 0xd9e0}, {"fabs", 0xd9e1}, {"ftst", 0xd9e4},
        {"fxam", 0xd9e5}, {"fld1", 0xd9e8}, {"fldl2t", 0xd9e9},
        {"fldl2e", 0xd9ea}, {"fldpi", 0xd9eb}, {"fldlg2", 0xd9ec},
        {"fldln2", 0xd9ed}, {"fldz", 0xd9ee}, {"f2xm1", 0xd9f0},
        {"fyl2x", 0xd9f1}, {"fptan", 0xd9f2}, {"fpatan", 0xd9f3},
        {"fxtract", 0xd9f4}, {"fprem1", 0xd9f5}, {"fdecstp", 0xd9f6},
        {"fincstp", 0xd9f7}, {"fprem", 0xd9f8}, {"fyl2xp1", 0xd9f9},
        {"fsqrt", 0xd9fa}, {"fsincos", 0xd9fb}, {"frndint", 0xd9fc},
        {"fscale", 0xd9fd}, {"fsin", 0xd9fe}, {"fcos", 0xd9ff},
        {"fninit", 0xdbe3}, {"fnclex", 0xdbe2}, {"fwait", 0x9b},
        {"mfence", 0x0faef0}, {"lfence", 0x0faee8}, {"sfence", 0x0faef8},
        {"rdtscp", 0x0f01f9}, {"cli", 0xfa}, {"sti", 0xfb},
        {"pushfq", 0x9c}, {"popfq", 0x9d}, {"pushf", 0x9c}, {"popf", 0x9d},
        {"iretq", 0x48cf}, {"iret", 0xcf}, {"sysretq", 0x480f07},
        {"lretq", 0x48cb}, {"swapgs", 0x0f01f8}, {"rdmsr", 0x0f32},
        {"wrmsr", 0x0f30}, {"rdpmc", 0x0f33}, {"clts", 0x0f06},
        {"wbinvd", 0x0f09}, {"invd", 0x0f08}, {"xgetbv", 0x0f01d0},
        {"xsetbv", 0x0f01d1}, {"monitor", 0x0f01c8},
        {"mwait", 0x0f01c9}, {"sahf", 0x9e}, {"lahf", 0x9f},
        {"insb", 0x6c}, {"insw", 0x666d}, {"insl", 0x6d}, {"outsb", 0x6e},
        {"outsw", 0x666f}, {"outsl", 0x6f}, {"lodsl", 0xad},
        {"lodsw", 0x66ad}, {"scasw", 0x66af}, {"scasl", 0xaf},
        {"scasq", 0x48af}, {"cmpsw", 0x66a7}, {"cmpsq", 0x48a7}
    };
    /* one operand; prefix 1: always with REX.W */
    static const struct { const char *name; int code, ext, prefix; } one[] = {
        {"lgdt", 0x0f01, 2, 0}, {"lidt", 0x0f01, 3, 0},
        {"sgdt", 0x0f01, 0, 0}, {"sidt", 0x0f01, 1, 0},
        {"invlpg", 0x0f01, 7, 0}, {"lldt", 0x0f00, 2, 0},
        {"ltr", 0x0f00, 3, 0}, {"fxsave", 0x0fae, 0, 0},
        {"fxrstor", 0x0fae, 1, 0}, {"fxsave64", 0x0fae, 0, 1},
        {"fxrstor64", 0x0fae, 1, 1}, {"xsave", 0x0fae, 4, 0},
        {"xrstor", 0x0fae, 5, 0}, {"clflush", 0x0fae, 7, 0},
        {"prefetchnta", 0x0f18, 0, 0}, {"prefetcht0", 0x0f18, 1, 0},
        {"prefetcht1", 0x0f18, 2, 0}, {"prefetcht2", 0x0f18, 3, 0},
        {"cmpxchg8b", 0x0fc7, 1, 0}, {"cmpxchg16b", 0x0fc7, 1, 1},
        {"rdrand", 0x0fc7, 6, 0}, {"rdseed", 0x0fc7, 7, 0}
    };
    static const struct { const char *name; int code, ext; } fmem[] = {
        {"flds", 0xd9, 0}, {"fldl", 0xdd, 0}, {"fldt", 0xdb, 5},
        {"fsts", 0xd9, 2}, {"fstl", 0xdd, 2}, {"fstps", 0xd9, 3},
        {"fstpl", 0xdd, 3}, {"fstpt", 0xdb, 7}, {"filds", 0xdf, 0},
        {"fildl", 0xdb, 0}, {"fildq", 0xdf, 5}, {"fildll", 0xdf, 5},
        {"fists", 0xdf, 2}, {"fistl", 0xdb, 2}, {"fistps", 0xdf, 3},
        {"fistpl", 0xdb, 3}, {"fistpq", 0xdf, 7}, {"fistpll", 0xdf, 7},
        {"fldcw", 0xd9, 5}, {"fnstcw", 0xd9, 7}, {"fldenv", 0xd9, 4},
        {"fnstenv", 0xd9, 6}, {"ldmxcsr", 0x0fae, 2}, {"stmxcsr", 0x0fae, 3}
    };
    static const struct { const char *name; int code; } freg[] = {
        {"fld", 0xd9c0}, {"fxch", 0xd9c8}, {"fst", 0xddd0},
        {"fstp", 0xddd8}, {"ffree", 0xddc0}, {"fucom", 0xdde0},
        {"fucomp", 0xdde8}, {"fucomi", 0xdbe8}, {"fucomip", 0xdfe8},
        {"fcomi", 0xdbf0}, {"fcomip", 0xdff0}
    };
    /* the last two pairs are swapped with respect to Intel's names in the
     * forms with st(0) as the source, as is the custom in this syntax */
    static const char *const farith[] = {
        "fadd", "fmul", "fcom", "fcomp", "fsub", "fsubr", "fdiv", "fdivr"
    };
    static const struct { const char *name; int code; } arith[] = {
        {"sqrt", 0x51}, {"add", 0x58}, {"mul", 0x59}, {"sub", 0x5c},
        {"min", 0x5d}, {"div", 0x5e}, {"max", 0x5f}
    };
    static const struct { const char *name; int code; } logic[] = {
        {"and", 0x54}, {"andn", 0x55}, {"or", 0x56}, {"xor", 0x57},
        {"unpckl", 0x14}, {"unpckh", 0x15}
    };
    static const char *const kinds[] = {"ss", "sd", "ps", "pd"};
    static const int prefixes[] = {0xf3, 0xf2, 0, 0x66};
    static const char *const compares[] = {
        "eq", "lt", "le", "unord", "neq", "nlt", "nle", "ord"
    };
    static const struct { const char *name; int prefix, code; } sse[] = {
        {"ucomiss", 0, 0x2e}, {"ucomisd", 0x66, 0x2e}, {"comiss", 0, 0x2f},
        {"comisd", 0x66, 0x2f}, {"cvtss2sd", 0xf3, 0x5a},
        {"cvtsd2ss", 0xf2, 0x5a}, {"cvtps2pd", 0, 0x5a},
        {"cvtpd2ps", 0x66, 0x5a}, {"cvtdq2ps", 0, 0x5b},
        {"cvttps2dq", 0xf3, 0x5b}, {"cvtdq2pd", 0xf3, 0xe6},
        {"cvttpd2dq", 0x66, 0xe6}, {"pxor", 0x66, 0xef},
        {"por", 0x66, 0xeb}, {"pand", 0x66, 0xdb}, {"pandn", 0x66, 0xdf},
        {"pcmpeqb", 0x66, 0x74}, {"pcmpeqw", 0x66, 0x75},
        {"pcmpeqd", 0x66, 0x76}, {"paddb", 0x66, 0xfc},
        {"paddw", 0x66, 0xfd}, {"paddd", 0x66, 0xfe}, {"paddq", 0x66, 0xd4},
        {"psubb", 0x66, 0xf8}, {"psubw", 0x66, 0xf9}, {"psubd", 0x66, 0xfa},
        {"psubq", 0x66, 0xfb}, {"pmuludq", 0x66, 0xf4},
        {"pminub", 0x66, 0xda}, {"punpcklbw", 0x66, 0x60},
        {"punpcklwd", 0x66, 0x61}, {"punpckldq", 0x66, 0x62},
        {"punpcklqdq", 0x66, 0x6c}, {"punpckhbw", 0x66, 0x68},
        {"punpckhwd", 0x66, 0x69}, {"punpckhdq", 0x66, 0x6a},
        {"punpckhqdq", 0x66, 0x6d}, {"packsswb", 0x66, 0x63},
        {"packssdw", 0x66, 0x6b}, {"packuswb", 0x66, 0x67},
        {"pcmpgtb", 0x66, 0x64}, {"pcmpgtw", 0x66, 0x65},
        {"pcmpgtd", 0x66, 0x66}, {"pmullw", 0x66, 0xd5},
        {"pmulhw", 0x66, 0xe5}, {"pmulhuw", 0x66, 0xe4},
        {"pmaddwd", 0x66, 0xf5}, {"psadbw", 0x66, 0xf6},
        {"pmaxub", 0x66, 0xde}, {"pmaxsw", 0x66, 0xee},
        {"pminsw", 0x66, 0xea}, {"pavgb", 0x66, 0xe0},
        {"pavgw", 0x66, 0xe3}, {"paddsb", 0x66, 0xec},
        {"paddsw", 0x66, 0xed}, {"paddusb", 0x66, 0xdc},
        {"paddusw", 0x66, 0xdd}, {"psubsb", 0x66, 0xe8},
        {"psubsw", 0x66, 0xe9}, {"psubusb", 0x66, 0xd8},
        {"psubusw", 0x66, 0xd9}, {"cvtps2dq", 0x66, 0x5b},
        {"cvtpd2dq", 0xf2, 0xe6}, {"rsqrtps", 0, 0x52}, {"rcpps", 0, 0x53},
        {"rsqrtss", 0xf3, 0x52}, {"rcpss", 0xf3, 0x53}, {"movhlps", 0, 0x12},
        {"movlhps", 0, 0x16}, {"pshufb", 0x66, 0x3800},
        {"phaddw", 0x66, 0x3801}, {"phaddd", 0x66, 0x3802},
        {"pabsb", 0x66, 0x381c}, {"pabsw", 0x66, 0x381d},
        {"pabsd", 0x66, 0x381e}, {"pmulld", 0x66, 0x3840},
        {"pminsd", 0x66, 0x3839}, {"pmaxsd", 0x66, 0x383d},
        {"pminud", 0x66, 0x383b}, {"pmaxud", 0x66, 0x383f},
        {"pcmpeqq", 0x66, 0x3829}, {"pcmpgtq", 0x66, 0x3837},
        {"ptest", 0x66, 0x3817}, {"pmovsxbw", 0x66, 0x3820},
        {"pmovzxbw", 0x66, 0x3830}, {"pmovsxwd", 0x66, 0x3823},
        {"pmovzxwd", 0x66, 0x3833}, {"haddps", 0xf2, 0x7c},
        {"haddpd", 0x66, 0x7c}, {"aesenc", 0x66, 0x38dc},
        {"aesenclast", 0x66, 0x38dd}, {"aesdec", 0x66, 0x38de},
        {"aesdeclast", 0x66, 0x38df}, {"aesimc", 0x66, 0x38db}
    };
    static const struct { const char *name; int prefix, code; } sseimm[] = {
        {"pshufd", 0x66, 0x70}, {"pshuflw", 0xf2, 0x70},
        {"pshufhw", 0xf3, 0x70}, {"palignr", 0x66, 0x3a0f},
        {"roundps", 0x66, 0x3a08}, {"roundpd", 0x66, 0x3a09},
        {"roundss", 0x66, 0x3a0a}, {"roundsd", 0x66, 0x3a0b},
        {"pclmulqdq", 0x66, 0x3a44}, {"aeskeygenassist", 0x66, 0x3adf}
    };
    /* the form with a register, then that with a constant */
    static const struct { const char *name; int code, imm, ext; } vshift[] = {
        {"psllw", 0xf1, 0x71, 6}, {"pslld", 0xf2, 0x72, 6},
        {"psllq", 0xf3, 0x73, 6}, {"psrlw", 0xd1, 0x71, 2},
        {"psrld", 0xd2, 0x72, 2}, {"psrlq", 0xd3, 0x73, 2},
        {"psraw", 0xe1, 0x71, 4}, {"psrad", 0xe2, 0x72, 4},
        {"pslldq", 0, 0x73, 7}, {"psrldq", 0, 0x73, 3}
    };
    static const struct { const char *name; int prefix, load, store; }
    moves[] = {
        {"movss", 0xf3, 0x10, 0x11}, {"movsd", 0xf2, 0x10, 0x11},
        {"movups", 0, 0x10, 0x11}, {"movupd", 0x66, 0x10, 0x11},
        {"movaps", 0, 0x28, 0x29}, {"movapd", 0x66, 0x28, 0x29},
        {"movdqa", 0x66, 0x6f, 0x7f}, {"movdqu", 0xf3, 0x6f, 0x7f},
        {"movlps", 0, 0x12, 0x13}, {"movlpd", 0x66, 0x12, 0x13},
        {"movhps", 0, 0x16, 0x17}, {"movhpd", 0x66, 0x16, 0x17},
        {"movntps", 0, 0, 0x2b}, {"movntpd", 0x66, 0, 0x2b},
        {"movntdq", 0x66, 0, 0xe7}
    };
    static const char *const shifts[] = {
        "rol", "ror", "rcl", "rcr", "shl", "shr", "sal", "sar"
    };
    static const char *const bits[] = {"bt", "bts", "btr", "btc"};
    size_t i, j;
    char s[24];

    for (i = 0; i < 8; i++)
        op_sizes(alu[i], OP_ALU, (int)i * 8, (int)i, 1);
    op_sizes("mov", OP_MOV, 0, 0, 1);
    op("movabsq", OP_MOVABS, 8, 0, 0, 0);
    op("movabs", OP_MOVABS, 8, 0, 0, 0);
    op_sizes("lea", OP_LEA, 0x8d, 0, 0);
    op_sizes("test", OP_TEST, 0, 0, 1);
    op_sizes("not", OP_UNARY, 0xf6, 2, 1);
    op_sizes("neg", OP_UNARY, 0xf6, 3, 1);
    op_sizes("mul", OP_UNARY, 0xf6, 4, 1);
    op_sizes("div", OP_UNARY, 0xf6, 6, 1);
    op_sizes("idiv", OP_UNARY, 0xf6, 7, 1);
    op_sizes("inc", OP_UNARY, 0xfe, 0, 1);
    op_sizes("dec", OP_UNARY, 0xfe, 1, 1);
    op_sizes("imul", OP_IMUL, 0x0faf, 0, 1);
    for (i = 0; i < 8; i++)
        op_sizes(shifts[i], OP_SHIFT, 0, i == 6 ? 4 : (int)i, 1);
    op_sizes("shld", OP_SHIFT2, 0x0fa4, 0, 0);
    op_sizes("shrd", OP_SHIFT2, 0x0fac, 0, 0);
    op_sizes("bsf", OP_RM, 0x0fbc, 0, 0);
    op_sizes("bsr", OP_RM, 0x0fbd, 0, 0);
    for (i = 0; i < 4; i++)
        op_sizes(bits[i], OP_BT, 0x0fa3 + (int)i * 8, 4 + (int)i, 0);
    op_sizes("xchg", OP_XCHG, 0x86, 0, 1);
    op_sizes("xadd", OP_XADD, 0x0fc0, 0, 1);
    op_sizes("cmpxchg", OP_XADD, 0x0fb0, 0, 1);
    op_sizes("bswap", OP_BSWAP, 0x0fc8, 0, 0);
    op_sizes("popcnt", OP_RM, 0x0fb8, 0xf3, 0);
    op_sizes("tzcnt", OP_RM, 0x0fbc, 0xf3, 0);
    op_sizes("lzcnt", OP_RM, 0x0fbd, 0xf3, 0);
    op_sizes("in", OP_IN, 0xe4, 0, 1);
    op_sizes("out", OP_OUT, 0xe6, 0, 1);
    op("int", OP_INT, 0, 0xcd, 0, 0);
    op("push", OP_PUSH, 8, 0, 0, 0);
    op("pushq", OP_PUSH, 8, 0, 0, 0);
    op("pop", OP_POP, 8, 0, 0, 0);
    op("popq", OP_POP, 8, 0, 0, 0);
    op("call", OP_CALL, 8, 0, 0, 0);
    op("callq", OP_CALL, 8, 0, 0, 0);
    op("jmp", OP_JMP, 8, 0, 0, 0);
    op("jmpq", OP_JMP, 8, 0, 0, 0);
    op("retq", OP_PLAIN, 0, 0xc3, 0, 0);
    op("rep", OP_PREFIX, 0, 0xf3, 0, 0);
    op("repe", OP_PREFIX, 0, 0xf3, 0, 0);
    op("repz", OP_PREFIX, 0, 0xf3, 0, 0);
    op("repne", OP_PREFIX, 0, 0xf2, 0, 0);
    op("repnz", OP_PREFIX, 0, 0xf2, 0, 0);
    op("lock", OP_PREFIX, 0, 0xf0, 0, 0);
    for (i = 0; i < 16; i++)
        condition_ops(conditions[i], (int)i);
    for (i = 0; i < sizeof synonyms / sizeof synonyms[0]; i++)
        condition_ops(synonyms[i].name, synonyms[i].cc);
    /* movzbl and so on: ext is the source size */
    for (i = 0; i < 3; i++)
        for (j = i + 1; j < 4; j++) {
            sprintf(s, "movs%c%c", "bwl"[i], "bwlq"[j]);
            op(s, OP_EXTEND, 1 << j, i == 2 ? 0x63 : 0x0fbe + (int)i,
               1 << i, 0);
            if (i < 2) {
                s[3] = 'z';
                op(s, OP_EXTEND, 1 << j, 0x0fb6 + (int)i, 1 << i, 0);
            }
        }
    for (i = 0; i < sizeof plain / sizeof plain[0]; i++)
        op(plain[i].name, OP_PLAIN, 0, plain[i].code, 0, 0);
    for (i = 0; i < sizeof fmem / sizeof fmem[0]; i++)
        op(fmem[i].name, OP_FMEM, 0, fmem[i].code, fmem[i].ext, 0);
    for (i = 0; i < sizeof freg / sizeof freg[0]; i++)
        op(freg[i].name, OP_FREG, 0, freg[i].code, 0, 0);
    for (i = 0; i < 8; i++) {
        op(farith[i], OP_FARITH, 0, 0xc0 + (int)i * 8, 0, 0);
        sprintf(s, "%ss", farith[i]);
        op(s, OP_FMEM, 0, 0xd8, (int)i, 0);
        sprintf(s, "%sl", farith[i]);
        op(s, OP_FMEM, 0, 0xdc, (int)i, 0);
        if (i != 2 && i != 3) {
            sprintf(s, "%sp", farith[i]);
            op(s, OP_FARITHP, 0, 0xdec0 + (int)i * 8, 0, 0);
        }
    }
    op("fnstsw", OP_FSTSW, 0, 0xdd, 7, 0);
    for (i = 0; i < 4; i++) {
        for (j = 0; j < sizeof arith / sizeof arith[0]; j++) {
            sprintf(s, "%s%s", arith[j].name, kinds[i]);
            op(s, OP_SSE, 0, 0x0f00 + arith[j].code, 0, prefixes[i]);
        }
        for (j = 0; i > 1 && j < sizeof logic / sizeof logic[0]; j++) {
            sprintf(s, "%s%s", logic[j].name, kinds[i]);
            op(s, OP_SSE, 0, 0x0f00 + logic[j].code, 0, prefixes[i]);
        }
        for (j = 0; j < 8; j++) {
            sprintf(s, "cmp%s%s", compares[j], kinds[i]);
            op(s, OP_CMPSSE, 0, 0x0fc2, (int)j, prefixes[i]);
        }
        if (i > 1) {
            sprintf(s, "shuf%s", kinds[i]);
            op(s, OP_SSEIMM, 0, 0x0fc6, 0, prefixes[i]);
            sprintf(s, "movmsk%s", kinds[i]);
            op(s, OP_MOVMSK, 0, 0x0f50, 0, prefixes[i]);
            continue;
        }
        for (j = 0; j < 3; j++) {
            static const char *const suffix[] = {"", "l", "q"};
            int size;

            size = j == 0 ? 0 : j == 1 ? 4 : 8;
            sprintf(s, "cvtsi2%s%s", kinds[i], suffix[j]);
            op(s, OP_TOSSE, size, 0x0f2a, 0, prefixes[i]);
            sprintf(s, "cvtt%s2si%s", kinds[i], suffix[j]);
            op(s, OP_FROMSSE, size, 0x0f2c, 0, prefixes[i]);
            sprintf(s, "cvt%s2si%s", kinds[i], suffix[j]);
            op(s, OP_FROMSSE, size, 0x0f2d, 0, prefixes[i]);
        }
    }
    for (i = 0; i < sizeof sse / sizeof sse[0]; i++)
        op(sse[i].name, OP_SSE, 0, two_bytes(sse[i].code), 0, sse[i].prefix);
    for (i = 0; i < sizeof sseimm / sizeof sseimm[0]; i++)
        op(sseimm[i].name, OP_SSEIMM, 0, two_bytes(sseimm[i].code), 0,
           sseimm[i].prefix);
    for (i = 0; i < sizeof vshift / sizeof vshift[0]; i++)
        op(vshift[i].name, OP_PSHIFT, 0x0f00 + vshift[i].imm,
           vshift[i].code ? 0x0f00 + vshift[i].code : 0, vshift[i].ext, 0x66);
    for (i = 0; i < sizeof one / sizeof one[0]; i++)
        op(one[i].name, OP_ONE, 0, one[i].code, one[i].ext, one[i].prefix);
    op("pextrw", OP_EXTRACT, 4, 0x0fc5, 0, 0x66);
    op("pinsrw", OP_INSERT, 4, 0x0fc4, 0, 0x66);
    op("pinsrb", OP_INSERT, 4, 0x0f3a20, 0, 0x66);
    op("pinsrd", OP_INSERT, 4, 0x0f3a22, 0, 0x66);
    op("pinsrq", OP_INSERT, 8, 0x0f3a22, 0, 0x66);
    for (i = 0; i < sizeof moves / sizeof moves[0]; i++)
        op(moves[i].name, OP_SSEMOV, 0, !moves[i].load ? 0
           : 0x0f00 + moves[i].load,
           0x0f00 + moves[i].store, moves[i].prefix);
    op("pmovmskb", OP_MOVMSK, 0, 0x0fd7, 0, 0x66);
    op("movd", OP_MOVD, 4, 0, 0, 0);
}

/* ---- sections and symbols ---- */

/* A file has room for 65,000 sections, and most have their relocations in
 * another one.  When there are that many, those that are for one function or
 * object, as .text.NAME, are no longer told apart. */
enum { MANY_SECTIONS = 30000 };

static void use_section(Name *name, int type, long flags)
{
    static const char *const kinds[] = {
        ".text", ".rodata", ".data", ".bss", ".rinka.lines"
    };
    Section *s;
    size_t n;
    int i;

    for (i = 0; nsections >= MANY_SECTIONS && i < 5; i++) {
        n = strlen(kinds[i]);
        if (strncmp(name->s, kinds[i], n) == 0 && name->s[n] == '.'
            && !(name->asec && name->asec->run == run))
            name = intern_str(kinds[i]);
    }
    s = name->asec;
    if (s && s->run == run) {
        cur = s;
        return;
    }
    s = xalloc(sizeof *s);
    s->name = name;
    s->type = type;
    s->flags = flags;
    s->align = 1;
    s->run = run;
    name->asec = s;
    nsections++;
    *sections_end = s;
    sections_end = &s->next;
    cur = s;
}

static AsmSym *symbol(Name *name)
{
    AsmSym *s;

    if (name->asym)
        return name->asym;
    s = xalloc(sizeof *s);
    s->name = name;
    *syms_end = s;
    syms_end = &s->next;
    name->asym = s;
    return s;
}

static void define_label(AsmSym *s)
{
    if (s->defined)
        fatal_at(&here, "symbol '%s' is already defined", s->name->s);
    s->defined = 1;
    s->sec = cur;
    s->pos = cur->pos;
    s->items = cur->nitems;
}

/* A symbol for the current position. */
static AsmSym *dot(void)
{
    AsmSym *s;

    s = xalloc(sizeof *s);
    s->name = intern_str(".L.");
    define_label(s);
    return s;
}

static void byte(int c)
{
    if (cur->type == SHT_NOBITS)
        bad("contents in a section without contents");
    buf_putc(&cur->data, c);
    cur->pos++;
}

static void bytes(unsigned long v, int n)
{
    while (n-- > 0) {
        byte((int)(v & 255));
        v >>= 8;
    }
}

static void fixup(int type, const Expr *e, long addend)
{
    Fix *f;

    if (cur->nfixes == cur->fix_cap) {
        cur->fix_cap = cur->fix_cap ? cur->fix_cap * 2 : 8;
        f = xalloc((size_t)cur->fix_cap * sizeof *f);
        if (cur->nfixes)
            memcpy(f, cur->fix, (size_t)cur->nfixes * sizeof *f);
        cur->fix = f;
    }
    f = &cur->fix[cur->nfixes++];
    f->pos = cur->pos;
    f->items = cur->nitems;
    f->type = type;
    f->e = *e;
    f->e.num += addend;
}

static Entry *item(int cc)
{
    Entry *i;

    if (cur->nitems == cur->item_cap) {
        cur->item_cap = cur->item_cap ? cur->item_cap * 2 : 8;
        i = xalloc((size_t)cur->item_cap * sizeof *i);
        if (cur->nitems)
            memcpy(i, cur->item, (size_t)cur->nitems * sizeof *i);
        cur->item = i;
    }
    i = &cur->item[cur->nitems++];
    i->pos = cur->pos;
    i->cc = cc;
    return i;
}

/* ---- parsing ---- */

static void blanks(void)
{
    while (*p == ' ' || *p == '\t' || *p == '\r')
        p++;
}

static int is_symbol_char(int c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
        || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '$';
}

static int is_digit(int c)
{
    return c >= '0' && c <= '9';
}

static Name *word(void)
{
    const char *s;

    s = p;
    while (is_symbol_char(*p))
        p++;
    if (p == s)
        bad("expected a name");
    return intern(s, (size_t)(p - s));
}

static Name *numbered_label(int digit, long count)
{
    char s[40];

    sprintf(s, ".L%d.%ld", digit, count);
    return intern_str(s);
}

static void term(Expr *e, int neg)
{
    unsigned long v;
    int base, d;
    AsmSym *s;

    blanks();
    if (*p == '-') {
        p++;
        term(e, !neg);
        return;
    }
    if (*p == '(') {
        p++;
        term(e, neg);
        blanks();
        if (*p++ != ')')
            bad("expected ')'");
        return;
    }
    if (is_digit(*p) && (p[1] == 'f' || p[1] == 'b')
        && !is_symbol_char(p[2])) {
        d = *p - '0';
        s = symbol(numbered_label(d, numbered[d] + (p[1] == 'f')));
        p += 2;
    } else if (is_digit(*p)) {
        base = 10;
        if (*p == '0') {
            base = 8;
            if (p[1] == 'x' || p[1] == 'X') {
                base = 16;
                p += 2;
            }
        }
        for (v = 0;; p++) {
            d = is_digit(*p) ? *p - '0'
                : *p >= 'a' && *p <= 'f' ? *p - 'a' + 10
                : *p >= 'A' && *p <= 'F' ? *p - 'A' + 10 : 99;
            if (d >= base)
                break;
            v = v * (unsigned long)base + (unsigned long)d;
        }
        e->num = (long)((unsigned long)e->num + (neg ? -v : v));
        return;
    } else if (*p == '\'' && p[1]) {
        e->num += neg ? -p[1] : p[1];
        p += p[2] == '\'' ? 3 : 2;
        return;
    } else if (*p == '.' && !is_symbol_char(p[1])) {
        p++;
        s = dot();
    } else {
        s = symbol(word());
    }
    if (neg ? e->minus : e->sym)
        bad("expression too complex");
    if (neg)
        e->minus = s;
    else
        e->sym = s;
}

static void expr(Expr *e)
{
    memset(e, 0, sizeof *e);
    term(e, 0);
    for (;;) {
        blanks();
        if (*p == '@') {
            p++;
            if (strncmp(p, "PLT", 3) == 0) {
                p += 3;
            } else if (strncmp(p, "GOTPCREL", 8) == 0) {
                p += 8;
                e->gotpcrel = 1;
            } else if (strncmp(p, "dtpoff", 6) == 0) {
                p += 6;
                e->dtpoff = 1;
                if (e->sym)
                    e->sym->is_tls = 1;
            } else if (strncmp(p, "tpoff", 5) == 0) {
                p += 5;
                e->tpoff = 1;
                if (e->sym)
                    e->sym->is_tls = 1;
            } else {
                bad("unknown relocation");
            }
        } else if (*p == '+' || *p == '-') {
            term(e, *p++ == '-');
        } else {
            return;
        }
    }
}

static long constant(void)
{
    Expr e;

    expr(&e);
    if (e.sym || e.minus)
        bad("expected a constant");
    return e.num;
}

static int reg(int *num)
{
    static const char *const low[] = {
        "ax", "cx", "dx", "bx", "sp", "bp", "si", "di"
    };
    static const char *const byte_regs[] = {
        "al", "cl", "dl", "bl", "spl", "bpl", "sil", "dil",
        "ah", "ch", "dh", "bh"
    };
    char s[8];
    int n, i;

    p++;                              /* the % */
    for (n = 0; n < 7 && ((*p >= 'a' && *p <= 'z') || is_digit(*p)); n++)
        s[n] = *p++;
    s[n] = 0;
    if (strcmp(s, "rip") == 0)
        return R_RIP;
    for (i = 0; i < 6; i++)
        if (s[0] == "ecsdfg"[i] && s[1] == 's' && !s[2]) {
            *num = i;
            return R_SEG;
        }
    if ((s[0] == 'c' || s[0] == 'd') && s[1] == 'r' && is_digit(s[2])) {
        *num = atoi(s + 2);
        return s[0] == 'c' ? R_CR : R_DR;
    }
    if (strncmp(s, "xmm", 3) == 0 && is_digit(s[3])) {
        *num = atoi(s + 3);
        if (*num < 16)
            return R_X;
    }
    if (strcmp(s, "st") == 0) {
        *num = 0;
        if (*p == '(') {
            p++;
            *num = *p - '0';
            if (*num < 0 || *num > 7 || p[1] != ')')
                bad("invalid register");
            p += 2;
        }
        return R_ST;
    }
    for (i = 0; i < 12; i++)
        if (strcmp(s, byte_regs[i]) == 0) {
            *num = i < 8 ? i : i - 4;
            return i < 8 ? R_B : R_BH;
        }
    for (i = 0; i < 8; i++) {
        *num = i;
        if (strcmp(s, low[i]) == 0)
            return R_W;
        if (*s == 'e' && strcmp(s + 1, low[i]) == 0)
            return R_L;
        if (*s == 'r' && strcmp(s + 1, low[i]) == 0)
            return R_Q;
    }
    if (*s == 'r' && is_digit(s[1])) {
        *num = atoi(s + 1);
        n = is_digit(s[2]) ? 3 : 2;
        if (*num >= 8 && *num < 16) {
            if (!s[n])
                return R_Q;
            if (!s[n + 1])
                switch (s[n]) {
                case 'd': return R_L;
                case 'w': return R_W;
                case 'b': return R_B;
                }
        }
    }
    bad("invalid register");
    return 0;
}

static void operand(Operand *o)
{
    int cls;

    memset(o, 0, sizeof *o);
    o->base = o->index = -1;
    o->scale = 1;
    blanks();
    if (*p == '*') {
        o->star = 1;
        p++;
        blanks();
    }
    if (*p == '%') {
        o->kind = O_REG;
        o->cls = reg(&o->reg);
        if (o->cls != R_SEG || *p != ':')
            return;
        p++;
        if (o->reg < 4)
            bad("only %fs: and %gs: have a meaning");
        o->seg = 0x60 + o->reg;
        o->cls = o->reg = 0;
    }
    if (*p == '$') {
        p++;
        o->kind = O_IMM;
        expr(&o->e);
        return;
    }
    o->kind = O_MEM;
    if (*p != '(' || p[1] != '%') {
        if (!(*p == '(' && p[1] == ','))
            expr(&o->e);
    }
    if (*p != '(')
        return;
    p++;
    blanks();
    if (*p == '%') {
        cls = reg(&o->base);
        if (cls == R_RIP)
            o->rip = 1;
        else if (cls != R_Q)
            bad("invalid base register");
    }
    blanks();
    if (*p == ',') {
        p++;
        blanks();
        if (*p != '%' || reg(&o->index) != R_Q || o->index == 4)
            bad("invalid index register");
        blanks();
        if (*p == ',') {
            p++;
            o->scale = (int)constant();
        }
    }
    if (*p++ != ')')
        bad("expected ')'");
}

/* ---- encoding ---- */

static int fits8(long v)
{
    return v >= -128 && v <= 127;
}

static int fits_s32(long v)
{
    return v >= -2147483647L - 1 && v <= 2147483647L;
}

static void opcode(int code)
{
    if (code > 0xffff)
        byte(code >> 16);
    if (code > 0xff)
        byte(code >> 8 & 255);
    byte(code & 255);
}

/* Emit prefix, REX, opcode, ModRM and displacement.  r is the register
 * field; `after` counts immediate bytes still to come.  `byte_reg` is set
 * if r is a byte register that needs REX. */
static void encode(int prefix, int wide, int code, int r, const Operand *m,
                   int after, int byte_reg)
{
    int rex, mod, rm, scale;
    long d;

    rex = wide ? 0x48 : 0;
    if (r & 8)
        rex |= 0x44;
    if (byte_reg)
        rex |= 0x40;
    if (m->kind == O_REG) {
        if (m->reg & 8)
            rex |= 0x41;
        if (m->cls == R_B && m->reg >= 4)
            rex |= 0x40;
        if (m->cls == R_BH && rex)
            bad("%ah cannot be used here");
    } else if (m->kind == O_MEM) {
        if (m->base >= 8 && !m->rip)
            rex |= 0x41;
        if (m->index >= 8)
            rex |= 0x42;
    } else {
        bad("invalid operand");
    }
    if (m->seg)
        byte(m->seg);
    if (prefix == 0x66)
        byte(prefix);
    if (repeat)
        byte(repeat);
    repeat = 0;
    if (prefix && prefix != 0x66)
        byte(prefix);
    if (rex)
        byte(rex);
    opcode(code);
    r = (r & 7) << 3;
    if (m->kind == O_REG) {
        byte(0xc0 | r | (m->reg & 7));
        return;
    }
    if (m->e.minus)
        bad("invalid displacement");
    if (m->rip) {
        byte(r | 5);
        if (m->e.sym)
            fixup(m->e.gotpcrel ? wide ? R_X86_64_REX_GOTPCRELX
                  : R_X86_64_GOTPCRELX : R_X86_64_PC32, &m->e, -4 - after);
        bytes(m->e.sym ? 0 : (unsigned long)m->e.num, 4);
        return;
    }
    d = m->e.num;
    if (!m->e.sym && !fits_s32(d))
        bad("displacement out of range");
    if (m->base < 0) {
        mod = 0;                      /* always a disp32 */
    } else if (m->e.sym) {
        mod = 2;
    } else if (d == 0 && (m->base & 7) != 5) {
        mod = 0;
    } else {
        mod = fits8(d) ? 1 : 2;
    }
    rm = m->base < 0 ? 5 : m->base & 7;
    if (m->index >= 0 || rm == 4 || m->base < 0) {
        for (scale = 0; 1 << scale != m->scale; scale++)
            if (scale == 3)
                bad("invalid scale");
        byte(mod << 6 | r | 4);
        byte(scale << 6 | (m->index < 0 ? 4 : m->index & 7) << 3 | rm);
    } else {
        byte(mod << 6 | r | rm);
    }
    if (mod == 1) {
        byte((int)(d & 255));
    } else if (mod == 2 || m->base < 0) {
        if (m->e.sym)
            fixup(m->e.tpoff ? R_X86_64_TPOFF32 : R_X86_64_32S, &m->e, 0);
        bytes(m->e.sym ? 0 : (unsigned long)d, 4);
    }
}

static int class_size(int cls)
{
    switch (cls) {
    case R_B:
    case R_BH: return 1;
    case R_W: return 2;
    case R_L: return 4;
    case R_Q: return 8;
    }
    return 0;
}

static int needs_rex(const Operand *o)
{
    return o->cls == R_B && o->reg >= 4 && o->reg < 8;
}

/* An integer instruction with a register operand r and operand m; code is
 * that of the byte form, the others being one higher. */
static void encode_int(int size, int code, const Operand *r,
                       const Operand *m, int after)
{
    if (r->cls == R_BH && m->kind == O_REG && needs_rex(m))
        bad("%ah cannot be used here");
    encode(size == 2 ? 0x66 : 0, size == 8, code + (size > 1), r->reg, m,
           after, needs_rex(r));
}

static void encode_ext(int size, int code, int ext, const Operand *m,
                       int after)
{
    encode(size == 2 ? 0x66 : 0, size == 8, code + (size > 1), ext, m, after,
           0);
}

/* An immediate of at most four bytes, sign-extended if the size is 8. */
static void immediate(const Expr *e, int size)
{
    int n;

    n = size > 4 ? 4 : size;
    if (e->minus)
        bad("invalid immediate");
    if (e->sym) {
        if (n != 4)
            bad("invalid immediate");
        fixup(e->tpoff ? R_X86_64_TPOFF32
              : size == 8 ? R_X86_64_32S : R_X86_64_32, e, 0);
        bytes(0, 4);
        return;
    }
    if (size == 8 && !fits_s32(e->num))
        bad("immediate out of range");
    if (size < 8 && (e->num < -(1L << (n * 8 - 1))
                     || e->num >= 1L << (n * 8)))
        bad("immediate out of range");
    bytes((unsigned long)e->num, n);
}

/* The value of a constant immediate as the instruction will see it. */
static int is_imm8(const Expr *e, int size)
{
    long v;

    if (e->sym)
        return 0;
    v = e->num;
    if (size == 4)
        v = (int)v;
    else if (size == 2)
        v = (short)v;
    return fits8(v);
}

static void branch_op(int cc, const Operand *o)
{
    Entry *i;

    if (!o->e.sym || o->e.minus || o->base >= 0 || o->rip)
        bad("invalid branch target");
    i = item(cc);
    i->target = o->e.sym;
    i->num = o->e.num;
}

static void indirect(int ext, const Operand *o)
{
    if (o->kind == O_REG && o->cls != R_Q)
        bad("invalid operand");
    encode(0, 0, 0xff, ext, o, 0, 0);
}

static void check_sizes(int size, const Operand *o, int n)
{
    int i;

    for (i = 0; i < n; i++)
        if (o[i].kind == O_REG && class_size(o[i].cls) != size)
            bad("operand size mismatch");
}

/* mov with a segment, control or debug register */
static void system_move(const Operand *src, const Operand *dst)
{
    const Operand *special, *other;
    int store;

    store = src->cls >= R_SEG;
    special = store ? src : dst;
    other = store ? dst : src;
    if (special->cls == R_SEG) {
        if (other->kind == O_REG && class_size(other->cls) < 2)
            bad("invalid operand");
        encode(store && other->kind == O_REG && other->cls == R_W ? 0x66 : 0,
               store && other->kind == O_REG && other->cls == R_Q,
               store ? 0x8c : 0x8e, special->reg, other, 0, 0);
        return;
    }
    if (other->kind != O_REG || other->cls != R_Q)
        bad("invalid operand");
    encode(0, 0, (special->cls == R_CR ? 0x0f22 : 0x0f23) - 2 * store,
           special->reg, other, 0, 0);
}

static void instruction(const AsmOp *op, Operand *o, int n)
{
    int size, code, i;
    Operand *src, *dst, r;

    src = &o[0];
    dst = &o[n > 0 ? n - 1 : 0];
    size = op->size;
    if (size == 0 && op->kind <= OP_XCHG)
        for (i = n - 1; i >= 0 && size == 0; i--)
            if (o[i].kind == O_REG)
                size = class_size(o[i].cls);
    code = op->code;
    /* operand counts, so that the cases below can rely on them */
    switch (op->kind) {
    case OP_ALU: case OP_MOV: case OP_MOVABS: case OP_LEA: case OP_TEST:
    case OP_RM: case OP_EXTEND: case OP_BT: case OP_XCHG: case OP_SSE:
    case OP_SSEMOV: case OP_CMPSSE: case OP_TOSSE: case OP_FROMSSE:
    case OP_MOVD: case OP_MOVMSK: case OP_XADD: case OP_IN: case OP_OUT:
    case OP_PSHIFT:
        if (n != 2)
            bad("instruction needs two operands");
        break;
    case OP_SHIFT2: case OP_SSEIMM: case OP_EXTRACT: case OP_INSERT:
        if (n != 3)
            bad("instruction needs three operands");
        break;
    case OP_UNARY: case OP_PUSH: case OP_POP: case OP_CALL: case OP_JMP:
    case OP_JCC: case OP_SETCC: case OP_FMEM: case OP_FSTSW: case OP_BSWAP:
    case OP_INT: case OP_ONE:
        if (n != 1)
            bad("instruction needs one operand");
        break;
    }
    switch (op->kind) {
    case OP_ALU:
        if (size == 0)
            bad("operand size unknown");
        check_sizes(size, o, n);
        if (src->kind == O_IMM) {
            if (size > 1 && is_imm8(&src->e, size)) {
                encode_ext(size, 0x82, op->ext, dst, 1);
                byte((int)(src->e.num & 255));
            } else if (dst->kind == O_REG && dst->reg == 0
                       && dst->cls != R_BH) {
                if (size == 2)
                    byte(0x66);
                if (size == 8)
                    byte(0x48);
                byte(code + 4 + (size > 1));
                immediate(&src->e, size);
            } else {
                encode_ext(size, 0x80, op->ext, dst, size > 4 ? 4 : size);
                immediate(&src->e, size);
            }
        } else if (src->kind == O_REG) {
            encode_int(size, code, src, dst, 0);
        } else {
            encode_int(size, code + 2, dst, src, 0);
        }
        return;
    case OP_MOV:
        if ((src->kind == O_REG && src->cls == R_X)
            || (dst->kind == O_REG && dst->cls == R_X)) {
            /* movq with an SSE register */
            if (op->size != 8)
                bad("invalid operand");
            if (dst->cls != R_X || dst->kind != O_REG) {
                if (dst->kind == O_REG)
                    encode(0x66, 1, 0x0f7e, src->reg, dst, 0, 0);
                else
                    encode(0x66, 0, 0x0fd6, src->reg, dst, 0, 0);
            } else if (src->kind == O_REG && src->cls == R_Q) {
                encode(0x66, 1, 0x0f6e, dst->reg, src, 0, 0);
            } else {
                encode(0xf3, 0, 0x0f7e, dst->reg, src, 0, 0);
            }
            return;
        }
        if (src->cls >= R_SEG || dst->cls >= R_SEG) {
            system_move(src, dst);
            return;
        }
        if (size == 0)
            bad("operand size unknown");
        check_sizes(size, o, n);
        if (src->kind == O_IMM) {
            if (dst->kind == O_REG
                && (size < 8 || (!src->e.sym && !fits_s32(src->e.num)))) {
                if (size == 2)
                    byte(0x66);
                i = (size == 8 ? 0x48 : 0) | (dst->reg & 8 ? 0x41 : 0)
                    | (needs_rex(dst) ? 0x40 : 0);
                if (i)
                    byte(i);
                byte((size == 1 ? 0xb0 : 0xb8)
                     + (dst->reg & 7) + (dst->cls == R_BH ? 4 : 0));
                if (size == 8)
                    bytes((unsigned long)src->e.num, 8);
                else
                    immediate(&src->e, size);
            } else {
                encode_ext(size, 0xc6, 0, dst, size > 4 ? 4 : size);
                immediate(&src->e, size);
            }
        } else if (src->kind == O_REG) {
            encode_int(size, 0x88, src, dst, 0);
        } else {
            encode_int(size, 0x8a, dst, src, 0);
        }
        return;
    case OP_MOVABS:
        if (src->kind != O_IMM || dst->kind != O_REG || dst->cls != R_Q)
            bad("invalid operand");
        byte(dst->reg & 8 ? 0x49 : 0x48);
        byte(0xb8 + (dst->reg & 7));
        if (src->e.sym)
            fixup(R_X86_64_64, &src->e, 0);
        bytes(src->e.sym ? 0 : (unsigned long)src->e.num, 8);
        return;
    case OP_LEA:
        if (src->kind != O_MEM || dst->kind != O_REG)
            bad("invalid operand");
        check_sizes(size, dst, 1);
        encode(size == 2 ? 0x66 : 0, size == 8, code, dst->reg, src, 0, 0);
        return;
    case OP_TEST:
        if (size == 0)
            bad("operand size unknown");
        check_sizes(size, o, n);
        if (src->kind == O_IMM) {
            if (dst->kind == O_REG && dst->reg == 0 && dst->cls != R_BH) {
                if (size == 2)
                    byte(0x66);
                if (size == 8)
                    byte(0x48);
                byte(0xa8 + (size > 1));
            } else {
                encode_ext(size, 0xf6, 0, dst, size > 4 ? 4 : size);
            }
            immediate(&src->e, size);
        } else if (src->kind == O_REG) {
            encode_int(size, 0x84, src, dst, 0);
        } else {
            encode_int(size, 0x84, dst, src, 0);
        }
        return;
    case OP_UNARY:
        if (size == 0)
            bad("operand size unknown");
        check_sizes(size, o, n);
        encode_ext(size, code, op->ext, src, 0);
        return;
    case OP_SHIFT:
        if (n != 1 && n != 2)
            bad("wrong number of operands");
        if (op->size == 0 && dst->kind == O_REG)
            size = class_size(dst->cls);
        if (size == 0)
            bad("operand size unknown");
        check_sizes(size, dst, 1);
        if (n == 1 || (src->kind == O_IMM && src->e.num == 1)) {
            encode_ext(size, 0xd0, op->ext, dst, 0);
        } else if (src->kind == O_IMM) {
            encode_ext(size, 0xc0, op->ext, dst, 1);
            byte((int)(src->e.num & 255));
        } else {
            if (src->kind != O_REG || src->cls != R_B || src->reg != 1)
                bad("shift count must be a constant or %cl");
            encode_ext(size, 0xd2, op->ext, dst, 0);
        }
        return;
    case OP_SHIFT2:
        check_sizes(size, o + 1, 2);
        if (src->kind == O_IMM) {
            encode(size == 2 ? 0x66 : 0, size == 8, code, o[1].reg, dst, 1,
                   0);
            byte((int)(src->e.num & 255));
        } else {
            encode(size == 2 ? 0x66 : 0, size == 8, code + 1, o[1].reg, dst,
                   0, 0);
        }
        return;
    case OP_IMUL:
        if (n == 1) {
            check_sizes(size, o, n);
            encode_ext(size, 0xf6, 5, src, 0);
            return;
        }
        if (size < 2 || dst->kind != O_REG)
            bad("invalid operand");
        check_sizes(size, o, n);
        if (src->kind != O_IMM) {
            if (n != 2)
                bad("invalid operand");
            encode(size == 2 ? 0x66 : 0, size == 8, code, dst->reg, src, 0,
                   0);
            return;
        }
        i = is_imm8(&src->e, size);
        encode(size == 2 ? 0x66 : 0, size == 8, i ? 0x6b : 0x69, dst->reg,
               &o[1], i ? 1 : size > 4 ? 4 : size, 0);
        if (i)
            byte((int)(src->e.num & 255));
        else
            immediate(&src->e, size);
        return;
    case OP_PUSH:
    case OP_POP:
        if (src->kind == O_REG) {
            if (src->cls == R_SEG && src->reg > 3) {
                byte(0x0f);
                byte((src->reg == 4 ? 0xa0 : 0xa8) + (op->kind == OP_POP));
                return;
            }
            if (src->cls != R_Q)
                bad("invalid operand");
            if (src->reg & 8)
                byte(0x41);
            byte((op->kind == OP_PUSH ? 0x50 : 0x58) + (src->reg & 7));
        } else if (src->kind == O_MEM) {
            encode(0, 0, op->kind == OP_PUSH ? 0xff : 0x8f,
                   op->kind == OP_PUSH ? 6 : 0, src, 0, 0);
        } else if (op->kind == OP_PUSH) {
            i = is_imm8(&src->e, 8);
            byte(i ? 0x6a : 0x68);
            if (i)
                byte((int)(src->e.num & 255));
            else
                immediate(&src->e, 8);
        } else {
            bad("invalid operand");
        }
        return;
    case OP_CALL:
        if (src->star || src->kind == O_REG) {
            indirect(2, src);
            return;
        }
        if (!src->e.sym || src->base >= 0)
            bad("invalid call target");
        byte(0xe8);
        fixup(R_X86_64_PLT32, &src->e, -4);
        bytes(0, 4);
        return;
    case OP_JMP:
        if (src->star || src->kind == O_REG)
            indirect(4, src);
        else
            branch_op(JMP, src);
        return;
    case OP_JCC:
        branch_op(op->ext, src);
        return;
    case OP_SETCC:
        check_sizes(1, src, 1);
        encode(0, 0, code, 0, src, 0, 0);
        return;
    case OP_RM:
        if (dst->kind != O_REG)
            bad("invalid operand");
        check_sizes(size, o, n);
        if (op->ext) {
            if (size == 2)
                byte(0x66);
            encode(op->ext, size == 8, code, dst->reg, src, 0, 0);
            return;
        }
        encode(size == 2 ? 0x66 : 0, size == 8, code, dst->reg, src, 0, 0);
        return;
    case OP_EXTEND:
        if (dst->kind != O_REG)
            bad("invalid operand");
        check_sizes(size, dst, 1);
        check_sizes(op->ext, src, 1);
        encode(size == 2 ? 0x66 : 0, size == 8, code, dst->reg, src, 0, 0);
        return;
    case OP_BT:
        if (src->kind == O_IMM) {
            encode(size == 2 ? 0x66 : 0, size == 8, 0x0fba, op->ext, dst, 1,
                   0);
            byte((int)(src->e.num & 255));
        } else {
            check_sizes(size, o, n);
            encode(size == 2 ? 0x66 : 0, size == 8, code, src->reg, dst, 0,
                   0);
        }
        return;
    case OP_XADD:
        if (size == 0 && src->kind == O_REG)
            size = class_size(src->cls);
        if (src->kind != O_REG)
            bad("invalid operand");
        check_sizes(size, o, n);
        encode_int(size, code, src, dst, 0);
        return;
    case OP_BSWAP:
        size = src->kind == O_REG ? class_size(src->cls) : 0;
        if (size < 4)
            bad("invalid operand");
        i = (size == 8 ? 0x48 : 0) | (src->reg & 8 ? 0x41 : 0);
        if (i)
            byte(i);
        opcode(code + (src->reg & 7));
        return;
    case OP_IN: case OP_OUT:
        if (op->kind == OP_OUT) {
            src = &o[1];
            dst = &o[0];
        }
        size = dst->kind == O_REG && dst->reg == 0 ? class_size(dst->cls)
            : 0;
        if (size == 0 || size == 8 || (op->size && op->size != size)
            || !(src->kind == O_IMM || (src->kind == O_REG
                                        && src->cls == R_W && src->reg == 2)))
            bad("a port is in %dx or a constant, its value in %al, %ax or "
                "%eax");
        if (size == 2)
            byte(0x66);
        byte(code + (size > 1) + (src->kind == O_REG ? 8 : 0));
        if (src->kind == O_IMM)
            immediate(&src->e, 1);
        return;
    case OP_INT:
        if (src->kind != O_IMM)
            bad("invalid operand");
        if (!src->e.sym && src->e.num == 3) {
            byte(0xcc);
            return;
        }
        byte(code);
        immediate(&src->e, 1);
        return;
    case OP_ONE:
        size = src->kind == O_REG ? class_size(src->cls) : 0;
        encode(size == 2 && op->ext > 5 ? 0x66 : 0, op->prefix || size == 8,
               code, op->ext, src, 0, 0);
        return;
    case OP_PSHIFT:
        if (dst->kind != O_REG || dst->cls != R_X)
            bad("invalid operand");
        if (src->kind == O_IMM) {
            encode(0x66, 0, op->size, op->ext, dst, 1, 0);
            immediate(&src->e, 1);
        } else {
            if (!code || (src->kind == O_REG && src->cls != R_X))
                bad("invalid operand");
            encode(0x66, 0, code, dst->reg, src, 0, 0);
        }
        return;
    case OP_EXTRACT:
        if (src->kind != O_IMM || o[1].kind != O_REG || o[1].cls != R_X
            || dst->kind != O_REG || dst->cls != R_L)
            bad("invalid operand");
        encode(0x66, 0, code, dst->reg, &o[1], 1, 0);
        immediate(&src->e, 1);
        return;
    case OP_INSERT:
        if (src->kind != O_IMM || dst->kind != O_REG || dst->cls != R_X)
            bad("invalid operand");
        check_sizes(size, &o[1], 1);
        encode(0x66, size == 8, code, dst->reg, &o[1], 1, 0);
        immediate(&src->e, 1);
        return;
    case OP_XCHG:
        check_sizes(size, o, n);
        if (size > 1 && src->kind == O_REG && dst->kind == O_REG
            && (src->reg == 0 || dst->reg == 0)
            && !(size == 4 && src->reg == dst->reg)) {
            i = src->reg + dst->reg;  /* the other one */
            if (size == 2)
                byte(0x66);
            if (i > 7 || (size == 8 && i > 0))
                byte((size == 8 ? 0x48 : 0x40) | (i > 7));
            byte(0x90 + (i & 7));
            return;
        }
        if (src->kind == O_REG)
            encode_int(size, code, src, dst, 0);
        else
            encode_int(size, code, dst, src, 0);
        return;
    case OP_PLAIN:
        if (n != 0)
            bad("instruction takes no operands");
        if (code >> 8 == 0x66) {
            byte(0x66);
            code &= 255;
        }
        if (repeat)
            byte(repeat);
        repeat = 0;
        opcode(code);
        return;
    case OP_SSE:
    case OP_CMPSSE:
        if (dst->kind != O_REG || dst->cls != R_X
            || (src->kind == O_REG && src->cls != R_X))
            bad("invalid operand");
        encode(op->prefix, 0, code, dst->reg, src, op->kind == OP_CMPSSE,
               0);
        if (op->kind == OP_CMPSSE)
            byte(op->ext);
        return;
    case OP_SSEIMM:
        if (src->kind != O_IMM || dst->kind != O_REG || dst->cls != R_X)
            bad("invalid operand");
        encode(op->prefix, 0, code, dst->reg, &o[1], 1, 0);
        byte((int)(src->e.num & 255));
        return;
    case OP_SSEMOV:
        if (code && dst->kind == O_REG && dst->cls == R_X
            && (src->kind != O_REG || src->cls == R_X))
            encode(op->prefix, 0, code, dst->reg, src, 0, 0);
        else if (src->kind == O_REG && src->cls == R_X && dst->kind == O_MEM)
            encode(op->prefix, 0, op->ext, src->reg, dst, 0, 0);
        else
            bad("invalid operand");
        return;
    case OP_TOSSE:
    case OP_FROMSSE:
        r = op->kind == OP_TOSSE ? *src : *dst;
        if (size == 0)
            size = r.kind == O_REG ? class_size(r.cls) : 4;
        if (dst->kind != O_REG || (size != 4 && size != 8)
            || (r.kind == O_REG && class_size(r.cls) != size))
            bad("invalid operand");
        encode(op->prefix, size == 8, code, dst->reg, src, 0, 0);
        return;
    case OP_MOVD:
        if (dst->kind == O_REG && dst->cls == R_X)
            encode(0x66, src->kind == O_REG && src->cls == R_Q, 0x0f6e,
                   dst->reg, src, 0, 0);
        else if (src->kind == O_REG && src->cls == R_X)
            encode(0x66, dst->kind == O_REG && dst->cls == R_Q, 0x0f7e,
                   src->reg, dst, 0, 0);
        else
            bad("invalid operand");
        return;
    case OP_MOVMSK:
        if (dst->kind != O_REG || src->kind != O_REG || src->cls != R_X)
            bad("invalid operand");
        encode(op->prefix, 0, code, dst->reg, src, 0, 0);
        return;
    case OP_FSTSW:
        if (src->kind == O_REG) {
            if (src->cls != R_W || src->reg != 0)
                bad("invalid operand");
            opcode(0xdfe0);
            return;
        }
        /* fall through */
    case OP_FMEM:
        if (src->kind != O_MEM)
            bad("invalid operand");
        encode(0, 0, code, op->ext, src, 0, 0);
        return;
    case OP_FREG:
        i = 1;
        if (n > 0) {
            if (src->kind != O_REG || src->cls != R_ST)
                bad("invalid operand");
            i = src->reg;
        }
        opcode(code + i);
        return;
    case OP_FARITH:
        for (i = 0; i < n; i++)
            if (o[i].kind != O_REG || o[i].cls != R_ST)
                bad("invalid operand");
        if (n == 0)
            bad("invalid operand");
        if (n == 1 || dst->reg == 0)
            opcode(0xd800 + code + src->reg);
        else if (src->reg == 0)
            opcode(0xdc00 + code + dst->reg);
        else
            bad("invalid operand");
        return;
    case OP_FARITHP:
        for (i = 0; i < n; i++)
            if (o[i].kind != O_REG || o[i].cls != R_ST)
                bad("invalid operand");
        opcode(code + (n == 0 ? 1 : dst->reg));
        return;
    }
}

/* ---- directives ---- */

static void put(Buf *b, unsigned long v, int n)
{
    while (n-- > 0) {
        buf_putc(b, (int)(v & 255));
        v >>= 8;
    }
}

/* n bytes between instructions, which do nothing: as few instructions as
 * possible, for they may be on the way into a loop. */
static void pad_text(Buf *b, long n)
{
    static const unsigned char nops[9][9] = {
        {0x90},
        {0x66, 0x90},
        {0x0f, 0x1f, 0x00},
        {0x0f, 0x1f, 0x40, 0x00},
        {0x0f, 0x1f, 0x44, 0x00, 0x00},
        {0x66, 0x0f, 0x1f, 0x44, 0x00, 0x00},
        {0x0f, 0x1f, 0x80, 0x00, 0x00, 0x00, 0x00},
        {0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00}
    };
    int k, i;

    for (; n > 0; n -= k) {
        k = n < 9 ? (int)n : 9;
        for (i = 0; i < k; i++)
            buf_putc(b, nops[k - 1][i]);
    }
}

static void align_to(long n, int text)
{
    Entry *i;

    if (n <= 0 || (n & (n - 1)) || n > 4096)
        bad("invalid alignment");
    if (n > cur->align)
        cur->align = n;
    if (cur->nitems == 0) {           /* the position is already final */
        n = (n - cur->pos % n) % n;
        if (cur->type != SHT_NOBITS && text)
            pad_text(&cur->data, n);
        else if (cur->type != SHT_NOBITS)
            put(&cur->data, 0, (int)n);
        cur->pos += n;
        return;
    }
    i = item(ALIGN);
    i->num = n;
}

static void data_values(int size)
{
    Expr e;

    do {
        expr(&e);
        if (e.sym || e.minus) {
            if (e.minus)
                fixup(size == 8 ? -8 : size == 4 ? -4 : -2, &e, 0);
            else if (size < 4)
                bad("invalid data");
            else
                fixup(e.dtpoff ? R_X86_64_DTPOFF64
                      : size == 8 ? R_X86_64_64 : e.tpoff ? R_X86_64_TPOFF32
                      : R_X86_64_32, &e, 0);
            bytes(0, size);
        } else {
            bytes((unsigned long)e.num, size);
        }
        blanks();
    } while (*p == ',' && p++);
}

static void double_values(int size)
{
    double d;
    float f;
    char b[8];
    char *end;
    int i;

    do {
        blanks();
        d = strtod(p, &end);
        if (end == p)
            bad("expected a number");
        p = end;
        f = (float)d;
        if (size == 4)
            memcpy(b, &f, 4);
        else
            memcpy(b, &d, 8);
        for (i = 0; i < size; i++)
            byte(b[i] & 255);
        blanks();
    } while (*p == ',' && p++);
}

static void string_values(int zero)
{
    int c, i;

    do {
        blanks();
        if (*p++ != '"')
            bad("expected a string");
        while (*p && *p != '"') {
            c = *p++;
            if (c == '\\') {
                c = *p++;
                if (c >= '0' && c <= '7') {
                    c -= '0';
                    for (i = 0; i < 2 && *p >= '0' && *p <= '7'; i++)
                        c = c * 8 + *p++ - '0';
                } else {
                    switch (c) {
                    case 'n': c = '\n'; break;
                    case 't': c = '\t'; break;
                    case 'r': c = '\r'; break;
                    case 'b': c = '\b'; break;
                    case 'f': c = '\f'; break;
                    }
                }
            }
            byte(c & 255);
        }
        if (*p++ != '"')
            bad("unterminated string");
        if (zero)
            byte(0);
        blanks();
    } while (*p == ',' && p++);
}

static void section_directive(void)
{
    Name *name;
    long flags;
    int type;
    const char *s;

    blanks();
    s = p;
    while (*p && *p != ',' && *p != ' ' && *p != '\t')
        p++;
    name = intern(s, (size_t)(p - s));
    s = name->s;
    flags = 0;
    type = SHT_PROGBITS;
    if (strncmp(s, ".text", 5) == 0)
        flags = SHF_ALLOC | SHF_EXECINSTR;
    else if (strncmp(s, ".rodata", 7) == 0)
        flags = SHF_ALLOC;
    else if (strncmp(s, ".data", 5) == 0)
        flags = SHF_ALLOC | SHF_WRITE;
    else if (strncmp(s, ".bss", 4) == 0) {
        flags = SHF_ALLOC | SHF_WRITE;
        type = SHT_NOBITS;
    } else if (strcmp(s, ".tdata") == 0 || strcmp(s, ".tbss") == 0) {
        flags = SHF_ALLOC | SHF_WRITE | SHF_TLS;
        type = s[2] == 'b' ? SHT_NOBITS : SHT_PROGBITS;
    }
    blanks();
    if (*p == ',') {
        p++;
        blanks();
        if (*p++ != '"')
            bad("expected section flags");
        for (flags = 0; *p && *p != '"'; p++)
            switch (*p) {
            case 'a': flags |= SHF_ALLOC; break;
            case 'w': flags |= SHF_WRITE; break;
            case 'x': flags |= SHF_EXECINSTR; break;
            case 'T': flags |= SHF_TLS; break;
            default: bad("unsupported section flag");
            }
        if (*p)
            p++;
        blanks();
        if (*p == ',') {
            p++;
            blanks();
            if (strncmp(p, "@nobits", 7) == 0)
                type = SHT_NOBITS;
            else if (strncmp(p, "@progbits", 9) != 0)
                bad("unsupported section type");
            while (*p == '@' || is_symbol_char(*p))
                p++;
        }
    }
    use_section(name, type, flags);
}

static void comma(void)
{
    blanks();
    if (*p++ != ',')
        bad("expected ','");
    blanks();
}

static void directive(const char *d)
{
    AsmSym *s;
    Expr e;
    long n;

    if (strcmp(d, ".text") == 0) {
        use_section(intern_str(d), SHT_PROGBITS, SHF_ALLOC | SHF_EXECINSTR);
    } else if (strcmp(d, ".data") == 0) {
        use_section(intern_str(d), SHT_PROGBITS, SHF_ALLOC | SHF_WRITE);
    } else if (strcmp(d, ".bss") == 0) {
        use_section(intern_str(d), SHT_NOBITS, SHF_ALLOC | SHF_WRITE);
    } else if (strcmp(d, ".section") == 0) {
        section_directive();
    } else if (strcmp(d, ".globl") == 0 || strcmp(d, ".global") == 0) {
        blanks();
        symbol(word())->global = 1;
    } else if (strcmp(d, ".weak") == 0) {
        blanks();
        symbol(word())->weak = 1;
    } else if (strcmp(d, ".hidden") == 0) {
        blanks();
        symbol(word())->hidden = 1;
    } else if (strcmp(d, ".local") == 0) {
        blanks();
        symbol(word());
    } else if (strcmp(d, ".comm") == 0) {
        blanks();
        s = symbol(word());
        comma();
        s->common = constant();
        s->common_align = 8;
        s->global = 1;
        blanks();
        if (*p == ',') {
            p++;
            s->common_align = constant();
        }
    } else if (strcmp(d, ".type") == 0) {
        blanks();
        s = symbol(word());
        comma();
        if (*p == '@' || *p == '%')
            p++;
        d = word()->s;
        s->type = strcmp(d, "function") == 0 ? STT_FUNC
            : strcmp(d, "object") == 0 ? STT_OBJECT : STT_NOTYPE;
    } else if (strcmp(d, ".size") == 0) {
        blanks();
        s = symbol(word());
        comma();
        expr(&e);
        if (e.minus ? e.minus != s || !e.sym : e.sym != NULL)
            bad("unsupported size expression");
        s->size_end = e.sym;
        s->size = e.num;
    } else if (strcmp(d, ".align") == 0 || strcmp(d, ".balign") == 0) {
        align_to(constant(), (cur->flags & SHF_EXECINSTR) != 0);
    } else if (strcmp(d, ".p2align") == 0) {
        align_to(1L << constant(), (cur->flags & SHF_EXECINSTR) != 0);
    } else if (strcmp(d, ".byte") == 0) {
        data_values(1);
    } else if (strcmp(d, ".word") == 0 || strcmp(d, ".short") == 0
               || strcmp(d, ".value") == 0) {
        data_values(2);
    } else if (strcmp(d, ".long") == 0 || strcmp(d, ".int") == 0) {
        data_values(4);
    } else if (strcmp(d, ".quad") == 0) {
        data_values(8);
    } else if (strcmp(d, ".double") == 0) {
        double_values(8);
    } else if (strcmp(d, ".float") == 0) {
        double_values(4);
    } else if (strcmp(d, ".zero") == 0 || strcmp(d, ".skip") == 0
               || strcmp(d, ".space") == 0) {
        n = constant();
        if (n < 0)
            bad("invalid size");
        if (cur->type == SHT_NOBITS)
            cur->pos += n;
        else
            while (n-- > 0)
                byte(0);
    } else if (strcmp(d, ".ascii") == 0) {
        string_values(0);
    } else if (strcmp(d, ".asciz") == 0 || strcmp(d, ".string") == 0) {
        string_values(1);
    } else if (strcmp(d, ".file") == 0 || strcmp(d, ".ident") == 0) {
        p += strlen(p);
    } else {
        fatal_at(&here, "unknown directive '%s'", d);
    }
}

static void statement(void)
{
    Name *w;
    Operand o[3];
    int n;

    for (;;) {
        blanks();
        if (!*p)
            return;
        if (is_digit(*p) && p[1] == ':') {
            n = *p - '0';
            define_label(symbol(numbered_label(n, ++numbered[n])));
            p += 2;
            continue;
        }
        w = word();
        if (*p != ':')
            break;
        p++;
        define_label(symbol(w));
    }
    if (w->s[0] == '.') {
        directive(w->s);
    } else {
        if (!w->op)
            fatal_at(&here, "unknown instruction '%s'", w->s);
        if (w->op->kind == OP_PREFIX) {
            blanks();
            if (!*p) {
                byte(w->op->code);    /* the instruction follows */
                return;
            }
            repeat = w->op->code;
            statement();
            if (repeat)
                bad("a prefix that this instruction cannot have");
            return;
        }
        n = 0;
        blanks();
        while (*p) {
            if (n == 3)
                bad("too many operands");
            operand(&o[n++]);
            blanks();
            if (*p != ',')
                break;
            p++;
        }
        instruction(w->op, o, n);
    }
    blanks();
    if (*p)
        bad("unexpected text");
}

/* ---- layout and output ---- */

static int is_global(const AsmSym *s)
{
    return s->global || s->weak;
}

static long final(const Section *s, long pos, int items)
{
    return pos + (s->before ? s->before[items] : 0);
}

/* Choose the shortest branches: start with all of them short and lengthen
 * those that do not reach, until nothing changes. */
static void layout(Section *s)
{
    int i, changed;
    long at, d;
    Entry *it;

    if (s->nitems == 0) {
        s->final_size = s->pos;
        return;
    }
    s->before = xalloc((size_t)(s->nitems + 1) * sizeof *s->before);
    for (i = 0; i < s->nitems; i++) {
        it = &s->item[i];
        if (it->cc == ALIGN)
            continue;
        it->reloc = it->target->sec != s || it->target->weak;
        it->size = !it->reloc ? 2 : it->cc == JMP ? 5 : 6;
    }
    do {
        changed = 0;
        at = 0;
        for (i = 0; i < s->nitems; i++) {
            it = &s->item[i];
            s->before[i] = at;
            if (it->cc == ALIGN)
                it->size = (int)(-(it->pos + at) & (it->num - 1));
            at += it->size;
        }
        s->before[i] = at;
        for (i = 0; i < s->nitems; i++) {
            it = &s->item[i];
            if (it->cc == ALIGN || it->size != 2)
                continue;
            d = final(s, it->target->pos, it->target->items) + it->num
                - (it->pos + s->before[i] + 2);
            if (!fits8(d)) {
                it->size = it->cc == JMP ? 5 : 6;
                changed = 1;
            }
        }
    } while (changed);
    s->final_size = s->pos + at;
}

static void patch(char *q, unsigned long v, int n)
{
    while (n-- > 0) {
        *q++ = (char)(v & 255);
        v >>= 8;
    }
}

/* What is at `at` refers to t in the same section, and needs no relocation.
 * One that does nothing tells the linker which functions use which. */
static void note_reference(Section *s, long at, const AsmSym *t)
{
    if (t->name->s[0] == '.' || (t->name->s[0] >= '0'
                                 && t->name->s[0] <= '9'))
        return;
    put(&s->rela, (unsigned long)at, 8);
    put(&s->rela, (unsigned long)R_X86_64_NONE
        | (unsigned long)s->index << 32, 8);
    put(&s->rela, (unsigned long)t->value, 8);
}

/* Resolve a reference at `at` or add a relocation for it. */
static void resolve(Section *s, long at, int type, const Expr *e)
{
    long v;
    int size, pcrel;
    AsmSym *t;

    t = e->sym;
    pcrel = type == R_X86_64_PC32 || type == R_X86_64_PLT32;
    size = type == R_X86_64_64 ? 8 : 4;
    if (type < 0) {                   /* a difference */
        size = -type;
        if (!t || !t->defined || !e->minus->defined
            || t->sec != e->minus->sec)
            fatal_at(&here, "cannot compute a symbol difference");
        patch(s->data.p + at,
              (unsigned long)(t->value - e->minus->value + e->num), size);
        return;
    }
    if (pcrel && t->sec == s && !is_global(t)) {
        v = t->value + e->num - at;
        patch(s->data.p + at, (unsigned long)v, 4);
        note_reference(s, at, t);
        return;
    }
    put(&s->rela, (unsigned long)at, 8);
    if (t->defined && !is_global(t)) {
        if (type == R_X86_64_PLT32)
            type = R_X86_64_PC32;
        put(&s->rela, (unsigned long)type | (unsigned long)t->sec->index
            << 32, 8);
        put(&s->rela, (unsigned long)(t->value + e->num), 8);
    } else {
        put(&s->rela, (unsigned long)type | (unsigned long)t->index << 32,
            8);
        put(&s->rela, (unsigned long)e->num, 8);
    }
}

/* Merge the items into the section's bytes. */
static void finish(Section *s)
{
    Buf b;
    long from, at, at_branch;
    int i, k;
    Entry *it;
    Fix *f;
    Expr e;

    if (s->type == SHT_NOBITS)
        return;
    if (s->nitems) {
        memset(&b, 0, sizeof b);
        from = 0;
        for (i = 0; i < s->nitems; i++) {
            it = &s->item[i];
            buf_put(&b, s->data.p + from, (size_t)(it->pos - from));
            from = it->pos;
            if (it->cc == ALIGN) {
                if (s->flags & SHF_EXECINSTR)
                    pad_text(&b, it->size);
                else
                    put(&b, 0, it->size);
            } else if (it->size == 2) {
                buf_putc(&b, it->cc == JMP ? 0xeb : 0x70 + it->cc);
                buf_putc(&b, (int)((it->target->value + it->num
                                    - (long)b.len - 1) & 255));
            } else if (it->cc == JMP) {
                buf_putc(&b, 0xe9);
                put(&b, 0, 4);
            } else {
                buf_putc(&b, 0x0f);
                buf_putc(&b, 0x80 + it->cc);
                put(&b, 0, 4);
            }
        }
        buf_put(&b, s->data.p + from, (size_t)(s->pos - from));
        free(s->data.p);
        s->data = b;
    }
    /* fixups and long branches, in order of position */
    k = 0;
    for (i = 0; i <= s->nfixes; i++) {
        at = i < s->nfixes ? final(s, s->fix[i].pos, s->fix[i].items)
            : s->final_size;
        for (; k < s->nitems
             && s->before[k] + s->item[k].pos < at; k++) {
            it = &s->item[k];
            if (it->cc == ALIGN)
                continue;
            if (it->size == 2) {
                note_reference(s, it->pos + s->before[k] + 1, it->target);
                continue;
            }
            memset(&e, 0, sizeof e);
            e.sym = it->target;
            e.num = it->num - 4;
            at_branch = it->pos + s->before[k] + it->size - 4;
            if (it->reloc)
                resolve(s, at_branch, R_X86_64_PLT32, &e);
            else {
                patch(s->data.p + at_branch, (unsigned long)
                      (it->target->value + e.num - at_branch), 4);
                note_reference(s, at_branch, it->target);
            }
        }
        if (i == s->nfixes)
            break;
        f = &s->fix[i];
        resolve(s, at, f->type, &f->e);
    }
}

static void put_symbol(Buf *tab, Buf *str, AsmSym *s)
{
    long size;
    int bind, shndx;

    size = s->size;
    if (s->size_end)
        size += s->size_end->value - s->value;
    bind = s->weak ? STB_WEAK : is_global(s) ? STB_GLOBAL : STB_LOCAL;
    shndx = s->sec ? s->sec->index : s->common ? SHN_COMMON : SHN_UNDEF;
    put(tab, str->len, 4);
    buf_put(str, s->name->s, (size_t)s->name->len + 1);
    buf_putc(tab, bind << 4 | (s->is_tls || (s->sec && s->sec->flags
                                              & SHF_TLS) ? STT_TLS : s->type));
    buf_putc(tab, s->hidden ? STV_HIDDEN : 0);
    put(tab, (unsigned long)shndx, 2);
    put(tab, (unsigned long)(s->common ? s->common_align : s->value), 8);
    put(tab, (unsigned long)(s->common ? s->common : size), 8);
}

typedef struct Header {
    unsigned long name, type, flags, offset, size, link, info, align, entry;
} Header;

static void put_header(Buf *b, const Header *h)
{
    put(b, h->name, 4);
    put(b, h->type, 4);
    put(b, h->flags, 8);
    put(b, 0, 8);
    put(b, h->offset, 8);
    put(b, h->size, 8);
    put(b, h->link, 4);
    put(b, h->info, 4);
    put(b, h->align, 8);
    put(b, h->entry, 8);
}

static unsigned long add_name(Buf *b, const char *prefix, const char *s)
{
    unsigned long at;

    at = b->len;
    buf_puts(b, prefix);
    buf_put(b, s, strlen(s) + 1);
    return at;
}

static void pad_to(Buf *b, size_t n)
{
    while (b->len % n)
        buf_putc(b, 0);
}

static int is_temporary(const AsmSym *s)
{
    return s->name->s[0] == '.' && s->name->s[1] == 'L';
}

static void write_object(Buf *out)
{
    Section *s;
    AsmSym *y;
    Buf symtab, strtab, names, headers;
    Header h;
    int nsec, nsym, locals, i;

    nsec = 1;
    for (s = sections; s; s = s->next)
        s->index = nsec++;            /* also its symbol's index */
    memset(&symtab, 0, sizeof symtab);
    memset(&strtab, 0, sizeof strtab);
    memset(&names, 0, sizeof names);
    memset(&headers, 0, sizeof headers);
    buf_putc(&strtab, 0);
    buf_putc(&names, 0);
    for (i = 0; i < 24; i++)
        buf_putc(&symtab, 0);
    for (s = sections; s; s = s->next) {
        put(&symtab, 0, 4);
        put(&symtab, STT_SECTION, 2);
        put(&symtab, (unsigned long)s->index, 2);
        put(&symtab, 0, 8);
        put(&symtab, 0, 8);
        layout(s);
    }
    nsym = nsec;
    for (y = syms; y; y = y->next)
        if (y->defined)
            y->value = final(y->sec, y->pos, y->items);
    for (s = sections; s; s = s->next) {
        /* anonymous symbols for "." are not in the list */
        for (i = 0; i < s->nfixes; i++) {
            y = s->fix[i].e.sym;
            if (y && y->defined)
                y->value = final(y->sec, y->pos, y->items);
            y = s->fix[i].e.minus;
            if (y && y->defined)
                y->value = final(y->sec, y->pos, y->items);
        }
        for (i = 0; i < s->nitems; i++) {
            y = s->item[i].target;
            if (y && y->defined)
                y->value = final(y->sec, y->pos, y->items);
        }
    }
    for (y = syms; y; y = y->next) {
        if (y->size_end)
            y->size_end->value = final(y->size_end->sec, y->size_end->pos,
                                       y->size_end->items);
        if (!y->defined && is_temporary(y))
            fatal_at(&here, "label '%s' is not defined", y->name->s);
        if (is_global(y) || !y->defined || is_temporary(y))
            continue;
        y->index = nsym++;
        put_symbol(&symtab, &strtab, y);
    }
    locals = nsym;
    for (y = syms; y; y = y->next)
        if ((is_global(y) || !y->defined) && !is_temporary(y)) {
            if (!y->defined && !y->weak)
                y->global = 1;
            y->index = nsym++;
            put_symbol(&symtab, &strtab, y);
        }
    for (i = 0; i < 64; i++)
        buf_putc(out, 0);
    for (i = 0; i < 64; i++)
        buf_putc(&headers, 0);
    for (s = sections; s; s = s->next) {
        finish(s);
        pad_to(out, (size_t)s->align);
        memset(&h, 0, sizeof h);
        h.name = add_name(&names, "", s->name->s);
        h.type = (unsigned long)s->type;
        h.flags = (unsigned long)s->flags;
        h.offset = out->len;
        h.size = (unsigned long)s->final_size;
        h.align = (unsigned long)s->align;
        put_header(&headers, &h);
        if (s->data.len)
            buf_put(out, s->data.p, s->data.len);
    }
    i = nsec;
    for (s = sections; s; s = s->next)
        if (s->rela.len)
            i++;
    /* i is now the index of .symtab */
    for (s = sections; s; s = s->next) {
        if (s->rela.len) {
            pad_to(out, 8);
            memset(&h, 0, sizeof h);
            h.name = add_name(&names, ".rela", s->name->s);
            h.type = SHT_RELA;
            h.flags = SHF_INFO_LINK;
            h.offset = out->len;
            h.size = s->rela.len;
            h.link = (unsigned long)i;
            h.info = (unsigned long)s->index;
            h.align = 8;
            h.entry = 24;
            put_header(&headers, &h);
            buf_put(out, s->rela.p, s->rela.len);
        }
        free(s->rela.p);
        free(s->data.p);
    }
    pad_to(out, 8);
    memset(&h, 0, sizeof h);
    h.name = add_name(&names, "", ".symtab");
    h.type = SHT_SYMTAB;
    h.offset = out->len;
    h.size = symtab.len;
    h.link = (unsigned long)i + 1;
    h.info = (unsigned long)locals;
    h.align = 8;
    h.entry = 24;
    put_header(&headers, &h);
    buf_put(out, symtab.p, symtab.len);
    memset(&h, 0, sizeof h);
    h.name = add_name(&names, "", ".strtab");
    h.type = SHT_STRTAB;
    h.offset = out->len;
    h.size = strtab.len;
    h.align = 1;
    put_header(&headers, &h);
    buf_put(out, strtab.p, strtab.len);
    h.name = add_name(&names, "", ".shstrtab");
    h.offset = out->len;
    h.size = names.len;
    put_header(&headers, &h);
    buf_put(out, names.p, names.len);
    pad_to(out, 8);
    memcpy(out->p, "\177ELF\2\1\1", 7);
    patch(out->p + 16, ET_REL, 2);
    patch(out->p + 18, EM_X86_64, 2);
    patch(out->p + 20, 1, 4);
    patch(out->p + 40, out->len, 8);
    patch(out->p + 52, 64, 2);
    patch(out->p + 58, 64, 2);
    patch(out->p + 60, (unsigned long)i + 3, 2);
    patch(out->p + 62, (unsigned long)i + 2, 2);
    buf_put(out, headers.p, headers.len);
    free(symtab.p);
    free(strtab.p);
    free(names.p);
    free(headers.p);
}

/* Assemble text (NUL-terminated, modified) and append the object to out. */
void assemble(const char *file, char *text, Buf *out)
{
    AsmSym *y;
    char *line, *q, *next;
    int quote, more, lines;

    if (!initialized) {
        init();
        initialized = 1;
    }
    memset(&here, 0, sizeof here);
    here.file = file;
    here.line = lines = 1;
    memset(numbered, 0, sizeof numbered);
    sections = NULL;
    sections_end = &sections;
    nsections = 0;
    run++;
    syms = NULL;
    syms_end = &syms;
    directive(".data");
    directive(".bss");
    directive(".text");
    for (line = text; *line; line = next) {
        if (line[0] == '#' && line[1] == ' ' && is_digit(line[2])) {
            /* # LINE "FILE": where the next line comes from */
            here.line = (int)strtol(line + 2, &q, 10);
            here.file = q += 2;
            line = strchr(q, '\n');
            line[-1] = 0;
            next = line + 1;
            lines++;
            continue;
        }
        /* a statement ends at a newline, ';' or comment */
        quote = 0;
        for (q = line; *q && *q != '\n'; q++) {
            if (*q == '\\' && quote && q[1])
                q++;
            else if (*q == '"')
                quote = !quote;
            else if (!quote && (*q == '#' || *q == ';'))
                break;
        }
        more = *q == ';';
        next = q;
        if (*q == '#')
            while (*next && *next != '\n')
                next++;
        if (*next)
            next++;
        *q = 0;
        p = line;
        statement();
        if (more)
            continue;
        here.file = file;
        here.line = ++lines;
    }
    write_object(out);
    for (y = syms; y; y = y->next)
        y->name->asym = NULL;
}
