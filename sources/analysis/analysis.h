#ifndef ANALYSIS_H
#define ANALYSIS_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include <stdbool.h>
#include <Zydis/Zydis.h>
#include "metamorph.h"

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
#define REGISTER_FIRST_GENERAL_PURPOSE 0

#define ZYDIS_REG_START ZYDIS_REGISTER_RAX
#ifdef WD_x86_PAX_EXTENTION_SUPPORT
#define ZYDIS_REG_END   ZYDIS_REGISTER_R31
#else
#define ZYDIS_REG_END   ZYDIS_REGISTER_R15
#endif /* WD_x86_PAX_EXTENTION_SUPPORT */

typedef struct MetaInstruction {
	ZydisDecodedInstruction instr;
	ZydisDecodedOperand operands[ZYDIS_MAX_OPERAND_COUNT];
	uint8_t raw_bytes[15];
	uint8_t length;

	ZyanU64 original_addr;
	ZyanU64 target_abs_addr;
	bool has_branch_target;
	bool is_internal_branch;
	bool has_rip_rel;
	ZyanU64 rip_target_abs;

	uint32_t used_regs_mask;
	uint32_t modified_regs_mask;
	bool reads_flags;
	bool writes_flags;
	bool uses_high8_reg;
	bool uses_non_gpr;
	bool is_call;

	/* Optional encoder override for substitutions / junk instructions */
	bool has_custom_request;
	bool is_junk;
	bool was_reordered;
	ZydisEncoderRequest custom_request;
} MetaInstruction;

typedef struct BasicBlock {
	MetaInstruction *meta;
	size_t meta_count;
	ZyanU64 original_addr;
	ZyanU64 end_addr;
	ZyanU64 new_addr;

	struct BasicBlock *target;
	bool is_target_loop_back;
	struct BasicBlock *fallthrough;
	bool is_fallthrough_loop_back;

	size_t function_id;
	bool is_func_entry;

	uint32_t regs_read;
	uint32_t regs_write;
	uint32_t live_in;
	uint32_t live_out;

	bool flags_read;
	bool flags_write;
	bool flags_live_in;
	bool flags_live_out;

	ZydisRegister rename_map[ZYDIS_REGISTER_MAX_VALUE];
} BasicBlock;

typedef struct {
	BasicBlock **items;
	size_t size;
	size_t capacity;
} BlockVector;

typedef struct {
	uint8_t *code;
	size_t size;
	size_t alloc_size;
	bool is_mmap;
	MetaStats stats;
} MutatedPayload;

void	print_graph_cfg(ZydisFormatter* formatter, BasicBlock* bb, char* label);
void	print_mutated_cfg(ZydisFormatter* formatter, BasicBlock* bb, char* label);
void	print_graph_registers(BasicBlock* bb);
MutatedPayload	analyze_payload(uint8_t* data, size_t length);
MutatedPayload	analyze_code_buffer(uint8_t* data, size_t length, ZyanU64 runtime_base,
                                    const ZyanU64* entry_offsets, size_t entry_count,
                                    const MetaOptions* opts, bool analyze_only);

void	mutate_registers(BasicBlock *bb);
void	mutate_all(BlockVector *blocks, BasicBlock *entry, const MetaOptions *opts, MetaStats *stats);

uint32_t		get_reg_mask_bit(ZydisRegister reg);
ZydisRegister	get_reg_from_mask_bit(uint32_t bit_index);
bool			is_callee_saved(int reg_idx);

#endif /* ANALYSIS_H */
