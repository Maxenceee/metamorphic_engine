#ifndef ANALYSIS_H
#define ANALYSIS_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include <stdbool.h>
#include <Zydis/Zydis.h>

static const char* REGISTER_NAMES[] = {
	"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
	"r8",  "r9",  "r10", "r11", "r12", "r13", "r14", "r15",
	"r16", "r17", "r18", "r19", "r20", "r21", "r22", "r23",
	"r24", "r25", "r26", "r27", "r28", "r29", "r30", "r31"
};
#define REGISTER_COUNT 32
#define REGISTER_FIRST_GENERAL_PURPOSE 8 // R8 à R31 sont les registres généraux disponibles pour la mutation
#define ZYDIS_REG_START ZYDIS_REGISTER_RAX
#define ZYDIS_REG_END   ZYDIS_REGISTER_R15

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

	// Rename tavle for 'in-block' register mutation,
	// mapping original register index to new register index (or -1 if not replaced)
	int local_rename_map[REGISTER_COUNT];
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

#endif /* ANALYSIS_H */