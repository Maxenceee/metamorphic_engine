#ifndef METAMORPH_H
#define METAMORPH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define METAMORPH_VERSION_MAJOR 1
#define METAMORPH_VERSION_MINOR 0
#define METAMORPH_VERSION_PATCH 0

typedef enum {
	META_OK = 0,
	META_ERR_INVALID_ARG,
	META_ERR_IO,
	META_ERR_UNSUPPORTED_FORMAT,
	META_ERR_PARSE,
	META_ERR_MUTATION_FAILED,
	META_ERR_OUT_OF_MEMORY
} MetaStatus;

typedef enum {
	META_FORMAT_AUTO = 0,
	META_FORMAT_ELF64,
	META_FORMAT_MACHO64,
	META_FORMAT_RAW_CODE
} MetaFormat;

typedef struct {
	uint32_t       seed;              /* RNG seed (0 = current time) */
	bool           verbose;           /* Print CFG, liveness & mutation diff */

	/* Mutation pass toggles */
	bool           enable_renaming;
	bool           enable_substitution;
	bool           enable_reordering;
	bool           enable_dead_code;  /* Only active when fit_in_place == false */

	/* Code emission options */
	bool           fit_in_place;      /* Preserve function slots in-place */
	bool           resign_macho;      /* Run ad-hoc codesign on macOS Mach-O */
	MetaFormat     format;            /* File/buffer format (default: AUTO) */

	/* Raw code buffer options (used by meta_mutate_code / META_FORMAT_RAW_CODE) */
	uint64_t       runtime_base;      /* Virtual base address (0 = buffer addr) */
	const uint64_t *entry_offsets;    /* Optional function entry offsets */
	size_t         entry_count;       /* Number of entries (0 = single entry at 0) */
} MetaOptions;

typedef struct {
	MetaStatus status;
	uint8_t   *data;                  /* Output buffer (executable if raw & !fit_in_place) */
	size_t     size;                  /* Output size in bytes */
	bool       is_mmap;               /* Internal: tracks mmap vs malloc for meta_free_result */
	size_t     alloc_size;            /* Internal: mmap allocation size */
	char       error_msg[256];
} MetaResult;

/**
 * Returns a MetaOptions struct initialized with safe defaults
 * (all passes enabled, verbose=false, format=META_FORMAT_AUTO, resign_macho=true).
 */
MetaOptions meta_default_options(void);

/**
 * Prints the Metamorphic Engine ASCII banner.
 */
void meta_print_banner(void);

/**
 * Returns a human-readable string for a MetaStatus code.
 */
const char *meta_status_string(MetaStatus status);

/**
 * Reads an ELF64 or Mach-O 64 binary from `input_path`, analyzes and mutates
 * its code section, and writes the mutated binary to `output_path`.
 * If `opts` is NULL, default options are used.
 */
MetaStatus meta_mutate_file(const char *input_path, const char *output_path,
                            const MetaOptions *opts, char *err_buf, size_t err_buf_size);

/**
 * Mutates an already-loaded binary file buffer (ELF64 or Mach-O 64).
 * On success, `result.data` holds the mutated file buffer (caller must call
 * `meta_free_result(&result)`).
 */
MetaResult meta_mutate_binary_buffer(const uint8_t *buf, size_t size, const MetaOptions *opts);

/**
 * Mutates a raw x86_64 machine-code buffer in memory.
 * When `opts->fit_in_place` is false (default for raw code), `result.data` is
 * an executable mmap buffer ready to be cast to a function pointer.
 * Caller must call `meta_free_result(&result)`.
 */
MetaResult meta_mutate_code(const uint8_t *code, size_t size, const MetaOptions *opts);

/**
 * Frees any buffer owned by `result` (either malloc or mmap).
 */
void meta_free_result(MetaResult *result);

#ifdef __cplusplus
}
#endif

#endif /* METAMORPH_H */
