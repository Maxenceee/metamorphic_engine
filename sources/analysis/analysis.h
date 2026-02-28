#ifndef ANALYSIS_H
#define ANALYSIS_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include <stdbool.h>
#include <Zydis/Zydis.h>


// If x86 PAX extensions are supported, we have more registers
// available for mutation (R8-R31), otherwise we are limited to R8-R15.
#ifdef WD_x86_PAX_EXTENTION_SUPPORT
#define MAX_COMMON_REGISTERS 32
#else
#define MAX_COMMON_REGISTERS 16
#endif /* WD_x86_PAX_EXTENTION_SUPPORT */

static const char* REGISTER_NAMES[] = {
	"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
	"r8",  "r9",  "r10", "r11", "r12", "r13", "r14", "r15",
#ifdef WD_x86_PAX_EXTENTION_SUPPORT
	"r16", "r17", "r18", "r19", "r20", "r21", "r22", "r23",
	"r24", "r25", "r26", "r27", "r28", "r29", "r30", "r31"
#endif /* WD_x86_PAX_EXTENTION_SUPPORT */
};
#define REGISTER_COUNT MAX_COMMON_REGISTERS
#define REGISTER_FIRST_GENERAL_PURPOSE 10

#define ZYDIS_REG_START ZYDIS_REGISTER_RAX
#ifdef WD_x86_PAX_EXTENTION_SUPPORT
#define ZYDIS_REG_END   ZYDIS_REGISTER_R31
#else
#define ZYDIS_REG_END   ZYDIS_REGISTER_R15
#endif /* WD_x86_PAX_EXTENTION_SUPPORT */

typedef struct {
    ZydisRegister source_phys; // Le registre physique à la sortie du Bloc A
    ZydisRegister dest_phys;   // Le registre physique attendu à l'entrée du Bloc B
    ZydisRegister logical;      // Le registre original (ex: RAX)
} RegisterLink;

typedef struct MetaInstruction {
	ZydisDecodedInstruction instr;
	ZydisDecodedOperand operands[ZYDIS_MAX_OPERAND_COUNT];
	uint8_t raw_bytes[15];
	uint8_t length;

	uint32_t used_regs_mask;
	uint32_t modified_regs_mask;
} MetaInstruction;

typedef struct BasicBlock {
	MetaInstruction *meta;
	size_t meta_count;
	ZyanU64 original_addr;

	struct BasicBlock *target;
	bool is_target_loop_back;
	struct BasicBlock *fallthrough;
	bool is_fallthrough_loop_back;

	uint32_t regs_read;
	uint32_t regs_write;
	uint32_t live_in;
	uint32_t live_out;

	ZydisRegister rename_map[ZYDIS_REGISTER_MAX_VALUE];
} BasicBlock;

typedef struct {
	BasicBlock **items;
	size_t size;
	size_t capacity;
} BlockVector;

void	print_graph_cfg(ZydisFormatter* formatter, BasicBlock* bb, char* label);
void	print_graph_registers(BasicBlock* bb);
void	analyze_payload(uint8_t* data, size_t length);

void	mutate_registers(BasicBlock *bb);

uint32_t		get_reg_mask_bit(ZydisRegister reg);
ZydisRegister	get_reg_from_mask_bit(uint32_t bit_index);

#endif /* ANALYSIS_H */