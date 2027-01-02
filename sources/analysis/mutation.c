#include "analysis.h"
#include <stdarg.h>
#include <stdlib.h>

const char* REGISTER_NAMES[] = {
	"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
	"r8",  "r9",  "r10", "r11", "r12", "r13", "r14", "r15",
#ifdef WD_x86_PAX_EXTENTION_SUPPORT
	"r16", "r17", "r18", "r19", "r20", "r21", "r22", "r23",
	"r24", "r25", "r26", "r27", "r28", "r29", "r30", "r31"
#endif /* WD_x86_PAX_EXTENTION_SUPPORT */
};

static void
meta_log(const MetaOptions *opts, const char *fmt, ...)
{
	if (!opts)
	{
		return;
	}
	bool want_muts = opts->verbose && (opts->log_flags & META_LOG_MUTATIONS);
	if (!want_muts && !opts->log_cb)
	{
		return;
	}

	va_list ap;
	va_start(ap, fmt);
	if (opts->log_cb)
	{
		char buf[512];
		vsnprintf(buf, sizeof(buf), fmt, ap);
		opts->log_cb(buf, opts->log_user_data);
	}
	else if (want_muts)
	{
		vprintf(fmt, ap);
	}
	va_end(ap);
}

static bool
should_mutate(const MetaOptions *opts)
{
	uint8_t rate = opts ? opts->mutation_rate : 100;
	if (rate >= 100)
	{
		return true;
	}
	if (rate == 0)
	{
		return false;
	}
	return (uint8_t)(rand() % 100) < rate;
}

static bool
is_offset_excluded(uint64_t addr, const MetaOptions *opts)
{
	if (!opts || !opts->excluded_offsets || opts->excluded_count == 0)
	{
		return false;
	}
	for (size_t i = 0; i < opts->excluded_count; i++)
	{
		if (opts->excluded_offsets[i] == addr)
		{
			return true;
		}
	}
	return false;
}

uint32_t
get_reg_mask_bit(ZydisRegister reg)
{
	if (reg == ZYDIS_REGISTER_NONE)
	{
		return 0;
	}

	ZydisRegister root = ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LONG_64, reg);
	if (root >= ZYDIS_REG_START && root <= ZYDIS_REG_END)
	{
		return (1u << (root - ZYDIS_REG_START));
	}
	return 0;
}

ZydisRegister
get_reg_from_mask_bit(uint32_t bit_index)
{
	if (bit_index >= MAX_COMMON_REGISTERS)
	{
		return ZYDIS_REGISTER_NONE;
	}
	return (ZydisRegister)(ZYDIS_REG_START + bit_index);
}

bool
is_callee_saved(int reg_idx)
{
	ZydisRegister reg = get_reg_from_mask_bit(reg_idx);
	return (reg == ZYDIS_REGISTER_R12 ||
	        reg == ZYDIS_REGISTER_R13 ||
	        reg == ZYDIS_REGISTER_R14 ||
	        reg == ZYDIS_REGISTER_R15 ||
	        reg == ZYDIS_REGISTER_RBX ||
	        reg == ZYDIS_REGISTER_RBP);
}

static bool
is_fixed_stack_reg(int reg_idx)
{
	ZydisRegister reg = get_reg_from_mask_bit(reg_idx);
	return (reg == ZYDIS_REGISTER_RSP || reg == ZYDIS_REGISTER_RBP);
}

/*
 * Returns bitmask of registers that appear as HIDDEN/IMPLICIT operands
 * (e.g., RAX/RDX in DIV/MUL, RCX in variable shifts, RSP in PUSH/POP).
 * These cannot be renamed without breaking instruction semantics.
 */
static uint32_t
get_hidden_regs_mask(const BasicBlock *bb)
{
	uint32_t hidden = 0;
	for (size_t i = 0; i < bb->meta_count; i++)
	{
		const MetaInstruction *m = &bb->meta[i];
		if (m->instr.mnemonic == ZYDIS_MNEMONIC_RET)
		{
			hidden |= get_reg_mask_bit(ZYDIS_REGISTER_RAX);
		}
		bool is_stack_op = (m->instr.mnemonic == ZYDIS_MNEMONIC_PUSH ||
		                    m->instr.mnemonic == ZYDIS_MNEMONIC_POP);
		for (int o = 0; o < m->instr.operand_count; o++)
		{
			if (m->operands[o].type == ZYDIS_OPERAND_TYPE_REGISTER &&
			    (is_stack_op || m->operands[o].visibility == ZYDIS_OPERAND_VISIBILITY_HIDDEN))
			{
				hidden |= get_reg_mask_bit(m->operands[o].reg.value);
			}
		}
	}
	return hidden;
}

