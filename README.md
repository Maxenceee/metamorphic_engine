# metamorphic_engine

**x86-64** metamorphic engine (CFG/liveness analysis + re-encoding/relocation via **Zydis**) provided as a static C library (`libmetamorph.a`) and a CLI tool (`metamorph`).

Supports **ELF64 (`x86_64`)** (Linux), **Mach-O 64 (`x86_64`)** (macOS, including Universal/Fat binaries), and raw machine-code buffers in memory.

## Mutation Passes

1. **Register Renaming**: intra-block and inter-block (def-use web) renaming of caller-saved registers respecting the System V AMD64 ABI and implicit operands.
2. **Instruction Substitution**: semantically equivalent replacements (`xor` ↔ `sub`, `inc` ↔ `add 1`, `test` ↔ `or`) gated by `RFLAGS` liveness.
3. **Instruction Reordering**: permutation of adjacent independent instructions (RAW/WAR/WAW, `RFLAGS`, memory).
4. **Dead Code Insertion**: insertion of neutral operations on dead registers (active only on raw code buffers with `fit_in_place = false`; disabled on ELF64/Mach-O 64 rewritten in-place to preserve binary size).

> **Note on binary size**: for ELF64 and Mach-O 64 binaries, rewriting is performed *in-place* (`fit_in_place = true`): the output file size remains identical to the input and each function stays within its original slot (overflowing functions are reverted). On raw code buffers (`meta_mutate_code`), code is re-encoded and relocated into a new `mmap` buffer and can grow freely.

## Build

```sh
git submodule update --init --recursive
make        # Builds libmetamorph.a and metamorph CLI
make lib    # Builds only libmetamorph.a
```

Standard targets: `make clean`, `make fclean`, `make re`.

## CLI Usage

```sh
./metamorph <input_bin> <output_bin> [options]
```

Options:
- `-q`, `--quiet`: disable all output
- `--show-cfg` / `--show-regs` / `--show-muts` / `--show-diff`: show initial CFG, register liveness, per-block traces, or mutated CFG diff
- `--log-all` / `--no-banner`: show all sections / hide ASCII banner
- `--seed <N>`: RNG seed (default: current time)
- `--rate <0-100>`: mutation intensity percentage (default: 100)
- `--stats`: print mutation statistics summary
- `--no-rename`, `--no-sub`, `--no-reord`, `--no-junk`: disable a specific pass
- `-h`, `--help`: show help

## Library Usage (`includes/metamorph.h`)

Link directly against `libmetamorph.a` (`-I includes`, Zydis is bundled inside the static archive). See the [full API documentation](documentation.md).

```c
#include "metamorph.h"

MetaOptions opts = meta_default_options();
opts.seed = 42;
opts.mutation_rate = 80;
opts.verbose = true;

/* 1. Mutate an ELF64 / Mach-O binary on disk (+ stats) */
MetaStats stats;
char err[256];
MetaStatus st = meta_mutate_file_ex("input.elf", "output.elf", &opts, &stats, err, sizeof(err));

/* 2. Mutate an already-loaded binary buffer in memory */
MetaResult bin_res = meta_mutate_binary_buffer(buf, buf_size, &opts);
meta_free_result(&bin_res);

/* 3. Analyze or mutate a raw x86-64 code buffer (executable) */
MetaResult info = meta_analyze_code(code, code_size, &opts);
MetaResult code_res = meta_mutate_code(code, code_size, &opts);
// ((void (*)(void))code_res.data)();
meta_free_result(&code_res);
```

## Tests

```sh
python3 tests/run_pipeline.py          # C test suite (-O0/-O2, Gen-1 & Gen-2)
python3 tests/run_system_pipeline.py   # System binaries (echo, cat, ls, cp, mv, wc, sort)
```
