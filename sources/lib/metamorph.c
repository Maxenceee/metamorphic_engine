#include "metamorph.h"
#include "meta.h"
#include "analysis/analysis.h"
#include "elf/elf_rewriter.h"
#include "macho/macho_rewriter.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#ifdef __APPLE__
#include <arpa/inet.h>
#include <mach-o/fat.h>
#include <mach-o/loader.h>
#endif

MetaOptions
meta_default_options(void)
{
	MetaOptions opts;
	memset(&opts, 0, sizeof(opts));
	opts.seed = 0;
	opts.verbose = false;
	opts.log_flags = META_LOG_DEFAULT;
	opts.enable_renaming = true;
	opts.enable_substitution = true;
	opts.enable_reordering = true;
	opts.enable_dead_code = true;
	opts.mutation_rate = 100;
	opts.max_junk_per_block = 1;
	opts.excluded_offsets = NULL;
	opts.excluded_count = 0;
	opts.log_cb = NULL;
	opts.log_user_data = NULL;
	opts.fit_in_place = false;
	opts.resign_macho = true;
	opts.format = META_FORMAT_AUTO;
	opts.runtime_base = 0;
	opts.entry_offsets = NULL;
	opts.entry_count = 0;
	return opts;
}

void
meta_print_banner(void)
{
	printf("\n%s\n", MT_PHOENIX);
	printf("%*s%s\n\n", 4, "", MT_HEADING);
}

const char *
meta_status_string(MetaStatus status)
{
	switch (status)
	{
		case META_OK:                     return "OK";
		case META_ERR_INVALID_ARG:        return "Invalid argument";
		case META_ERR_IO:                 return "I/O error";
		case META_ERR_UNSUPPORTED_FORMAT: return "Unsupported binary format";
		case META_ERR_PARSE:              return "Binary parse error";
		case META_ERR_MUTATION_FAILED:    return "Mutation failed";
		case META_ERR_OUT_OF_MEMORY:      return "Out of memory";
		default:                          return "Unknown error";
	}
}

static void
apply_seed(const MetaOptions *opts)
{
	unsigned int seed = (opts && opts->seed != 0) ? opts->seed : (unsigned int)time(NULL);
	srand(seed);
}

static MetaFormat
detect_format(const uint8_t *buf, size_t size, MetaFormat requested)
{
	if (requested != META_FORMAT_AUTO)
	{
		return requested;
	}
	if (size >= 4 && buf[0] == 0x7f && buf[1] == 'E' && buf[2] == 'L' && buf[3] == 'F')
	{
		return META_FORMAT_ELF64;
	}
	if (size >= 4)
	{
		uint32_t magic;
		memcpy(&magic, buf, 4);
		if (magic == 0xfeedfacfU || magic == 0xbebafecaU || magic == 0xcafebabeU)
		{
			return META_FORMAT_MACHO64;
		}
	}
	return META_FORMAT_AUTO;
}

#ifdef __APPLE__
static bool
extract_x86_64_from_fat(const uint8_t *buf, size_t size, size_t *slice_off, size_t *slice_size)
{
	if (size < sizeof(struct fat_header))
	{
		return false;
	}
	uint32_t magic;
	memcpy(&magic, buf, 4);
	if (magic != FAT_MAGIC && magic != FAT_CIGAM)
	{
		return false;
	}

	bool swap = (magic == FAT_CIGAM);
	const struct fat_header *fh = (const struct fat_header*)buf;
	uint32_t nfat = swap ? ntohl(fh->nfat_arch) : fh->nfat_arch;
	if (sizeof(struct fat_header) + (size_t)nfat * sizeof(struct fat_arch) > size)
	{
		return false;
	}

	const struct fat_arch *archs = (const struct fat_arch*)(buf + sizeof(struct fat_header));
	for (uint32_t i = 0; i < nfat; i++)
	{
		uint32_t cpu = swap ? ntohl((uint32_t)archs[i].cputype) : (uint32_t)archs[i].cputype;
		if (cpu == CPU_TYPE_X86_64)
		{
			uint32_t off = swap ? ntohl(archs[i].offset) : archs[i].offset;
			uint32_t sz  = swap ? ntohl(archs[i].size)   : archs[i].size;
			if ((size_t)off + (size_t)sz <= size)
			{
				*slice_off = off;
				*slice_size = sz;
				return true;
			}
		}
	}
	return false;
}
#endif