static bool
block_has_high8(const BasicBlock *bb)
{
	for (size_t i = 0; i < bb->meta_count; i++)
	{
		if (bb->meta[i].uses_high8_reg)
		{
			return true;
		}
	}
	return false;
}

static int
get_new_random_reg(void)
{
	return rand() % REGISTER_COUNT;
}

/*
 * Collects the entire def-use web of `old_reg_bit` starting from `start_bb`
 * (traversing forward to successors where old_reg is live-in, and backward to
 * predecessors where old_reg is live-out so join-points stay consistent).
 */
static bool
collect_def_use_web(BlockVector *all_blocks, BasicBlock *start_bb, uint32_t old_reg_bit,
                    BasicBlock **web, int *web_count)
{
	*web_count = 0;
	web[(*web_count)++] = start_bb;

	for (int idx = 0; idx < *web_count; idx++)
	{
		BasicBlock *cur = web[idx];
		bool ends_with_call = (cur->meta_count > 0 && cur->meta[cur->meta_count - 1].is_call);

		/* Forward edges where old_reg flows out (do not cross function boundaries) */
		if (cur->live_out & old_reg_bit)
		{
			BasicBlock *t = (ends_with_call || (cur->target && cur->target->is_func_entry)) ? NULL : cur->target;
			BasicBlock *succs[2] = { t, cur->fallthrough };
			for (int s = 0; s < 2; s++)
			{
				BasicBlock *succ = succs[s];
				if (succ && (succ->live_in & old_reg_bit))
				{
					bool seen = false;
					for (int k = 0; k < *web_count; k++)
					{
						if (web[k] == succ)
						{
							seen = true;
							break;
						}
					}
					if (!seen)
					{
						if (*web_count >= 1024)
						{
							return false;
						}
						web[(*web_count)++] = succ;
					}
				}
			}
		}

		/* Backward edges if old_reg flows into cur (do not cross function boundaries) */
		if ((cur->live_in & old_reg_bit) && cur != start_bb && !cur->is_func_entry)
		{
			for (size_t b = 0; b < all_blocks->size; b++)
			{
				BasicBlock *pred = all_blocks->items[b];
				bool pred_calls = (pred->meta_count > 0 && pred->meta[pred->meta_count - 1].is_call);
				bool reaches = ((!pred_calls && pred->target == cur) || pred->fallthrough == cur);
				if (reaches && (pred->live_out & old_reg_bit))
				{
					bool seen = false;
					for (int k = 0; k < *web_count; k++)
					{
						if (web[k] == pred)
						{
							seen = true;
							break;
						}
					}
					if (!seen)
					{
						if (*web_count >= 1024)
						{
							return false;
						}
						web[(*web_count)++] = pred;
					}
				}
			}
		}
	}
	return true;
}

static bool
check_web_collision(BasicBlock **web, int web_count, uint32_t old_reg_bit, uint32_t target_reg_bit,
                    ZydisRegister old_reg, ZydisRegister new_reg)
{
	for (int i = 0; i < web_count; i++)
	{
		BasicBlock *bb = web[i];
		if (bb->is_func_entry && (bb->live_in & old_reg_bit))
		{
			return false;
		}
		for (size_t k = 0; k < bb->meta_count; k++)
		{
			if (bb->meta[k].is_call)
			{
				return false;
			}
		}
		uint32_t hidden = get_hidden_regs_mask(bb);
		if (hidden & old_reg_bit)
		{
			return false;
		}
		if (bb->rename_map[old_reg] != ZYDIS_REGISTER_NONE)
		{
			return false;
		}
		for (int r = 0; r < ZYDIS_REGISTER_MAX_VALUE; r++)
		{
			if (bb->rename_map[r] == new_reg)
			{
				return false;
			}
		}
		uint32_t collision_mask = bb->live_in | bb->live_out | bb->regs_read | bb->regs_write | hidden;
		if (collision_mask & target_reg_bit)
		{
			return false;
		}
	}
	return true;
}

