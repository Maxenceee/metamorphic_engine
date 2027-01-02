# `libmetamorph` — C API Reference Documentation

Version: `1.1.0` (`METAMORPH_VERSION_MAJOR.MINOR.PATCH`)  
Public Header: [`includes/metamorph.h`](includes/metamorph.h)  
Target Architecture: **x86-64** (ELF64 on Linux, Mach-O 64 on macOS, and raw machine-code buffers).

---

## Table of Contents

1. [Overview & Internal Architecture](#1-overview--internal-architecture)
2. [Building & Linking](#2-building--linking)
3. [Enums & Data Types](#3-enums--data-types)
4. [Function Reference](#4-function-reference)
5. [Memory Management & Lifecycle](#5-memory-management--lifecycle)
6. [Complete Examples](#6-complete-examples)
7. [Known Limitations & Safety](#7-known-limitations--safety)

---

## 1. Overview & Internal Architecture

`libmetamorph` applies semantically equivalent metamorphic transformations to x86-64 machine code without requiring source code:

1. **Function Discovery & CFG Construction**:
   - **ELF64**: reads `e_entry`, `STT_FUNC` symbols (`SHT_SYMTAB` / `SHT_DYNSYM`), and falls back to scanning internal `CALL` targets in `.text` for stripped binaries.
   - **Mach-O 64**: reads `LC_MAIN` and decodes ULEB128 `LC_FUNCTION_STARTS` in `__TEXT,__text` (automatically extracts the `x86_64` slice from Universal/Fat binaries).
   - **Raw Code Buffer**: uses `entry_offsets` (or `0` by default).
   - Splits code into disjoint basic blocks via a leader-discovery pass.
2. **Data-Flow (Liveness) Analysis**:
   - Computes `GEN`/`KILL` and iterative `LIVE-IN`/`LIVE-OUT` sets for 64-bit general-purpose registers (tracking 8/16-bit partial writes vs 32/64-bit full writes) and `RFLAGS`.
   - Models the System V AMD64 ABI (`CALL` and tail-call `JMP`, implicit operands for `DIV`/`MUL`/`RET`/`PUSH`/`POP`, and `AH/BH/CH/DH` vs `REX` constraints).
3. **Mutation Passes**:
   - **Register Renaming**: intra-block and inter-block (def-use web) renaming of caller-saved registers.
   - **Instruction Substitution**: `xor r, r` ↔ `sub r, r`, `inc r` ↔ `add r, 1`, `test r, r` ↔ `or r, r` (conditioned on `RFLAGS` liveness).
   - **Instruction Reordering**: swaps adjacent independent instructions (RAW/WAR/WAW, `RFLAGS`, memory, non-GPR).
   - **Dead Code Insertion**: inserts neutral instructions on dead registers (active only when `fit_in_place == false`).
4. **Re-encoding & Relocation**:
   - Uses `ZydisEncoder` with a multi-pass convergence loop to relocate branches (`rel8`/`rel32`), internal/external calls, and `[rip + disp32]` references.
   - **In-place mode (`fit_in_place = true`)**: enforced for ELF64 and Mach-O 64 to preserve binary size and section offsets.
   - **Relocated mode (`fit_in_place = false`)**: default for `meta_mutate_code`, allocates an executable `mmap` buffer (`PROT_READ | PROT_EXEC`).

---

## 2. Building & Linking

Build only the static library:

```sh
make lib
```

Produces `libmetamorph.a` (with `libZydis.a` and `libZycore.a` bundled inside the archive).

Link an external C program against `libmetamorph`:

```sh
cc -I includes your_program.c libmetamorph.a -o your_program
```

On macOS (Apple Silicon / Rosetta 2), compile for x86-64 using `-arch x86_64`.

---

## 3. Enums & Data Types

### `MetaStatus`

Library return status codes:

| Value | Meaning |
| :--- | :--- |
| `META_OK` | Success (`0`). |
| `META_ERR_INVALID_ARG` | Invalid argument (`NULL` pointer, zero size, etc.). |
| `META_ERR_IO` | File open, read, or write error. |
| `META_ERR_UNSUPPORTED_FORMAT` | Unsupported binary format (expected ELF64 or Mach-O 64 x86-64). |
| `META_ERR_PARSE` | Corrupted or invalid binary header / section table. |
| `META_ERR_MUTATION_FAILED` | Mutation or re-encoding failure. |
| `META_ERR_OUT_OF_MEMORY` | Memory allocation failure. |

### `MetaFormat`

Input/output format selector:

| Value | Description |
| :--- | :--- |
| `META_FORMAT_AUTO` | Auto-detect (`\x7fELF` → ELF64, `0xFEEDFACF` / `0xCAFEBABE` → Mach-O 64). |
| `META_FORMAT_ELF64` | Force ELF64 (`x86_64`) parser. |
| `META_FORMAT_MACHO64` | Force Mach-O 64 (`x86_64`) parser. |
| `META_FORMAT_RAW_CODE` | Treat buffer as raw x86-64 machine code. |

### `MetaLogFlags`

Bitmask controlling which sections are printed when `verbose == true`:

| Flag | Description |
| :--- | :--- |
| `META_LOG_NONE` | No output. |
| `META_LOG_BANNER` | ASCII banner. |
| `META_LOG_CFG` | Initial Control Flow Graph. |
| `META_LOG_REGISTERS` | Register Usage Analysis (`GEN`/`KILL`/`LIVE`). |
| `META_LOG_MUTATIONS` | Per-block mutation trace (`Mutating Block *`). |
| `META_LOG_MUTATED_CFG` | Mutated Control Flow Graph diff (`[-]`/`[+]`). |
| `META_LOG_SUMMARY` | Functional summary lines (size, encoding, output path). |
| `META_LOG_DEFAULT` | `BANNER \| SUMMARY` (banner and functional summary only). |
| `META_LOG_ALL` | All sections enabled. |

### `MetaLogCallback`

```c
typedef void (*MetaLogCallback)(const char *msg, void *user_data);
```

Optional callback invoked for each mutation log line when `log_cb != NULL`.

### `MetaStats`

Metrics collected during analysis and mutation:

```c
typedef struct {
    size_t functions_total;      /* Total functions / slots discovered */
    size_t functions_mutated;    /* Functions actually mutated */
    size_t functions_reverted;   /* Functions reverted (size overflow or jump table) */
    size_t blocks_total;         /* Total basic blocks in CFG */
    size_t regs_renamed;         /* Register renamings applied */
    size_t instrs_substituted;   /* Instruction substitutions applied */
    size_t instrs_reordered;     /* Instruction reorderings applied */
    size_t junk_inserted;        /* Dead-code instructions inserted */
    size_t original_code_size;   /* Original code size in bytes */
    size_t mutated_code_size;    /* Mutated code size in bytes */
} MetaStats;
```

### `MetaOptions`

Configuration struct (initialize with `meta_default_options()`):

| Field | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `seed` | `uint32_t` | `0` | RNG seed (`0` = `time(NULL)`). |
| `verbose` | `bool` | `false` | Master verbose switch (uses `log_flags`). |
| `log_flags` | `uint32_t` | `META_LOG_DEFAULT` | `MetaLogFlags` bitmask of sections to print. |
| `enable_renaming` | `bool` | `true` | Enable register renaming pass. |
| `enable_substitution` | `bool` | `true` | Enable instruction substitution pass. |
| `enable_reordering` | `bool` | `true` | Enable instruction reordering pass. |
| `enable_dead_code` | `bool` | `true` | Enable dead-code insertion (when `!fit_in_place`). |
| `mutation_rate` | `uint8_t` | `100` | Mutation intensity (`0` to `100` %). |
| `max_junk_per_block` | `uint8_t` | `1` | Maximum dead-code insertions per basic block. |
| `excluded_offsets` | `const uint64_t *` | `NULL` | Array of block/function offsets to skip. |
| `excluded_count` | `size_t` | `0` | Number of entries in `excluded_offsets`. |
| `log_cb` | `MetaLogCallback` | `NULL` | Log callback (overrides `stdout` for traces). |
| `log_user_data` | `void *` | `NULL` | User pointer passed to `log_cb`. |
| `fit_in_place` | `bool` | `false` | Preserve function slots in-place. |
| `resign_macho` | `bool` | `true` | Run ad-hoc `codesign -s - -f` on macOS. |
| `format` | `MetaFormat` | `META_FORMAT_AUTO` | Input file or buffer format. |
| `runtime_base` | `uint64_t` | `0` | Virtual base address (`0` = buffer address). |
| `entry_offsets` | `const uint64_t *` | `NULL` | Entry offsets for raw code buffers. |
| `entry_count` | `size_t` | `0` | Number of entries (`0` = single entry at `0`). |

### `MetaResult`

Result returned by buffer-based API functions:

```c
typedef struct {
    MetaStatus status;          /* META_OK on success */
    uint8_t   *data;            /* Output buffer (executable if mmap) */
    size_t     size;            /* Useful size in bytes */
    bool       is_mmap;         /* Internal: used by meta_free_result */
    size_t     alloc_size;      /* Internal: used for munmap */
    MetaStats  stats;           /* Analysis & mutation metrics */
    char       error_msg[256];  /* Error message if status != META_OK */
} MetaResult;
```

---

## 4. Function Reference

### `meta_default_options`

```c
MetaOptions meta_default_options(void);
```

- **Purpose**: Returns a `MetaOptions` struct initialized with safe defaults.
- **Returns**: Ready-to-use `MetaOptions`.

---

### `meta_print_banner`

```c
void meta_print_banner(void);
```

- **Purpose**: Prints the engine ASCII banner to `stdout`.

---

### `meta_status_string`

```c
const char *meta_status_string(MetaStatus status);
```

- **Purpose**: Converts a `MetaStatus` code into a human-readable static string (do not free).
- **Parameters**: `status` — status code returned by the API.
- **Returns**: Null-terminated constant string.

---

### `meta_mutate_file`

```c
MetaStatus meta_mutate_file(const char *input_path, const char *output_path,
                            const MetaOptions *opts, char *err_buf, size_t err_buf_size);
```

- **Purpose**: Reads an ELF64 or Mach-O 64 executable from `input_path`, mutates its code section, and writes the result to `output_path` (`0755` permissions).
- **Parameters**:
  - `input_path`: source binary path (non-`NULL`).
  - `output_path`: destination binary path (non-`NULL`; must differ from a currently running executable on Linux).
  - `opts`: options (or `NULL` for defaults).
  - `err_buf`: optional buffer receiving an error message (may be `NULL`).
  - `err_buf_size`: size of `err_buf`.
- **Returns**: `META_OK` or a `MetaStatus` error code.

---

### `meta_mutate_file_ex`

```c
MetaStatus meta_mutate_file_ex(const char *input_path, const char *output_path,
                               const MetaOptions *opts, MetaStats *stats_out,
                               char *err_buf, size_t err_buf_size);
```

- **Purpose**: Same as `meta_mutate_file`, and additionally populates `*stats_out` if `stats_out != NULL`.

---

### `meta_mutate_binary_buffer`

```c
MetaResult meta_mutate_binary_buffer(const uint8_t *buf, size_t size, const MetaOptions *opts);
```

- **Purpose**: Mutates a full binary file (ELF64 or Mach-O 64) already loaded in memory without disk I/O.
- **Parameters**:
  - `buf`: pointer to the binary file bytes.
  - `size`: total size of the buffer in bytes.
  - `opts`: options (or `NULL` for defaults).
- **Returns**: `MetaResult`. On success (`res.status == META_OK`), `res.data` holds the mutated binary. Caller must call `meta_free_result(&res)`.

---

### `meta_mutate_code`

```c
MetaResult meta_mutate_code(const uint8_t *code, size_t size, const MetaOptions *opts);
```

- **Purpose**: Analyzes, mutates, and re-encodes a raw x86-64 machine-code buffer.
- **Parameters**:
  - `code`: pointer to x86-64 instructions.
  - `size`: code size in bytes.
  - `opts`: options (if `opts == NULL` or `!opts->fit_in_place`, the returned buffer is `mmap`-allocated with `PROT_READ | PROT_EXEC` and directly executable).
- **Returns**: `MetaResult` with `res.data`, `res.size`, and `res.stats`. Caller must call `meta_free_result(&res)`.

---

### `meta_analyze_code`

```c
MetaResult meta_analyze_code(const uint8_t *code, size_t size, const MetaOptions *opts);
```

- **Purpose**: Builds the CFG and computes liveness on a raw code buffer **without mutating or emitting code**.
- **Returns**: `MetaResult` with `res.data == NULL` and `res.stats` populated (`blocks_total`, `functions_total`, `original_code_size`).

---

### `meta_free_result`

```c
void meta_free_result(MetaResult *result);
```

- **Purpose**: Frees memory owned by `result` (`munmap` if allocated via `mmap`, `free` otherwise) and zeroes its buffer fields. Safe to call when `result->data == NULL`.

---

## 5. Memory Management & Lifecycle

- Every `MetaResult` returned with `status == META_OK` and `data != NULL` **must** be released via `meta_free_result(&res)`.
- Input buffers (`buf`, `code`, `excluded_offsets`, `entry_offsets`) are never modified or freed by the library.
- **Thread-safety**: the internal CFG builder uses a static global block cache and `rand()`/`srand()`. Concurrent calls from multiple threads are not thread-safe without external synchronization.

---

## 6. Complete Examples

### Example 1: Mutating a binary file with metrics and 60% intensity

```c
#include <stdio.h>
#include "metamorph.h"

int main(void) {
    MetaOptions opts = meta_default_options();
    opts.seed = 1337;
    opts.mutation_rate = 60;

    MetaStats stats = {0};
    char err[256] = {0};

    MetaStatus st = meta_mutate_file_ex("./app", "./app_mut", &opts, &stats, err, sizeof(err));
    if (st != META_OK) {
        fprintf(stderr, "Error (%s): %s\n", meta_status_string(st), err);
        return 1;
    }

    printf("Mutated %zu/%zu functions (%zu renames, %zu subst, %zu reord)\n",
           stats.functions_mutated, stats.functions_total,
           stats.regs_renamed, stats.instrs_substituted, stats.instrs_reordered);
    return 0;
}
```

### Example 2: Mutating and executing a raw code buffer with a log callback

```c
#include <stdio.h>
#include <stdint.h>
#include "metamorph.h"

static void on_log(const char *msg, void *ud) {
    (void)ud;
    printf("[LOG] %s", msg);
}

int main(void) {
    /* xor eax, eax; mov ecx, 7; add eax, ecx; ret */
    uint8_t code[] = {0x31, 0xc0, 0xb9, 0x07, 0x00, 0x00, 0x00, 0x01, 0xc8, 0xc3};

    MetaOptions opts = meta_default_options();
    opts.seed = 42;
    opts.log_cb = on_log;

    MetaResult res = meta_mutate_code(code, sizeof(code), &opts);
    if (res.status != META_OK) {
        fprintf(stderr, "Error: %s\n", res.error_msg);
        return 1;
    }

    int (*fn)(void) = (int (*)(void))res.data;
    printf("Result: %d (size %zu -> %zu)\n", fn(), sizeof(code), res.size);

    meta_free_result(&res);
    return 0;
}
```

---

## 7. Known Limitations & Safety

- Functions containing **indirect jumps** (`jmp rax`, `switch` jump tables) are automatically reverted to their original bytes (`functions_reverted`) to prevent jump-table corruption.
- On **ELF64 / Mach-O 64**, rewriting is performed *in-place* (`fit_in_place = true`): `enable_dead_code` is disabled on full binaries and the output file size remains identical to the input.
- On **macOS**, modified Mach-O binaries are ad-hoc re-signed (`codesign -s - -f`) when `resign_macho == true`.
