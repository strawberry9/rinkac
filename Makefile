# RinkaC - C89 with CobaltC's modules, for x86-64 Linux
#
# HOSTCC, any C89 compiler, builds the compiler.  The library is RinkaC source,
# compiled by the compiler itself, which also has its own assembler and linker.
HOSTCC = gcc
HOSTCFLAGS = -std=c89 -pedantic -Wall -Wextra -Wno-missing-field-initializers -O2 -g
PREFIX = /usr/local
HOME_DIR = $(CURDIR)/build

SRCS = main util lex module type expr conditions wide vector machine format library parse flow blocks \
	debug gen ir opt x86 as ld
HDRS = src/cc.h src/ir.h src/elf.h
STD = $(shell find std -name '*.rkc' | LC_ALL=C sort)
ASM = $(filter-out std/asm/start.s,$(sort $(wildcard std/asm/*.s)))
OBJS = $(STD:std/%.rkc=build/obj/%.o) $(ASM:std/%.s=build/obj/%.o)

FMT = $(wildcard fmt/*.rkc)
BIND = $(wildcard bind/*.rkc)
PORT = $(wildcard port/*.rkc) $(filter-out fmt/main.rkc,$(FMT))

all: build/rinkac build/lib/libstd.a build/lib/libtext.a build/lib/start.o \
	build/std build/rinkafmt build/rinkabind build/rinkaport

build/rinkac: $(SRCS:%=build/cc/%.o)
	$(HOSTCC) -o $@ $^

build/cc/%.o: src/%.c $(HDRS) Makefile
	@mkdir -p $(@D)
	$(HOSTCC) $(HOSTCFLAGS) -c -o $@ $<

# only this file knows where the library is
MAIN = $(HOSTCC) $(HOSTCFLAGS) -DSTD_DIR='"$(1)/std"' \
	-DLIBRARY_DIR='"$(1)/lib"' -c -o $@ $<

build/cc/main.o: src/main.c $(HDRS) Makefile
	@mkdir -p $(@D)
	$(call MAIN,$(HOME_DIR))

build/rinkac-ar: src/ar.c
	@mkdir -p build
	$(HOSTCC) $(HOSTCFLAGS) -o $@ src/ar.c

# the compiler looks for std next to its library
build/std: | build/rinkac
	ln -sfn ../std $@

# ---- std ----

# A module's object depends on the declarations of the others.
build/obj/%.o: std/%.rkc build/rinkac $(STD) | build/std
	@mkdir -p $(@D)
	build/rinkac --std-object $(<:std/%=%) -o $@

build/obj/%.o: std/%.s build/rinkac
	@mkdir -p $(@D)
	build/rinkac -c -o $@ $<

build/lib/start.o: std/asm/start.s build/rinkac
	@mkdir -p $(@D)
	build/rinkac -c -o $@ $<

build/lib/libstd.a: $(OBJS) build/rinkac-ar
	@mkdir -p $(@D)
	rm -f $@
	build/rinkac-ar $@ $(OBJS)

# What the compiler itself calls, for programs that are linked with glibc, by
# any linker: these objects have no list of lines, whose addresses are absolute.
TEXT = $(addprefix build/text/,runtime/digits.o runtime/shortest.o \
	runtime/search.o runtime/utf8.o runtime/names.o runtime/bounds.o \
	runtime/tests.o runtime/sys.o runtime/wide.o \
	stdc/math/classes.o posix/files/sets.o posix/fs/modes.o \
	posix/process/results.o posix/process/processors.o \
	rinka/memory/lists.o rinka/memory/arenas.o \
	rinka/text/builder.o rinka/text/slices.o rinka/text/parsing.o \
	rinka/text/unicode.o rinka/io.o rinka/numbers.o \
	rinka/collections.o) build/obj/asm/syscall.o

build/text/%.o: std/%.rkc build/rinkac $(STD) | build/std
	@mkdir -p $(@D)
	build/rinkac -glibc --std-object $(<:std/%=%) -o $@

build/lib/libtext.a: $(TEXT) build/rinkac-ar
	@mkdir -p $(@D)
	rm -f $@
	build/rinkac-ar $@ $(TEXT)

# ---- the formatter ----

build/rinkafmt: $(FMT) build/rinkac build/lib/libstd.a build/lib/start.o | build/std
	build/rinkac -o $@ fmt/main.rkc

build/rinkabind: $(BIND) build/rinkac build/lib/libstd.a build/lib/start.o \
	| build/std
	build/rinkac -o $@ bind/main.rkc

build/rinkaport: $(PORT) build/rinkac build/lib/libstd.a build/lib/start.o \
	| build/std
	build/rinkac -o $@ port/main.rkc

# lay out all RinkaC source here but the tests
format: build/rinkafmt
	build/rinkafmt std showcase fmt bind port

# ---- the rest ----

# tests/ is not part of the public repository
check: all $(if $(wildcard tests/run.sh),suite)
	showcase/run_all.sh
	book/check.sh

suite: all
	tests/run.sh
	tests/run.sh --flags -O0 run/ lib/ modules/
	tests/run.sh --flags -glibc run/ lib/ modules/
	tests/tools.sh

# the compiler that is installed looks for std in PREFIX
build/install/main.o: src/main.c FORCE
	@mkdir -p $(@D)
	$(call MAIN,$(PREFIX)/lib/rinkac)

build/install/rinkac: build/install/main.o $(filter-out %/main.o,$(SRCS:%=build/cc/%.o))
	$(HOSTCC) -o $@ $^

install: all build/install/rinkac
	mkdir -p $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(PREFIX)/lib/rinkac/lib
	cp build/install/rinkac $(DESTDIR)$(PREFIX)/bin/rinkac
	cp build/rinkafmt $(DESTDIR)$(PREFIX)/bin/rinkafmt
	cp build/rinkabind $(DESTDIR)$(PREFIX)/bin/rinkabind
	cp build/rinkaport $(DESTDIR)$(PREFIX)/bin/rinkaport
	cp build/lib/libstd.a build/lib/libtext.a build/lib/start.o $(DESTDIR)$(PREFIX)/lib/rinkac/lib
	rm -rf $(DESTDIR)$(PREFIX)/lib/rinkac/std
	cp -R std $(DESTDIR)$(PREFIX)/lib/rinkac/std

uninstall:
	rm -rf $(DESTDIR)$(PREFIX)/bin/rinkac $(DESTDIR)$(PREFIX)/lib/rinkac
	rm -f $(DESTDIR)$(PREFIX)/bin/rinkafmt
	rm -f $(DESTDIR)$(PREFIX)/bin/rinkabind
	rm -f $(DESTDIR)$(PREFIX)/bin/rinkaport

clean:
	rm -rf build

FORCE:

.PHONY: all check suite format install uninstall clean FORCE