static int
find_suitable_replacement(BasicBlock *bb, int old_reg_idx, uint32_t *used_mask, bool block_has_call,
                          bool is_global, BasicBlock **web, int web_count)
{
	if (is_fixed_stack_reg(old_reg_idx) || is_callee_saved(old_reg_idx))
	{
		return -1;
	}

	ZydisRegister old_reg = get_reg_from_mask_bit(old_reg_idx);
	bool callee = is_callee_saved(old_reg_idx);
	bool high8 = block_has_high8(bb);
	uint32_t hidden = get_hidden_regs_mask(bb);

	for (int attempts = 0; attempts < 64; attempts++)
	{
		int new_idx = get_new_random_reg();
		if (new_idx == old_reg_idx || is_fixed_stack_reg(new_idx))
		{
			continue;
		}

		/* Must preserve callee-saved vs caller-saved contract */
		if (callee != is_callee_saved(new_idx))
		{
			continue;
		}

		/* If block has CALL, never rename a register to a caller-saved one unless it's dead across CALL */
		if (block_has_call && !callee)
		{
			continue;
		}

		/* AH/BH/CH/DH are incompatible with REX-encoded registers (R8-R15, SPL-DIL) */
		if (high8 && new_idx >= 4)
		{
			continue;
		}

		uint32_t mask = (1u << new_idx);
		if ((bb->live_in | bb->live_out | bb->regs_read | bb->regs_write | hidden | *used_mask) & mask)
		{
			continue;
		}

		if (is_global)
		{
			ZydisRegister new_reg = get_reg_from_mask_bit(new_idx);
			if (!check_web_collision(web, web_count, (1u << old_reg_idx), mask, old_reg, new_reg))
			{
				continue;
			}
		}
		return new_idx;
	}
	return -1;
}

static void
global_register_swap_search(BlockVector *all_blocks, BasicBlock *bb, const MetaOptions *opts, MetaStats *stats)
{
	uint32_t block_replacement_mask = 0;
	for (int r = 0; r < ZYDIS_REGISTER_MAX_VALUE; r++)
	{
		if (bb->rename_map[r] != ZYDIS_REGISTER_NONE)
		{
			block_replacement_mask |= get_reg_mask_bit(bb->rename_map[r]);
		}
	}
	uint32_t hidden = get_hidden_regs_mask(bb);
	bool block_has_call = false;

	for (size_t inst_idx = 0; inst_idx < bb->meta_count; inst_idx++)
	{
		if (bb->meta[inst_idx].is_call)
		{
			block_has_call = true;
			break;
		}
	}

	for (int i = REGISTER_FIRST_GENERAL_PURPOSE; i < REGISTER_COUNT; i++)
	{
		if (is_fixed_stack_reg(i))
		{
			continue;
		}

		uint32_t mask = (1u << i);
		if (hidden & mask)
		{
			continue;
		}

		ZydisRegister old_reg = get_reg_from_mask_bit(i);
		if (bb->rename_map[old_reg] != ZYDIS_REGISTER_NONE)
		{
			block_replacement_mask |= get_reg_mask_bit(bb->rename_map[old_reg]);
			continue;
		}

		bool in = (bb->live_in & mask) != 0;
		bool out = (bb->live_out & mask) != 0;
		bool write = (bb->regs_write & mask) != 0;

		if (!in && write)
		{
			if (!should_mutate(opts))
			{
				continue;
			}

			BasicBlock *web[1024];
			int web_count = 0;
			if (out && !collect_def_use_web(all_blocks, bb, mask, web, &web_count))
			{
				continue;
			}

			int new_reg_idx = find_suitable_replacement(bb, i, &block_replacement_mask, block_has_call, out, web, web_count);
			if (new_reg_idx != -1)
			{
				ZydisRegister new_reg = get_reg_from_mask_bit(new_reg_idx);
				block_replacement_mask |= (1u << new_reg_idx);
				if (stats)
				{
					stats->regs_renamed++;
				}

				if (out)
				{
					meta_log(opts, " [GLOBAL] %s -> %s (Web: %d blocks)\n", REGISTER_NAMES[i], REGISTER_NAMES[new_reg_idx], web_count);
					for (int w = 0; w < web_count; w++)
					{
						web[w]->rename_map[old_reg] = new_reg;
					}
				}
				else
				{
					meta_log(opts, " [LOCAL]  %s -> %s\n", REGISTER_NAMES[i], REGISTER_NAMES[new_reg_idx]);
					bb->rename_map[old_reg] = new_reg;
				}
			}
		}
	}
}

/*
 * Pass 2: Instruction Substitution
 * Replaces eligible instructions with semantically equivalent ones
 * while respecting RFLAGS liveness.
 */