static MetaResult
run_code_pipeline(const uint8_t *code, size_t size, const MetaOptions *opts, bool analyze_only)
{
	MetaResult res;
	memset(&res, 0, sizeof(res));

	if (!code || size == 0)
	{
		res.status = META_ERR_INVALID_ARG;
		snprintf(res.error_msg, sizeof(res.error_msg), "Invalid code buffer or zero size");
		return res;
	}

	MetaOptions local_opts = opts ? *opts : meta_default_options();
	apply_seed(&local_opts);

	if (local_opts.verbose && (local_opts.log_flags & META_LOG_BANNER))
	{
		meta_print_banner();
	}

	ZyanU64 runtime_base = (local_opts.runtime_base != 0) ? local_opts.runtime_base : (ZyanU64)(uintptr_t)code;
	ZyanU64 default_entry = 0;
	const ZyanU64 *entries = (local_opts.entry_offsets && local_opts.entry_count > 0)
	                         ? (const ZyanU64*)local_opts.entry_offsets
	                         : &default_entry;
	size_t entry_count = (local_opts.entry_offsets && local_opts.entry_count > 0)
	                     ? local_opts.entry_count
	                     : 1;

	MutatedPayload mp = analyze_code_buffer(
		(uint8_t*)code, size, runtime_base, entries, entry_count, &local_opts, analyze_only
	);

	res.stats = mp.stats;
	if (analyze_only)
	{
		res.status = META_OK;
		return res;
	}

	if (!mp.code || mp.size == 0)
	{
		res.status = META_ERR_MUTATION_FAILED;
		snprintf(res.error_msg, sizeof(res.error_msg), "Code buffer mutation failed");
		return res;
	}

	res.status = META_OK;
	res.data = mp.code;
	res.size = mp.size;
	res.alloc_size = mp.alloc_size;
	res.is_mmap = mp.is_mmap;
	return res;
}

MetaResult
meta_mutate_code(const uint8_t *code, size_t size, const MetaOptions *opts)
{
	return run_code_pipeline(code, size, opts, false);
}

MetaResult
meta_analyze_code(const uint8_t *code, size_t size, const MetaOptions *opts)
{
	return run_code_pipeline(code, size, opts, true);
}

MetaResult
meta_mutate_binary_buffer(const uint8_t *buf, size_t size, const MetaOptions *opts)
{
	MetaResult res;
	memset(&res, 0, sizeof(res));

	if (!buf || size == 0)
	{
		res.status = META_ERR_INVALID_ARG;
		snprintf(res.error_msg, sizeof(res.error_msg), "Invalid binary buffer or zero size");
		return res;
	}

	MetaOptions local_opts = opts ? *opts : meta_default_options();
	apply_seed(&local_opts);

	MetaFormat fmt = detect_format(buf, size, local_opts.format);
	if (fmt == META_FORMAT_RAW_CODE)
	{
		return meta_mutate_code(buf, size, &local_opts);
	}

	size_t work_off = 0;
	size_t work_size = size;
#ifdef __APPLE__
	if (fmt == META_FORMAT_MACHO64)
	{
		size_t fat_off = 0;
		size_t fat_sz = 0;
		if (extract_x86_64_from_fat(buf, size, &fat_off, &fat_sz))
		{
			work_off = fat_off;
			work_size = fat_sz;
		}
	}
#endif

	uint8_t *work_buf = malloc(work_size);
	if (!work_buf)
	{
		res.status = META_ERR_OUT_OF_MEMORY;
		snprintf(res.error_msg, sizeof(res.error_msg), "Failed to allocate %zu bytes", work_size);
		return res;
	}
	memcpy(work_buf, buf + work_off, work_size);

	if (local_opts.verbose && (local_opts.log_flags & META_LOG_BANNER))
	{
		meta_print_banner();
	}

	MetaStatus st = META_ERR_UNSUPPORTED_FORMAT;
	if (fmt == META_FORMAT_ELF64)
	{
		st = rewrite_elf64_buffer(work_buf, work_size, &local_opts, &res.stats,
		                          res.error_msg, sizeof(res.error_msg));
	}
	else if (fmt == META_FORMAT_MACHO64)
	{
		st = rewrite_macho_buffer(work_buf, work_size, &local_opts, &res.stats,
		                          res.error_msg, sizeof(res.error_msg));
	}
	else
	{
		snprintf(res.error_msg, sizeof(res.error_msg),
		         "Unrecognized binary format (expected ELF64 or Mach-O 64)");
	}

	if (st != META_OK)
	{
		free(work_buf);
		res.status = st;
		return res;
	}

	res.status = META_OK;
	res.data = work_buf;
	res.size = work_size;
	res.alloc_size = work_size;
	res.is_mmap = false;
	return res;
}

