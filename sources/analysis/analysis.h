#ifndef ANALYSIS_H
#define ANALYSIS_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include <stdbool.h>
#include <Zydis/Zydis.h>

typedef struct MetaInstructionList {
	ZydisDecodedInstruction instr;
	ZydisDecodedOperand operands[ZYDIS_MAX_OPERAND_COUNT];
	uint8_t raw_bytes[15];
	uint8_t length;

	uint32_t used_regs_mask;
	uint32_t modified_regs_mask;

	struct MetaInstruction *next;
} MetaInstructionList;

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
} BasicBlock;

typedef struct {
	BasicBlock **items;
	size_t size;
	size_t capacity;
} BlockVector;

void	print_graph_cfg(ZydisFormatter* formatter, BasicBlock* bb, char* label);
void	print_graph_registers(BasicBlock* bb);
void	analyze_payload(uint8_t* data, size_t length);

#endif /* ANALYSIS_H */