static void
substitute_instructions(BasicBlock *bb, const MetaOptions *opts, MetaStats *stats)
{
	/* Compute backward RFLAGS liveness per instruction */
	bool flags_live = bb->flags_live_out;
	bool *flags_live_after = calloc(bb->meta_count + 1, sizeof(bool));
	for (size_t idx = bb->meta_count; idx > 0; idx--)
	{
		size_t i = idx - 1;
		flags_live_after[i] = flags_live;
		if (bb->meta[i].writes_flags)
		{
			flags_live = false;
		}
		if (bb->meta[i].reads_flags)
		{
			flags_live = true;
		}
	}

	for (size_t i = 0; i < bb->meta_count; i++)
	{
		MetaInstruction *m = &bb->meta[i];
		if (m->has_custom_request || m->is_call || m->has_branch_target)
		{
			continue;
		}
		if (!should_mutate(opts))
		{
			continue;
		}

		ZydisMnemonic mn = m->instr.mnemonic;

		/* 1. xor reg, reg <-> sub reg, reg (when flags are dead) */
		if (mn == ZYDIS_MNEMONIC_XOR && !flags_live_after[i] &&
		    m->instr.operand_count_visible == 2 &&
		    m->operands[0].type == ZYDIS_OPERAND_TYPE_REGISTER &&
		    m->operands[1].type == ZYDIS_OPERAND_TYPE_REGISTER &&
		    m->operands[0].reg.value == m->operands[1].reg.value)
		{
			ZydisEncoderRequest req;
			if (ZYAN_SUCCESS(ZydisEncoderDecodedInstructionToEncoderRequest(
					&m->instr, m->operands, m->instr.operand_count_visible, &req)))
			{
				req.mnemonic = ZYDIS_MNEMONIC_SUB;
				m->custom_request = req;
				m->has_custom_request = true;
				if (stats)
				{
					stats->instrs_substituted++;
				}
				meta_log(opts, " [SUB]    0x%" PRIx64 ": xor -> sub\n", m->original_addr);
			}
		}
		/* 2. inc reg <-> add reg, 1 (when flags are dead) */
		else if (mn == ZYDIS_MNEMONIC_INC && !flags_live_after[i] &&
		         m->instr.operand_count_visible == 1 &&
		         m->operands[0].type == ZYDIS_OPERAND_TYPE_REGISTER)
		{
			ZydisEncoderRequest req;
			memset(&req, 0, sizeof(req));
			req.machine_mode = ZYDIS_MACHINE_MODE_LONG_64;
			req.mnemonic = ZYDIS_MNEMONIC_ADD;
			req.operand_count = 2;
			req.operands[0].type = ZYDIS_OPERAND_TYPE_REGISTER;
			req.operands[0].reg.value = m->operands[0].reg.value;
			req.operands[1].type = ZYDIS_OPERAND_TYPE_IMMEDIATE;
			req.operands[1].imm.s = 1;
			m->custom_request = req;
			m->has_custom_request = true;
			if (stats)
			{
				stats->instrs_substituted++;
			}
			meta_log(opts, " [SUB]    0x%" PRIx64 ": inc -> add 1\n", m->original_addr);
		}
		/* 3. test reg, reg -> or reg, reg (identical flags: ZF, SF, PF, CF=0, OF=0) */
		else if (mn == ZYDIS_MNEMONIC_TEST &&
		         m->instr.operand_count_visible == 2 &&
		         m->operands[0].type == ZYDIS_OPERAND_TYPE_REGISTER &&
		         m->operands[1].type == ZYDIS_OPERAND_TYPE_REGISTER &&
		         m->operands[0].reg.value == m->operands[1].reg.value)
		{
			ZydisEncoderRequest req;
			if (ZYAN_SUCCESS(ZydisEncoderDecodedInstructionToEncoderRequest(
					&m->instr, m->operands, m->instr.operand_count_visible, &req)))
			{
				req.mnemonic = ZYDIS_MNEMONIC_OR;
				m->custom_request = req;
				m->has_custom_request = true;
				if (stats)
				{
					stats->instrs_substituted++;
				}
				meta_log(opts, " [SUB]    0x%" PRIx64 ": test -> or\n", m->original_addr);
			}
		}
	}

	free(flags_live_after);
}

