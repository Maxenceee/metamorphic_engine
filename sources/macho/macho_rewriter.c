#include "macho_rewriter.h"
#include "analysis/analysis.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef __APPLE__
#include <mach-o/loader.h>

static uint64_t
read_uleb128(const uint8_t **p, const uint8_t *end)
{
	uint64_t result = 0;
	int shift = 0;
	while (*p < end)
	{
		uint8_t byte = **p;
		(*p)++;
		result |= (uint64_t)(byte & 0x7f) << shift;
		if ((byte & 0x80) == 0)
		{
			break;
		}
		shift += 7;
	}
	return result;
}

MetaStatus
rewrite_macho_buffer(uint8_t *file_buf, size_t file_size, const MetaOptions *opts,
                     MetaStats *stats_out, char *err_buf, size_t err_buf_size)
{
	if (!file_buf || file_size < sizeof(struct mach_header_64))
	{
		if (err_buf)
		{
			snprintf(err_buf, err_buf_size, "File too small to be Mach-O 64");
		}
		return META_ERR_PARSE;
	}

	struct mach_header_64 *hdr = (struct mach_header_64*)file_buf;
	if (hdr->magic != MH_MAGIC_64 || hdr->cputype != CPU_TYPE_X86_64)
	{
		if (err_buf)
		{
			snprintf(err_buf, err_buf_size,
			         "Unsupported binary (expected Mach-O 64-bit x86_64, got magic=0x%x cputype=0x%x)",
			         hdr->magic, hdr->cputype);
		}
		return META_ERR_UNSUPPORTED_FORMAT;
	}

	uint64_t text_seg_fileoff = 0;
	uint64_t text_vmaddr = 0;
	uint64_t text_fileoff = 0;
	uint64_t text_size = 0;
	bool found_text = false;

	uint64_t main_entryoff = 0;
	bool found_main = false;

	uint32_t func_starts_off = 0;
	uint32_t func_starts_size = 0;

	uint8_t *cmd_ptr = file_buf + sizeof(struct mach_header_64);
	for (uint32_t i = 0; i < hdr->ncmds; i++)
	{
		if (cmd_ptr + sizeof(struct load_command) > file_buf + file_size)
		{
			break;
		}

		struct load_command *lc = (struct load_command*)cmd_ptr;
		if (lc->cmd == LC_SEGMENT_64)
		{
			struct segment_command_64 *seg = (struct segment_command_64*)lc;
			if (strncmp(seg->segname, "__TEXT", 16) == 0)
			{
				text_seg_fileoff = seg->fileoff;
				struct section_64 *sects = (struct section_64*)(cmd_ptr + sizeof(struct segment_command_64));
				for (uint32_t s = 0; s < seg->nsects; s++)
				{
					if (strncmp(sects[s].sectname, "__text", 16) == 0)
					{
						text_vmaddr = sects[s].addr;
						text_fileoff = sects[s].offset;
						text_size = sects[s].size;
						found_text = true;
						break;
					}
				}
			}
		}
		else if (lc->cmd == LC_MAIN)
		{
			struct entry_point_command *ep = (struct entry_point_command*)lc;
			main_entryoff = ep->entryoff;
			found_main = true;
		}
		else if (lc->cmd == LC_FUNCTION_STARTS)
		{
			struct linkedit_data_command *ld = (struct linkedit_data_command*)lc;
			func_starts_off = ld->dataoff;
			func_starts_size = ld->datasize;
		}

		cmd_ptr += lc->cmdsize;
	}

	if (!found_text || text_fileoff + text_size > file_size || text_size == 0)
	{
		if (err_buf)
		{
			snprintf(err_buf, err_buf_size, "Could not locate valid __TEXT,__text section");
		}
		return META_ERR_PARSE;
	}

	size_t entry_cap = 64;
	size_t entry_count = 0;
	ZyanU64 *entries = malloc(sizeof(ZyanU64) * entry_cap);
	if (!entries)
	{
		return META_ERR_OUT_OF_MEMORY;
	}

	uint64_t text_rel_in_seg = text_fileoff - text_seg_fileoff;

	if (found_main && main_entryoff >= text_rel_in_seg && main_entryoff < text_rel_in_seg + text_size)
	{
		entries[entry_count++] = main_entryoff - text_rel_in_seg;
	}

	if (func_starts_off > 0 && func_starts_off + func_starts_size <= file_size)
	{
		const uint8_t *p = file_buf + func_starts_off;
		const uint8_t *end = p + func_starts_size;
		uint64_t cur_off = 0;
		while (p < end)
		{
			uint64_t delta = read_uleb128(&p, end);
			if (delta == 0)
			{
				break;
			}
			cur_off += delta;
			if (cur_off >= text_rel_in_seg && cur_off < text_rel_in_seg + text_size)
			{
				uint64_t rel = cur_off - text_rel_in_seg;
				bool dup = false;
				for (size_t k = 0; k < entry_count; k++)
				{
					if (entries[k] == rel)
					{
						dup = true;
						break;
					}
				}
				if (!dup)
				{
					if (entry_count >= entry_cap)
					{
						entry_cap *= 2;
						entries = realloc(entries, sizeof(ZyanU64) * entry_cap);
					}
					entries[entry_count++] = rel;
				}
			}
		}
	}

	if (entry_count == 0)
	{
		entries[entry_count++] = 0;
	}

	if (opts && opts->verbose && (opts->log_flags & META_LOG_SUMMARY))
	{
		printf("[*] Mach-O __text: vmaddr=0x%" PRIx64 " fileoff=0x%" PRIx64 " size=%" PRIu64 " bytes (%zu functions)\n",
		       text_vmaddr, text_fileoff, text_size, entry_count);
	}

	MetaOptions local_opts = opts ? *opts : meta_default_options();
	local_opts.fit_in_place = true;

	MutatedPayload mutated = analyze_code_buffer(
		file_buf + text_fileoff, (size_t)text_size,
		text_vmaddr, entries, entry_count, &local_opts, false
	);
	free(entries);

	if (!mutated.code || mutated.size != text_size)
	{
		if (err_buf)
		{
			snprintf(err_buf, err_buf_size, "Code mutation failed for Mach-O __text");
		}
		free(mutated.code);
		return META_ERR_MUTATION_FAILED;
	}

	if (stats_out)
	{
		*stats_out = mutated.stats;
	}

	memcpy(file_buf + text_fileoff, mutated.code, text_size);
	free(mutated.code);
	return META_OK;
}
#else
MetaStatus
rewrite_macho_buffer(uint8_t *file_buf, size_t file_size, const MetaOptions *opts,
                     MetaStats *stats_out, char *err_buf, size_t err_buf_size)
{
	(void)file_buf; (void)file_size; (void)opts; (void)stats_out;
	if (err_buf)
	{
		snprintf(err_buf, err_buf_size, "Mach-O rewriting is only supported on macOS hosts");
	}
	return META_ERR_UNSUPPORTED_FORMAT;
}
#endif /* __APPLE__ */

int
rewrite_macho_binary(const char *input_path, const char *output_path, bool verbose)
{
	MetaOptions opts = meta_default_options();
	opts.verbose = verbose;
	opts.format = META_FORMAT_MACHO64;
	char err[256] = {0};
	if (meta_mutate_file(input_path, output_path, &opts, err, sizeof(err)) != META_OK)
	{
		fprintf(stderr, "[-] %s\n", err);
		return 1;
	}
	return 0;
}
