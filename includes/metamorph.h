#ifndef METAMORPH_H
#define METAMORPH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define METAMORPH_VERSION_MAJOR 1
#define METAMORPH_VERSION_MINOR 1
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

typedef enum {
	META_LOG_NONE        = 0,
	META_LOG_BANNER      = (1u << 0), /* ASCII Phoenix banner */
	META_LOG_CFG         = (1u << 1), /* Initial Control Flow Graph */
	META_LOG_REGISTERS   = (1u << 2), /* Register Usage Analysis (GEN/KILL/LIVE) */
	META_LOG_MUTATIONS   = (1u << 3), /* Per-block mutation trace (Mutating Block *) */
	META_LOG_MUTATED_CFG = (1u << 4), /* Mutated Control Flow Graph (diff view) */
	META_LOG_SUMMARY     = (1u << 5), /* Encoding & output summary lines */

	META_LOG_DEFAULT     = META_LOG_BANNER | META_LOG_REGISTERS | META_LOG_MUTATED_CFG | META_LOG_SUMMARY,
	META_LOG_ALL         = 0x3Fu
} MetaLogFlags;

typedef void (*MetaLogCallback)(const char *msg, void *user_data);

typedef struct {
	size_t functions_total;
	size_t functions_mutated;
	size_t functions_reverted;
	size_t blocks_total;
	size_t regs_renamed;
	size_t instrs_substituted;
	size_t instrs_reordered;
	size_t junk_inserted;
	size_t original_code_size;
	size_t mutated_code_size;
} MetaStats;

typedef struct {
	uint32_t        seed;               /* RNG seed (0 = current time) */
	bool            verbose;            /* Master verbose switch */
	uint32_t        log_flags;          /* Bitmask of MetaLogFlags (default: META_LOG_DEFAULT) */

	/* Mutation pass toggles */
	bool            enable_renaming;
	bool            enable_substitution;
	bool            enable_reordering;
	bool            enable_dead_code;   /* Only active when fit_in_place == false */

	/* Fine-grained mutation controls */
	uint8_t         mutation_rate;      /* Intensity 0..100 (default: 100) */
	uint8_t         max_junk_per_block; /* Max dead-code insertions per block (default: 1) */
	const uint64_t *excluded_offsets;   /* Function/block offsets to skip */
	size_t          excluded_count;

	/* Optional log callback (NULL = stdout when verbose) */
	MetaLogCallback log_cb;
	void           *log_user_data;

	/* Code emission options */
	bool            fit_in_place;       /* Preserve function slots in-place */
	bool            resign_macho;       /* Run ad-hoc codesign on macOS Mach-O */
	MetaFormat      format;             /* File/buffer format (default: AUTO) */

	/* Raw code buffer options (used by meta_mutate_code / META_FORMAT_RAW_CODE) */
	uint64_t        runtime_base;       /* Virtual base address (0 = buffer addr) */
	const uint64_t *entry_offsets;      /* Optional function entry offsets */
	size_t          entry_count;        /* Number of entries (0 = single entry at 0) */
} MetaOptions;

typedef struct {
	MetaStatus status;
	uint8_t   *data;                    /* Output buffer (executable if raw & !fit_in_place) */
	size_t     size;                    /* Output size in bytes */
	bool       is_mmap;                 /* Internal: tracks mmap vs malloc for meta_free_result */
	size_t     alloc_size;              /* Internal: mmap allocation size */
	MetaStats  stats;                   /* Analysis & mutation metrics */
	char       error_msg[256];
} MetaResult;

/**
 * Returns a MetaOptions struct initialized with safe defaults.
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
 */
MetaStatus meta_mutate_file(const char *input_path, const char *output_path,
                            const MetaOptions *opts, char *err_buf, size_t err_buf_size);

/**
 * Extended version of `meta_mutate_file` that also populates `stats_out` (if non-NULL).
 */
MetaStatus meta_mutate_file_ex(const char *input_path, const char *output_path,
                               const MetaOptions *opts, MetaStats *stats_out,
                               char *err_buf, size_t err_buf_size);

/**
 * Mutates an already-loaded binary file buffer (ELF64 or Mach-O 64).
 * Caller must call `meta_free_result(&result)`.
 */
MetaResult meta_mutate_binary_buffer(const uint8_t *buf, size_t size, const MetaOptions *opts);

/**
 * Mutates a raw x86_64 machine-code buffer in memory.
 * Caller must call `meta_free_result(&result)`.
 */
MetaResult meta_mutate_code(const uint8_t *code, size_t size, const MetaOptions *opts);

/**
 * Analyzes a raw x86_64 code buffer (CFG + liveness) without mutating or emitting code.
 * Populates `result.stats` (`blocks_total`, `original_code_size`, etc.).
 */
MetaResult meta_analyze_code(const uint8_t *code, size_t size, const MetaOptions *opts);

/**
 * Frees any buffer owned by `result` (either malloc or mmap).
 */
void meta_free_result(MetaResult *result);

#ifdef __cplusplus
}
#endif

#endif /* METAMORPH_H */