static bool
instr_touches_memory_or_stack(const MetaInstruction *m)
{
	if (m->instr.mnemonic == ZYDIS_MNEMONIC_PUSH ||
	    m->instr.mnemonic == ZYDIS_MNEMONIC_POP ||
	    m->instr.mnemonic == ZYDIS_MNEMONIC_LEAVE)
		return true;

	uint32_t sp_bp = get_reg_mask_bit(ZYDIS_REGISTER_RSP) | get_reg_mask_bit(ZYDIS_REGISTER_RBP);
	if ((m->used_regs_mask | m->modified_regs_mask) & sp_bp)
	{
		return true;
	}

	for (int i = 0; i < m->instr.operand_count; i++)
	{
		if (m->operands[i].type == ZYDIS_OPERAND_TYPE_MEMORY)
		{
			return true;
		}
	}
	return false;
}

static bool
can_swap_adjacent(const MetaInstruction *a, const MetaInstruction *b)
{
	if (a->is_call || b->is_call || a->has_branch_target || b->has_branch_target)
	{
		return false;
	}
	if (a->uses_non_gpr || b->uses_non_gpr)
	{
		return false;
	}
	if (a->instr.mnemonic == ZYDIS_MNEMONIC_RET || b->instr.mnemonic == ZYDIS_MNEMONIC_RET)
	{
		return false;
	}
	if (instr_touches_memory_or_stack(a) || instr_touches_memory_or_stack(b))
	{
		return false;
	}

	/* Data dependencies (RAW, WAR, WAW) */
	if ((a->modified_regs_mask & b->used_regs_mask) != 0)
	{
		return false;
	}
	if ((a->used_regs_mask & b->modified_regs_mask) != 0)
	{
		return false;
	}
	if ((a->modified_regs_mask & b->modified_regs_mask) != 0)
	{
		return false;
	}

	/* RFLAGS dependencies */
	if (a->writes_flags && (b->reads_flags || b->writes_flags))
	{
		return false;
	}
	if (b->writes_flags && a->reads_flags)
	{
		return false;
	}

	return true;
}

/*
 * Pass 3: Instruction Reordering
 * Permutes adjacent independent instructions inside a basic block.
 */
static void
reorder_instructions(BasicBlock *bb, const MetaOptions *opts, MetaStats *stats)
{
	if (bb->meta_count < 2)
	{
		return;
	}

	for (size_t i = 0; i + 1 < bb->meta_count; i++)
	{
		if (can_swap_adjacent(&bb->meta[i], &bb->meta[i + 1]) &&
		    (rand() % 2 == 0) && should_mutate(opts))
		{
			MetaInstruction tmp = bb->meta[i];
			bb->meta[i] = bb->meta[i + 1];
			bb->meta[i + 1] = tmp;

			/* Preserve original_addr ordering for block entry/jump target mapping */
			ZyanU64 addr_a = bb->meta[i + 1].original_addr;
			ZyanU64 addr_b = bb->meta[i].original_addr;
			bb->meta[i].original_addr = addr_a;
			bb->meta[i + 1].original_addr = addr_b;
			bb->meta[i].was_reordered = true;
			bb->meta[i + 1].was_reordered = true;

			if (stats)
			{
				stats->instrs_reordered++;
			}
			meta_log(opts, " [REORD]  0x%" PRIx64 " <-> 0x%" PRIx64 "\n", addr_a, addr_b);
			i++; /* Skip next to avoid double-swapping the same pair */
		}
	}
}

/*
 * Pass 4: Dead Code / Junk Insertion
 * Inserts semantically neutral instructions on dead registers when RFLAGS is dead.
 */
