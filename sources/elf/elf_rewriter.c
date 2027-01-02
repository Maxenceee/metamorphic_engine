#include "elf_rewriter.h"
#include "analysis/analysis.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

MetaStatus
rewrite_elf64_buffer(uint8_t *file_buf, size_t file_size, const MetaOptions *opts,
                     MetaStats *stats_out, char *err_buf, size_t err_buf_size)
{
	if (!file_buf || file_size < sizeof(Elf64_Ehdr_t))
	{
		if (err_buf)
		{
			snprintf(err_buf, err_buf_size, "File too small to be ELF64");
		}
		return META_ERR_PARSE;
	}

	Elf64_Ehdr_t *ehdr = (Elf64_Ehdr_t*)file_buf;
	if (ehdr->e_ident[0] != ELF_MAGIC0 || ehdr->e_ident[1] != ELF_MAGIC1 ||
	    ehdr->e_ident[2] != ELF_MAGIC2 || ehdr->e_ident[3] != ELF_MAGIC3 ||
	    ehdr->e_ident[4] != ELFCLASS64 || ehdr->e_machine != EM_X86_64)
	{
		if (err_buf)
		{
			snprintf(err_buf, err_buf_size, "Unsupported ELF (expected ELF64 x86_64)");
		}
		return META_ERR_UNSUPPORTED_FORMAT;
	}

	if (ehdr->e_shoff == 0 || ehdr->e_shnum == 0 ||
	    ehdr->e_shoff + (uint64_t)ehdr->e_shnum * ehdr->e_shentsize > file_size ||
	    ehdr->e_shstrndx >= ehdr->e_shnum)
	{
		if (err_buf)
		{
			snprintf(err_buf, err_buf_size, "Invalid ELF section header table");
		}
		return META_ERR_PARSE;
	}

	Elf64_Shdr_t *shdrs = (Elf64_Shdr_t*)(file_buf + ehdr->e_shoff);
	Elf64_Shdr_t *shstr = &shdrs[ehdr->e_shstrndx];
	if (shstr->sh_offset + shstr->sh_size > file_size)
	{
		if (err_buf)
		{
			snprintf(err_buf, err_buf_size, "Invalid ELF shstrtab");
		}
		return META_ERR_PARSE;
	}
	const char *strtab = (const char*)(file_buf + shstr->sh_offset);

	int text_idx = -1;
	for (uint16_t i = 0; i < ehdr->e_shnum; i++)
	{
		if (shdrs[i].sh_name < shstr->sh_size &&
		    strcmp(strtab + shdrs[i].sh_name, ".text") == 0)
		{
			text_idx = i;
			break;
		}
	}

	if (text_idx < 0 || shdrs[text_idx].sh_offset + shdrs[text_idx].sh_size > file_size || shdrs[text_idx].sh_size == 0)
	{
		if (err_buf)
		{
			snprintf(err_buf, err_buf_size, "Could not locate valid .text section");
		}
		return META_ERR_PARSE;
	}

	uint64_t text_addr = shdrs[text_idx].sh_addr;
	uint64_t text_off  = shdrs[text_idx].sh_offset;
	uint64_t text_size = shdrs[text_idx].sh_size;

	size_t entry_cap = 64;
	size_t entry_count = 0;
	ZyanU64 *entries = malloc(sizeof(ZyanU64) * entry_cap);
	if (!entries)
	{
		return META_ERR_OUT_OF_MEMORY;
	}

	if (ehdr->e_entry >= text_addr && ehdr->e_entry < text_addr + text_size)
	{
		entries[entry_count++] = ehdr->e_entry - text_addr;
	}

	for (uint16_t i = 0; i < ehdr->e_shnum; i++)
	{
		if ((shdrs[i].sh_type == SHT_SYMTAB || shdrs[i].sh_type == SHT_DYNSYM) &&
		    shdrs[i].sh_entsize == sizeof(Elf64_Sym_t) &&
		    shdrs[i].sh_offset + shdrs[i].sh_size <= file_size)
		{
			size_t nsyms = (size_t)(shdrs[i].sh_size / sizeof(Elf64_Sym_t));
			Elf64_Sym_t *syms = (Elf64_Sym_t*)(file_buf + shdrs[i].sh_offset);
			for (size_t s = 0; s < nsyms; s++)
			{
				uint8_t st_type = syms[s].st_info & 0xf;
				if (st_type == STT_FUNC && syms[s].st_size > 0 &&
				    syms[s].st_value >= text_addr && syms[s].st_value < text_addr + text_size)
				{
					uint64_t rel = syms[s].st_value - text_addr;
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
	}

	/* Fallback for stripped ELF binaries: discover internal CALL targets in .text */
	if (entry_count <= 1)
	{
		ZydisDecoder dec;
		ZydisDecoderInit(&dec, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64);
		ZydisDecodedInstruction instr;
		ZydisDecodedOperand operands[ZYDIS_MAX_OPERAND_COUNT];
		size_t off = 0;
		const uint8_t *text_ptr = file_buf + text_off;

		while (off < text_size)
		{
			if (ZYAN_SUCCESS(ZydisDecoderDecodeFull(&dec, text_ptr + off, text_size - off, &instr, operands)))
			{
				if (instr.mnemonic == ZYDIS_MNEMONIC_CALL && instr.operand_count_visible >= 1)
				{
					ZyanU64 target = 0;
					if (ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&instr, &operands[0], off, &target)) && target < text_size)
					{
						bool dup = false;
						for (size_t k = 0; k < entry_count; k++)
						{
							if (entries[k] == target)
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
							entries[entry_count++] = target;
						}
					}
				}
				off += instr.length;
			}
			else
			{
				off++;
			}
		}
	}

	if (entry_count == 0)
	{
		entries[entry_count++] = 0;
	}

	if (opts && opts->verbose && (opts->log_flags & META_LOG_SUMMARY))
	{
		printf("[*] ELF64 .text: vaddr=0x%" PRIx64 " offset=0x%" PRIx64 " size=%" PRIu64 " bytes (%zu functions)\n",
		       text_addr, text_off, text_size, entry_count);
	}

	MetaOptions local_opts = opts ? *opts : meta_default_options();
	local_opts.fit_in_place = true;

	MutatedPayload mutated = analyze_code_buffer(
		file_buf + text_off, (size_t)text_size,
		text_addr, entries, entry_count, &local_opts, false
	);
	free(entries);

	if (!mutated.code || mutated.size != text_size)
	{
		if (err_buf)
		{
			snprintf(err_buf, err_buf_size, "Code mutation failed for ELF64 .text");
		}
		free(mutated.code);
		return META_ERR_MUTATION_FAILED;
	}

	if (stats_out)
	{
		*stats_out = mutated.stats;
	}

	memcpy(file_buf + text_off, mutated.code, text_size);
	free(mutated.code);
	return META_OK;
}

int
rewrite_elf64_binary(const char *input_path, const char *output_path, bool verbose)
{
	MetaOptions opts = meta_default_options();
	opts.verbose = verbose;
	opts.format = META_FORMAT_ELF64;
	char err[256] = {0};
	if (meta_mutate_file(input_path, output_path, &opts, err, sizeof(err)) != META_OK)
	{
		fprintf(stderr, "[-] %s\n", err);
		return 1;
	}
	return 0;
}
