# Dioptase C Compiler

[![CI](https://github.com/b-Rocks2718/Dioptase-C-Compiler/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/b-Rocks2718/Dioptase-C-Compiler/actions/workflows/ci.yml)

My implementation of of the compiler described in [Writing a C Compiler](https://nostarch.com/writing-c-compiler) by Nora Sandler. Targets the [Dioptase architecture](https://github.com/b-Rocks2718/Dioptase) and relies on the [Dioptase assembler](). The generated machine code can be run with the [Dioptase emulator]().

## Usage

Build with:

```sh
make all
```

This produces `build/debug/bcc`. You can also build an optimized binary with `make release` (writes `build/release/bcc`).

Run the compiler with:

```sh
./build/debug/bcc -flags path_to_file.c
```

Accepted flags:

```text
-preprocess           print preprocessed output
-tokens               print the token stream
-ast                  print the parsed AST
-idents               print the AST after identifier resolution
-labels               print the AST after loop/switch/goto labeling
-types                print the symbol table and AST after typechecking
-tac                  print the generated TAC
-cfg                  print the control-flow graph of each function
-cg                   print the translation unit's function call graph
-asm                  print the intermediate assembly IR (before machine code generation)
-interp               run the TAC interpreter and print the result
-s                    emit assembly instead of assembling to hex
-bin                  pass -bin to the assembler to emit a raw binary output
-kernel               compile for the kernel image and pass -kernel to the assembler
-far-data             reach globals up to 2 MiB away instead of 1 MiB, with one more instruction per access
-crt <dir>            use CRT sources from <dir> for user-mode links
-g                    include debug info
-o <file>             set the output file path (defaults to a.hex, a.bin with -bin, or a.s with -s)
-DNAME[=value]        define a preprocessor macro (repeatable)
```

Flags can be combined to dump multiple stages. Without `-s`, the compiler exits
after the latest requested diagnostic stage. With `-s`, it prints the requested
diagnostics and also writes the assembly file.

### Optimization flags

Optimizations are disabled by default. The following passes are currently implemented and can be enabled independently:

```text
-constant-fold        fold constant TAC expressions and branches
-dead-code            remove unreachable TAC blocks and redundant control flow
-copy-prop            copy propagation
-common-subexpr       reuse a value already computed on the same straight-line path
-dead-store           dead-store elimination
-loop-rotate          end a loop with a copy of its test, if that is short, instead of a jump back to it
-tail-call            tail-call optimization
-inline               function inlining
-reg-alloc            register allocation
-if-convert           conditional moves for guarded copies and two-way selects; merges a jump over a jump
```

`-opt` enables every optimization

Optimization flags may be combined. For example, `bcc -constant-fold -dead-code input.c` runs both of those passes. The `make release` target only optimizes the `bcc` executable itself; it does not enable optimization of compiled C programs.

For user-mode links, `bcc` always passes `-crt <dir>` through to the assembler. Without an explicit override, it prefers the compiler-local CRT under `Dioptase-Languages/Dioptase-C-Compiler/crt` when `DIOPTASE_ROOT` is set.

## Supported Features

### Preprocessor

- `#define` with object-like and function-like macros: `#` stringizing, `##` pasting,
  variadic `...`/`__VA_ARGS__`, and the GNU `, ## __VA_ARGS__` comma elision. An
  invocation's arguments may span lines, but not a directive.
- `#undef`
- backslash-newline line continuation (`\` before LF or CRLF), anywhere in the source
- `-DNAME`, `-DNAME=value`, and `-D'NAME(params)=value'` on the command line
- `#include` (only supports `""` includes for now)
- `#ifdef`, `#ifndef`, `#else`, `#endif`
- `__FILE__`, `__LINE__` builtin macros
- comments (`//` and `/* ... */`), each replaced by one space, so a comment spanning
  lines does not end a directive

### C Subset

Supported:

- Types: `signed`/`unsigned` `int` and `short`, `void`, `char` types, arrays, functions, strings, structs, unions, enums, and pointers to these types
- Type qualifiers: `const` and `volatile` on objects, pointers, aggregates, and parameters
- Storage classes: `static`, `extern`
- Declarations: global and local variables, function declarations/definitions
  - a function declaration without a body may leave parameter names out
    (`int add(int, int);`); a definition must name every parameter
  - an array's first size may be left out when its initializer gives it:
    `int a[] = {1, 2, 3};` has three elements and `char s[] = "hi";` has three
    chars; a parameter written `T a[]` is a pointer to `T`. Each item of the
    list is one element, so the rows of `int a[][2]` must be braced
- Expressions:
  - literals: decimal and `0x` hex integers; character and string literals
    with the simple escapes, `\x` hex escapes, and octal escapes of one to
    three digits (`'\101'`, `"\033[0m"`), each limited to one byte
  - variables, assignments (`=`, compound assignments)
  - unary: `-`, `~`, `!`, `&`, `*`, `+`, pre/post `++` and `--`
  - binary: `+`, `-`, `*`, `/`, `%`, shifts, bitwise ops, boolean ops, comparisons, and member access operators  
  - ternary `?:`
  - function calls
  - `sizeof` types and expressions
  - statement expressions
- Statements: expression statements, `return`, blocks, `if`/`else`, `while`, `do`/`while`,
  `for`, `break`, `continue`, `switch`/`case`/`default`, labels and `goto`
- Attributes: just `cleanup` for now

Limitations:
- No floating-point
- No `long` or `long long` integers
- No `typedef`
- No variadic functions
- No inline assembly
- An array size must be an integer literal once macros are expanded, not an
  expression such as `2 * N`
- No incomplete array types: `extern int a[];`, a flexible array member
  (`char tail[];` at the end of a struct), and a pointer to an array without
  a size (`int (*p)[];`) must be given a size
- No brace elision in initializers (`int a[2][2] = {1, 2, 3, 4};`), no
  designated initializers, and no braces around a string that initializes a
  char array (`char s[] = {"abc"};`)

### Builtins

These functions need no declaration and compile to one instruction each. They reach instructions that no C operator maps to:

```c
int      __builtin_mulh(int a, int b);             // high 32 bits of the signed 64-bit product
unsigned __builtin_mulhu(unsigned a, unsigned b);  // high 32 bits of the unsigned 64-bit product
int      __builtin_clz(unsigned x);                // leading zero bits; 32 when x is 0
int      __builtin_ctz(unsigned x);                // trailing zero bits; 32 when x is 0
int      __builtin_popcount(unsigned x);           // number of 1 bits
```

Arguments are converted as for a declared parameter. A 16.16 fixed-point multiply, for example, is `(__builtin_mulh(a, b) << 16) | ((unsigned)(a * b) >> 16)`.

`__builtin_clz`, `__builtin_ctz`, and `__builtin_popcount` have GCC's names and signatures, so code using them also builds with a host compiler; GCC leaves a zero argument to the first two undefined, while bcc returns 32. A builtin can only be called: it has no address. If a program declares its own function with one of these names, that function is called instead.

#### Atomic builtins

```c
T    __atomic_exchange_n(T *p, T value);  // *p = value;  returns what *p held before   swpa
T    __atomic_fetch_add(T *p, T value);   // *p += value; returns what *p held before   fada
T    __atomic_load_n(T *p);               // returns *p                                 lwa
void __atomic_store_n(T *p, T value);     // *p = value                                 swa
```

Each is one instruction that accesses the word at `p` once. `T` is any type that fills one 32-bit word: `int`, `unsigned`, an enum or a pointer (for `__atomic_fetch_add` not a pointer). The machine has atomic instructions for 32-bit data only (docs/ISA.md, "Atomics"), so a pointer to anything else is a compile error that says so. `value` is converted to `T` as by assignment and the result has type `T`. The three that write reject a pointer to a `const` object.

These are GCC's names **without GCC's last argument, the memory order**. Every access is sequentially consistent, which is the only order the machine has. Code that also builds with a host compiler maps them with a macro, for example `#define __atomic_load_n(p) __atomic_load_n((p), __ATOMIC_SEQ_CST)`.

To the optimizer an atomic builtin is the call it replaces, without the call. Another thread may read or write any static object, and any object whose address has been taken, while it runs. So no value of such an object is carried across it, a store before it is not removed because of a store after it, and the builtin itself is never removed, merged with another one, or moved. That keeps `spin_lock_acquire(&lock); x = shared;` right when the lock function is inlined. What it does not cost is what a call costs: registers keep their values, a function that uses one can still be a leaf, `&object->member` and `&array[3]` become the instruction's displacement, and a result that is not used ties up no register.

A result is not used where C throws the value of the call away: the call is an expression statement, the first or third expression of a `for`, the left side of a comma or the operand of a cast to `void`, or it is the right side of a comma that stands in one of these places. That holds without `-opt` too. With `-opt` a result that is assigned and never read is not used either.

#### Privileged builtins

With `-kernel` the instructions of docs/ISA.md, "Privileged Instructions", are builtins too. Without `-kernel` a call to one is a compile error, because the instruction raises an exception in user mode. With `-interp` it is one as well, because the TAC interpreter has no control registers, no TLB and no other cores.

```c
unsigned __builtin_crmv_read(cr);          // control register cr                           crmv rA, crN
unsigned __builtin_crmv_write(cr, value);  // cr = value; returns what cr held before       crmv crN, rB
unsigned __builtin_crmv_read_r31(void);    // r31 itself                                    crmv rA, r31
void     __builtin_crmv_write_r31(value);  // r31 itself = value                            crmv r31, rB
unsigned __builtin_tlbr(vaddr);            // the TLB entry for vaddr, 0 if there is none   tlbr rA, rB
void     __builtin_tlbw(entry, vaddr);     // map vaddr to entry                            tlbw rA, rB
void     __builtin_tlbi(vaddr);            // drop the TLB entry for vaddr                  tlbi rB
void     __builtin_tlbc(void);             // drop every TLB entry                          tlbc
void     __builtin_ipi(core);              // interrupt core                                ipi n
void     __builtin_mode_sleep(void);       // sleep until an interrupt                      mode sleep
void     __builtin_mode_halt(void);        // halt until reset                              mode halt
```

`cr` and `core` are integer constant expressions, because the instruction encodes them. They are checked against docs/ISA.md: `cr` is 0 to 9 or 12 (10 and 11 are reserved), `__builtin_crmv_write` does not take the read-only registers 2 (ISR) and 9 (CID), and `core` is 0 to 3. Every other argument and every result is an `unsigned`, so a pointer needs a cast. `__builtin_tlbw` takes its arguments in the order of the instruction's operands. `eoi`, `rfe`, `ipi all` and `crmv` between two control registers have no builtin.

`__builtin_crmv_write` is `crmv rA, crN` followed by `crmv crN, rB`, two instructions between which an interrupt can arrive, like the assembly routine `mov r1, imr; mov imr, r0`. The value to write is complete before the first of the two, as an argument is before a call: a variable that lives in memory is loaded before the register is read. Where the call's value is not used, in the places listed above for the atomic builtins, it is the second instruction alone.

In kernel mode the name `r31` stands for cr8, the kernel stack pointer. `crmv` is the one instruction that reaches r31 itself, where the stack pointer of the interrupted code is, and the two `_r31` builtins are that form.

The compiler checks the number of a register, not what the register means. Writing cr8 moves the stack the function is running on, and what cr5 (FLG) holds between two statements is whatever the instructions the compiler chose left there.

To the optimizer these builtins are barriers exactly like the atomic ones, with one addition: `__builtin_crmv_read`, `__builtin_crmv_read_r31` and `__builtin_tlbr` only read, so a call whose result is not used is dropped. Two reads are never merged into one. Between two reads of cr9 the thread may have moved to another core.

### Where static objects are placed

Static objects are written to `.data`, with one exception in a user program
(a compile without `-kernel`): an object of at least 256 bytes that starts out
as zeros, because it has no initializer or one that writes only zeros, goes to
`.bss`. The assembler lays `.bss` out directly behind `.data` and stores no
bytes for it, and the program loader provides the zeros
(Dioptase-Assembler/docs/syntax.md, "Directives"), so these objects take no
room in the executable file.

Smaller objects stay in `.data` even when they are zeros. `.bss` is the part
of a program farthest from its code, and a scalar or small record is reached
only with the shorter-range instruction described below. Taking the large
objects out of `.data` brings what is left there closer to the code.

With `-kernel` nothing goes to `.bss`: the kernel image has a fixed address
and size for each section.

### Labels of C names

A function or a global object has its C name as its label. If the assembler
would read that name as a register (`ra`, `bp`, `sp`, or an `r` followed by
digits only), the label gets a dot at the end: `int r1;` is at `r1.`, and an
assembly file that uses it must write it that way too.

### Address reach limits

Generated code reaches globals, functions, and branch targets with
PC-relative immediates, so each kind of reference works only when the final
layout keeps its target close enough. Otherwise the assembler rejects the
output with an out-of-range immediate error. The compiler cannot check this,
because it does not know where the assembler will place each label. Distances
are measured from the referencing instruction. Offsets into a global are
written as `label + imm` or `label - imm`, and the assembler resolves them.

- **Reading or writing a global: within ±1 MiB.** Every access to a global
  scalar, or to a member or constant-index element of a global aggregate, is
  one PC-relative `lw`/`sw`/`ld`/`sd`/`lb`/`sb rA, [label + imm]`. The
  21-bit signed byte offset covers the member offset too (docs/ISA.md,
  "PC-Relative Addressing (immediate)"). So the bound applies to the accessed
  byte, not just the start of the variable. In a user program the large zero
  objects in `.bss` lie behind all other data, so their members and
  constant-index elements go out of reach first as the program grows.

  With `-far-data` each of these accesses is `adpc rA, label + imm` and a load
  or store through that address, and has the reach below. It is a choice for
  each source file, not for a whole program, and code compiled either way can
  be linked together. The data of a user program lies behind all of its code,
  so it is the first files given to the assembler that are farthest from it: a
  program that has outgrown 1 MiB needs the flag only for as many files at the
  front as bring the rest within reach.
- **Taking a global's address: within ±2 MiB.** `&global`, `&global.member`,
  array decay of a global array, and any access that goes through a computed
  pointer start from `adpc rA, label + imm`, whose 22-bit signed byte offset
  gives the larger reach (docs/ISA.md, "adpc").
- **Kernel margin:** `.text` starts at `TEXT_LOAD_ADDR` (0x10000), `.data` at
  `DATA_LOAD_ADDR` (0xB0000), `.rodata` at `RODATA_LOAD_ADDR` (0xE0000), and
  `.bss` at `BSS_LOAD_ADDR` (0xE8000). Code near the start of `.text` can
  therefore access only about the first 160 KiB of `.bss` (up to 0x110000),
  though it can take addresses up to about 0x210000.
- **Branches, direct tail calls, and a user program's calls: within ±8 MiB.**
  Control flow inside a function (`if`, loops, `switch`, `goto`, `&&`/`||`)
  uses a single `b<cond> label` or `jmp label`. A tail call to a named
  function is also emitted as `jmp label`. These are immediate branches with
  a 22-bit instruction-count offset (docs/ISA.md, "Immediate Branches"). A
  single function larger than about 8 MiB of code therefore fails to
  assemble, as does a tail call whose target is that far away.
- **Calls to a named function.** In a user program a call is two
  instructions: `adpc ra, 4` sets `ra` to the address behind the next
  instruction (docs/ISA.md, "adpc"), and that instruction is `jmp label`,
  with the reach above. With `-kernel` a call is the assembler's `call`,
  which expands to the three instructions `movu`/`movl`/`br`, uses a full
  32-bit offset and has no limit.

## Tests

Stage-specific tests live in these folders:

- `tests/preprocess` and `tests/preprocess_invalid` (`-preprocess`, optional `.flags` file for extra args)
- `tests/lexer` and `tests/lexer_invalid` (`-tokens`)
- `tests/parser` and `tests/parser_invalid` (`-ast`)
- `tests/idents` and `tests/idents_invalid` (`-idents`)
- `tests/labels` and `tests/labels_invalid` (`-labels`)
- `tests/types` and `tests/types_invalid` (`-types`, optional `.flags` file for extra args such as `-kernel`)
- `tests/cfg` (`-cfg`)
- `tests/call_graph` (`-cg`)
- `tests/opt` (`-tac -cfg`, with optimization flags from a matching `.flags` file)
- `tests/assembly` (`-s`: the whole assembly file, with extra flags such as `-kernel` from a matching `.flags` file)

Each test case is a `.c` file with a matching `.ok` file for expected output. `make test` (debug build) and `make test-release` (release build) write per-test `.out` files next to each case and diff them against the `.ok` files. Invalid tests must fail with a non-zero exit; if a `.ok` file exists, its contents are compared against the captured output.

Run the local test suites with:

```sh
make test
make test-release
```

`make test` and `make test-release` also build and run the TAC interpreter, TAC execution, emulator execution, and full emulator execution tests from `tests/tac_interpreter_tests.c`, `tests/tac_exec_tests.c`, `tests/emu_exec_tests.c`, and `tests/emu_exec_full_tests.c` All three execution suites run every `.c` file in `tests/exec/`, compile it with the host C compiler as ground truth, and compare `main`'s return value. Each execution suite runs once without optimizations and once with `OPT_TEST_FLAGS`, which defaults to `-opt` near the top of the Makefile. A fixture containing the text `tac-exec: skip` (conventionally in its header comment, with the reason) is skipped by the TAC execution suite but still runs in both emulator suites; use this for programs the TAC interpreter cannot run, such as ones that pass structs by value. The full emulator suite compiles with `-kernel` and defines `EMU_EXEC_FULL`; a fixture that needs kernel mode puts that part under `#ifdef EMU_EXEC_FULL` and returns 0 everywhere else (`tests/exec/kernel_builtins.c`).

I also use [test cases from Writing a C Compiler](https://github.com/nlsandler/writing-a-c-compiler-tests#) via the wrapper in `tests/wacc_tac_compiler.py`. They 
can be run with the makefile targets mentioning `wacc`.

## Makefile Targets

Build and clean:

- `make all` (same as `make debug`)
- `make debug`
- `make release`
- `make clean`
- `make purge`

Test suites:

`release` => test the release build of the compiler instead of debug build  
`wacc` => run more extensive tests from the WACC repo instead of the tests in this repo  
`tac` => run tests by lowering to TAC and interpreting that, instead of lowering to machine code and running the emulator  
`opt` => compile tests programs with optimizations  
`ch19` => run tests from WACC ch19 (tests specifically to ensure optimizations do not break correctness)  

- `make test`
- `make test-release`
- `make test-wacc`
- `make test-wacc-opt`
- `make test-wacc-ch19-opt`
- `make test-wacc-release`
- `make test-wacc-release-opt`
- `make test-wacc-ch19-release-opt`
- `make test-wacc-kernel`
- `make test-wacc-kernel-opt`
- `make test-wacc-kernel-release`
- `make test-wacc-kernel-release-opt`
- `make test-tac-wacc`
- `make test-tac-wacc-opt`
- `make test-tac-wacc-release`
- `make test-tac-wacc-release-opt`

Tooling helpers:

- `make emulator-debug`
- `make emulator-release`
- `make assembler-debug`
- `make assembler-release`