static void
insert_dead_code(BasicBlock *bb, const MetaOptions *opts, MetaStats *stats)
{
	if (bb->meta_count == 0)
	{
		return;
	}

	uint8_t max_junk = (opts && opts->max_junk_per_block > 0) ? opts->max_junk_per_block : 1;
	uint8_t inserted = 0;

	uint32_t *live_before = calloc(bb->meta_count + 1, sizeof(uint32_t));
	bool *flags_live_before = calloc(bb->meta_count + 1, sizeof(bool));

	uint32_t live = bb->live_out;
	bool flive = bb->flags_live_out;
	for (size_t idx = bb->meta_count; idx > 0; idx--)
	{
		size_t i = idx - 1;
		live = bb->meta[i].used_regs_mask | (live & ~bb->meta[i].modified_regs_mask);
		flive = bb->meta[i].reads_flags || (flive && !bb->meta[i].writes_flags);
		live_before[i] = live;
		flags_live_before[i] = flive;
	}

	uint32_t sp_bp = get_reg_mask_bit(ZYDIS_REGISTER_RSP) | get_reg_mask_bit(ZYDIS_REGISTER_RBP);

	/* Insert at most 1 junk instruction per block to keep output clean */
	for (size_t i = 0; i < bb->meta_count; i++)
	{
		if (bb->meta[i].has_branch_target || bb->meta[i].is_call)
		{
			continue;
		}

		uint32_t dead_mask = ((1u << 16) - 1) & ~live_before[i] & ~sp_bp;
		/* Also avoid registers already renamed in this block */
		for (int r = 0; r < 16; r++)
		{
			ZydisRegister reg = get_reg_from_mask_bit(r);
			if (bb->rename_map[reg] != ZYDIS_REGISTER_NONE)
			{
				dead_mask &= ~(1u << r);
				dead_mask &= ~get_reg_mask_bit(bb->rename_map[reg]);
			}
		}

		if (dead_mask != 0 && !flags_live_before[i] && (rand() % 3 == 0) && should_mutate(opts))
		{
			int dead_idx = -1;
			for (int r = 0; r < 16; r++)
			{
				if (dead_mask & (1u << r))
				{
					dead_idx = r;
					break;
				}
			}
			if (dead_idx != -1)
			{
				ZydisRegister dead_reg = get_reg_from_mask_bit(dead_idx);
				MetaInstruction junk;
				memset(&junk, 0, sizeof(junk));
				junk.original_addr = bb->meta[i].original_addr;
				junk.has_custom_request = true;
				junk.is_junk = true;
				junk.custom_request.machine_mode = ZYDIS_MACHINE_MODE_LONG_64;
				junk.custom_request.mnemonic = ZYDIS_MNEMONIC_ADD;
				junk.custom_request.operand_count = 2;
				junk.custom_request.operands[0].type = ZYDIS_OPERAND_TYPE_REGISTER;
				junk.custom_request.operands[0].reg.value = dead_reg;
				junk.custom_request.operands[1].type = ZYDIS_OPERAND_TYPE_IMMEDIATE;
				junk.custom_request.operands[1].imm.s = 0;

				ZyanUSize len = 15;
				if (ZYAN_SUCCESS(ZydisEncoderEncodeInstruction(&junk.custom_request, junk.raw_bytes, &len)))
				{
					junk.length = (uint8_t)len;
					ZydisDecoder dec;
					ZydisDecoderInit(&dec, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64);
					ZydisDecoderDecodeFull(&dec, junk.raw_bytes, junk.length, &junk.instr, junk.operands);

					bb->meta = realloc(bb->meta, sizeof(MetaInstruction) * (bb->meta_count + 1));
					memmove(&bb->meta[i + 1], &bb->meta[i], sizeof(MetaInstruction) * (bb->meta_count - i));
					bb->meta[i] = junk;
					bb->meta_count++;
					if (stats)
					{
						stats->junk_inserted++;
					}
					meta_log(opts, " [JUNK]   0x%" PRIx64 ": inserted add %s, 0\n",
					         junk.original_addr, REGISTER_NAMES[dead_idx]);
					inserted++;
					if (inserted >= max_junk)
					{
						break;
					}
					i++;
				}
			}
		}
	}

	free(live_before);
	free(flags_live_before);
}

void
mutate_registers(BasicBlock *bb)
{
	if (!bb)
	{
		return;
	}
	BlockVector single = { &bb, 1, 1 };
	global_register_swap_search(&single, bb, NULL, NULL);
}

void
mutate_all(BlockVector *blocks, BasicBlock *entry, const MetaOptions *opts, MetaStats *stats)
{
	(void)entry;
	bool do_rename = !opts || opts->enable_renaming;
	bool do_sub    = !opts || opts->enable_substitution;
	bool do_reord  = !opts || opts->enable_reordering;
	bool do_junk   = opts && opts->enable_dead_code && !opts->fit_in_place;

	for (size_t i = 0; i < blocks->size; i++)
	{
		BasicBlock *bb = blocks->items[i];
		if (is_offset_excluded(bb->original_addr, opts))
		{
			continue;
		}

		meta_log(opts, "\n--- Mutating Block 0x%" PRIx64 " (%zu instrs) ---\n", bb->original_addr, bb->meta_count);
		if (do_rename)
		{
			global_register_swap_search(blocks, bb, opts, stats);
		}
		if (do_sub)
		{
			substitute_instructions(bb, opts, stats);
		}
		if (do_reord)
		{
			reorder_instructions(bb, opts, stats);
		}
		if (do_junk)
		{
			insert_dead_code(bb, opts, stats);
		}
	}
	meta_log(opts, "\nAll mutation passes completed.\n");
}
