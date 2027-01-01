#ifndef ELF_REWRITER_H
#define ELF_REWRITER_H

#include <stdbool.h>
#include <stdint.h>

#define ELF_MAGIC0 0x7f
#define ELF_MAGIC1 'E'
#define ELF_MAGIC2 'L'
#define ELF_MAGIC3 'F'
#define ELFCLASS64 2
#define EM_X86_64  62
#define SHT_SYMTAB 2
#define SHT_DYNSYM 11
#define STT_FUNC   2

typedef struct {
	uint8_t  e_ident[16];
	uint16_t e_type;
	uint16_t e_machine;
	uint32_t e_version;
	uint64_t e_entry;
	uint64_t e_phoff;
	uint64_t e_shoff;
	uint32_t e_flags;
	uint16_t e_ehsize;
	uint16_t e_phentsize;
	uint16_t e_phnum;
	uint16_t e_shentsize;
	uint16_t e_shnum;
	uint16_t e_shstrndx;
} Elf64_Ehdr_t;

typedef struct {
	uint32_t sh_name;
	uint32_t sh_type;
	uint64_t sh_flags;
	uint64_t sh_addr;
	uint64_t sh_offset;
	uint64_t sh_size;
	uint32_t sh_link;
	uint32_t sh_info;
	uint64_t sh_addralign;
	uint64_t sh_entsize;
} Elf64_Shdr_t;

typedef struct {
	uint32_t st_name;
	uint8_t  st_info;
	uint8_t  st_other;
	uint16_t st_shndx;
	uint64_t st_value;
	uint64_t st_size;
} Elf64_Sym_t;

#include "metamorph.h"

int rewrite_elf64_binary(const char *input_path, const char *output_path, bool verbose);
MetaStatus rewrite_elf64_buffer(uint8_t *file_buf, size_t file_size, const MetaOptions *opts,
                                MetaStats *stats_out, char *err_buf, size_t err_buf_size);

#endif /* ELF_REWRITER_H */