MetaStatus
meta_mutate_file_ex(const char *input_path, const char *output_path,
                    const MetaOptions *opts, MetaStats *stats_out,
                    char *err_buf, size_t err_buf_size)
{
	if (!input_path || !output_path)
	{
		if (err_buf)
		{
			snprintf(err_buf, err_buf_size, "NULL input or output path");
		}
		return META_ERR_INVALID_ARG;
	}

	FILE *f = fopen(input_path, "rb");
	if (!f)
	{
		if (err_buf)
		{
			snprintf(err_buf, err_buf_size, "Failed to open input file: %s", input_path);
		}
		return META_ERR_IO;
	}

	fseek(f, 0, SEEK_END);
	long file_size_l = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (file_size_l <= 0)
	{
		if (err_buf)
		{
			snprintf(err_buf, err_buf_size, "Empty or invalid input file: %s", input_path);
		}
		fclose(f);
		return META_ERR_IO;
	}
	size_t file_size = (size_t)file_size_l;

	uint8_t *in_buf = malloc(file_size);
	if (!in_buf)
	{
		if (err_buf)
		{
			snprintf(err_buf, err_buf_size, "Out of memory reading %s", input_path);
		}
		fclose(f);
		return META_ERR_OUT_OF_MEMORY;
	}
	if (fread(in_buf, 1, file_size, f) != file_size)
	{
		if (err_buf)
		{
			snprintf(err_buf, err_buf_size, "Failed to read %s", input_path);
		}
		free(in_buf);
		fclose(f);
		return META_ERR_IO;
	}
	fclose(f);

	MetaOptions local_opts = opts ? *opts : meta_default_options();
	MetaFormat fmt = detect_format(in_buf, file_size, local_opts.format);

	MetaResult res = meta_mutate_binary_buffer(in_buf, file_size, &local_opts);
	free(in_buf);

	if (res.status != META_OK)
	{
		if (err_buf)
		{
			snprintf(err_buf, err_buf_size, "%s", res.error_msg);
		}
		meta_free_result(&res);
		return res.status;
	}

	if (stats_out)
	{
		*stats_out = res.stats;
	}

	FILE *out = fopen(output_path, "wb");
	if (!out)
	{
		if (err_buf)
		{
			snprintf(err_buf, err_buf_size, "Failed to open output file: %s", output_path);
		}
		meta_free_result(&res);
		return META_ERR_IO;
	}
	if (fwrite(res.data, 1, res.size, out) != res.size)
	{
		if (err_buf)
		{
			snprintf(err_buf, err_buf_size, "Failed to write output file: %s", output_path);
		}
		fclose(out);
		meta_free_result(&res);
		return META_ERR_IO;
	}
	fclose(out);
	meta_free_result(&res);

	chmod(output_path, 0755);

#ifdef __APPLE__
	if (fmt == META_FORMAT_MACHO64 && local_opts.resign_macho)
	{
		char cmd[1024];
		snprintf(cmd, sizeof(cmd), "codesign -s - -f \"%s\" >/dev/null 2>&1", output_path);
		int cs = system(cmd);
		if (cs != 0 && local_opts.verbose && (local_opts.log_flags & META_LOG_SUMMARY))
		{
			fprintf(stderr, "[!] Warning: codesign failed (status=%d)\n", cs);
		}
	}
#else
	(void)fmt;
#endif

	if (local_opts.verbose && (local_opts.log_flags & META_LOG_SUMMARY))
	{
		printf("[+] Mutated binary written to %s\n", output_path);
	}

	return META_OK;
}

MetaStatus
meta_mutate_file(const char *input_path, const char *output_path,
                 const MetaOptions *opts, char *err_buf, size_t err_buf_size)
{
	return meta_mutate_file_ex(input_path, output_path, opts, NULL, err_buf, err_buf_size);
}

void
meta_free_result(MetaResult *result)
{
	if (!result || !result->data)
	{
		return;
	}
	if (result->is_mmap)
	{
		munmap(result->data, result->alloc_size);
	}
	else
	{
		free(result->data);
	}
	result->data = NULL;
	result->size = 0;
	result->alloc_size = 0;
	result->is_mmap = false;
}
