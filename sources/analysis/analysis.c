#include <unistd.h>
#include <sys/mman.h>
#ifndef MAP_ANON
#define MAP_ANON MAP_ANONYMOUS
#endif
#include <Zydis/Utils.h>
#include "analysis.h"
#include "vector/vector.h"

static BlockVector cache = {NULL, 0, 0};

void
add_to_cache(BasicBlock *bb)
{
	if (cache.size >= cache.capacity)
	{
		cache.capacity = cache.capacity == 0 ? 16 : cache.capacity * 2;
		cache.items = realloc(cache.items, sizeof(BasicBlock*) * cache.capacity);
	}
	cache.items[cache.size++] = bb;
}

BasicBlock*
find_in_cache(ZyanU64 addr)
{
	for (size_t i = 0; i < cache.size; i++)
	{
		if (cache.items[i]->original_addr == addr)
		{
			return cache.items[i];
		}
	}
	return NULL;
}

void
clear_cache(void)
{
	for (size_t i = 0; i < cache.size; i++)
	{
		if (cache.items[i])
		{
			free(cache.items[i]->meta);
			free(cache.items[i]);
		}
	}
	if (cache.items)
	{
		free(cache.items);
	}
	cache = (BlockVector){NULL, 0, 0};
}

static int
cmp_u64(const void *a, const void *b)
{
	ZyanU64 va = *(const ZyanU64*)a;
	ZyanU64 vb = *(const ZyanU64*)b;
	return (va < vb) ? -1 : (va > vb ? 1 : 0);
}

static bool
is_high8_reg(ZydisRegister reg)
{
	return (reg == ZYDIS_REGISTER_AH || reg == ZYDIS_REGISTER_CH ||
			reg == ZYDIS_REGISTER_DH || reg == ZYDIS_REGISTER_BH);
}

static uint32_t
get_caller_saved_mask(void)
{
	return get_reg_mask_bit(ZYDIS_REGISTER_RAX) |
	       get_reg_mask_bit(ZYDIS_REGISTER_RCX) |
	       get_reg_mask_bit(ZYDIS_REGISTER_RDX) |
	       get_reg_mask_bit(ZYDIS_REGISTER_RSI) |
	       get_reg_mask_bit(ZYDIS_REGISTER_RDI) |
	       get_reg_mask_bit(ZYDIS_REGISTER_R8)  |
	       get_reg_mask_bit(ZYDIS_REGISTER_R9)  |
	       get_reg_mask_bit(ZYDIS_REGISTER_R10) |
	       get_reg_mask_bit(ZYDIS_REGISTER_R11);
}

static uint32_t
get_abi_arg_mask(void)
{
	return get_reg_mask_bit(ZYDIS_REGISTER_RDI) |
	       get_reg_mask_bit(ZYDIS_REGISTER_RSI) |
	       get_reg_mask_bit(ZYDIS_REGISTER_RDX) |
	       get_reg_mask_bit(ZYDIS_REGISTER_RCX) |
	       get_reg_mask_bit(ZYDIS_REGISTER_R8)  |
	       get_reg_mask_bit(ZYDIS_REGISTER_R9)  |
	       get_reg_mask_bit(ZYDIS_REGISTER_RAX);
}

void
compute_block_registers(BasicBlock* bb)
{
	if (!bb)
	{
		return;
	}

	uint32_t current_read = 0;
	uint32_t current_write = 0;
	bool flags_read = false;
	bool flags_write = false;

	for (size_t i = 0; i < bb->meta_count; i++)
	{
		MetaInstruction* meta = &bb->meta[i];

		uint32_t read_before_write = meta->used_regs_mask & ~current_write;
		current_read |= read_before_write;
		current_write |= meta->modified_regs_mask;

		if (meta->reads_flags && !flags_write)
		{
			flags_read = true;
		}
		if (meta->writes_flags)
		{
			flags_write = true;
		}
	}

	bb->regs_read = current_read;
	bb->regs_write = current_write;
	bb->flags_read = flags_read;
	bb->flags_write = flags_write;
}

void
analyze_liveness(Vector* all_blocks)
{
	for (size_t i = 0; i < vector_size(all_blocks); i++)
	{
		BasicBlock* bb = vector_get(all_blocks, i);
		bb->live_in = 0;
		bb->live_out = 0;
		bb->flags_live_in = false;
		bb->flags_live_out = false;
	}

	bool changed = true;
	while (changed)
	{
		changed = false;

		for (size_t i = 0; i < vector_size(all_blocks); i++)
		{
			BasicBlock* bb = vector_get(all_blocks, i);

			uint32_t new_live_out = 0;
			bool new_flags_out = false;

			if (bb->target)
			{
				new_live_out |= bb->target->live_in;
				new_flags_out |= bb->target->flags_live_in;
			}
			if (bb->fallthrough)
			{
				new_live_out |= bb->fallthrough->live_in;
				new_flags_out |= bb->fallthrough->flags_live_in;
			}

			bb->live_out = new_live_out;
			bb->flags_live_out = new_flags_out;

			uint32_t new_live_in = bb->regs_read | (bb->live_out & ~bb->regs_write);
			bool new_flags_in = bb->flags_read || (bb->flags_live_out && !bb->flags_write);

			if (new_live_in != bb->live_in || new_flags_in != bb->flags_live_in)
			{
				bb->live_in = new_live_in;
				bb->flags_live_in = new_flags_in;
				changed = true;
			}
		}
	}
}

void
fill_meta_instruction(MetaInstruction *meta, ZydisDecodedInstruction *instr, ZydisDecodedOperand *operands,
                      uint8_t *payload_base, ZyanU64 runtime_base, ZyanU64 offset)
{
	memset(meta, 0, sizeof(*meta));
	meta->instr = *instr;
	memcpy(meta->operands, operands, sizeof(ZydisDecodedOperand) * instr->operand_count);
	memcpy(meta->raw_bytes, payload_base + offset, instr->length);
	meta->length = instr->length;
	meta->original_addr = offset;

	if (instr->cpu_flags)
	{
		meta->reads_flags = (instr->cpu_flags->tested != 0);
		meta->writes_flags = ((instr->cpu_flags->modified | instr->cpu_flags->set_0 |
		                       instr->cpu_flags->set_1 | instr->cpu_flags->undefined) != 0);
	}

	bool is_zeroing_idiom = ((instr->mnemonic == ZYDIS_MNEMONIC_XOR || instr->mnemonic == ZYDIS_MNEMONIC_SUB) &&
	                         instr->operand_count_visible >= 2 &&
	                         operands[0].type == ZYDIS_OPERAND_TYPE_REGISTER &&
	                         operands[1].type == ZYDIS_OPERAND_TYPE_REGISTER &&
	                         operands[0].reg.value == operands[1].reg.value);

	for (int i = 0; i < instr->operand_count; i++)
	{
		const ZydisDecodedOperand* op = &meta->operands[i];

		if (op->type == ZYDIS_OPERAND_TYPE_REGISTER)
		{
			if (is_high8_reg(op->reg.value))
			{
				meta->uses_high8_reg = true;
			}

			uint32_t bit = get_reg_mask_bit(op->reg.value);
			if (bit == 0)
			{
				if (op->reg.value != ZYDIS_REGISTER_RIP && op->reg.value != ZYDIS_REGISTER_RFLAGS &&
				    op->reg.value != ZYDIS_REGISTER_EFLAGS && op->reg.value != ZYDIS_REGISTER_FLAGS)
					meta->uses_non_gpr = true;
				continue;
			}

			if (op->actions & ZYDIS_OPERAND_ACTION_READ)
			{
				if (!is_zeroing_idiom)
				{
					meta->used_regs_mask |= bit;
				}
			}

			if (op->actions & ZYDIS_OPERAND_ACTION_WRITE)
			{
				/* 8-bit and 16-bit writes preserve upper bits of the 64-bit register */
				if (op->size <= 16 && !is_zeroing_idiom)
				{
					meta->used_regs_mask |= bit;
				}
				meta->modified_regs_mask |= bit;
			}
		}
		else if (op->type == ZYDIS_OPERAND_TYPE_MEMORY)
		{
			if (op->mem.base == ZYDIS_REGISTER_RIP)
			{
				ZyanU64 abs_mem = 0;
				if (ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(instr, op, runtime_base + offset, &abs_mem)))
				{
					meta->has_rip_rel = true;
					meta->rip_target_abs = abs_mem;
				}
			}
			else if (op->mem.base != ZYDIS_REGISTER_NONE)
			{
				meta->used_regs_mask |= get_reg_mask_bit(op->mem.base);
			}

			if (op->mem.index != ZYDIS_REGISTER_NONE)
			{
				meta->used_regs_mask |= get_reg_mask_bit(op->mem.index);
			}
		}
	}

	if (instr->mnemonic == ZYDIS_MNEMONIC_RET)
	{
		/* ABI: RET consumes the return value in RAX */
		meta->used_regs_mask |= get_reg_mask_bit(ZYDIS_REGISTER_RAX);
	}
	else if (instr->mnemonic == ZYDIS_MNEMONIC_CALL)
	{
		meta->is_call = true;
		meta->writes_flags = true;
		/* ABI: CALL clobbers all caller-saved registers */
		meta->modified_regs_mask |= get_caller_saved_mask();

		ZyanU64 rel_target = 0;
		if (instr->operand_count_visible >= 1 &&
		    ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(instr, &operands[0], offset, &rel_target)))
		{
			meta->has_branch_target = true;
			meta->target_abs_addr = rel_target;
		}
		if (!meta->is_internal_branch)
		{
			meta->used_regs_mask |= get_abi_arg_mask();
		}
	}
	else if (instr->mnemonic == ZYDIS_MNEMONIC_JMP || instr->meta.category == ZYDIS_CATEGORY_COND_BR)
	{
		ZyanU64 rel_target = 0;
		if (instr->operand_count_visible >= 1 &&
		    ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(instr, &operands[0], offset, &rel_target)))
		{
			meta->has_branch_target = true;
			meta->target_abs_addr = rel_target;
		}
	}
}

/*
 * Two-pass CFG builder:
 * 1. Discover all basic block leaders (prevents overlapping blocks on mid-block jumps).
 * 2. Decode each disjoint block up to the next leader or control-flow terminator.
 * 3. Link target/fallthrough edges and tag internal CALL targets as separate functions.
 */
static BasicBlock*
build_cfg(uint8_t *payload, size_t size, ZyanU64 runtime_base, const ZyanU64 *entry_offsets, size_t entry_count)
{
	ZydisDecoder decoder;
	ZydisDecoderInit(&decoder, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64);

	size_t cap = (entry_count > 32) ? entry_count * 2 : 64;
	size_t leader_count = 0;
	ZyanU64 *leaders = malloc(sizeof(ZyanU64) * cap);
	ZyanU64 *worklist = malloc(sizeof(ZyanU64) * cap);
	size_t wl_count = 0;
	size_t wl_cap = cap;

	/* Helper macro to add a leader if valid and not already present */
	#define ADD_LEADER(addr_val) do { \
		ZyanU64 _a = (addr_val); \
		if (_a < size) { \
			bool _found = false; \
			for (size_t _k = 0; _k < leader_count; _k++) { \
				if (leaders[_k] == _a) { _found = true; break; } \
			} \
			if (!_found) { \
				if (leader_count >= cap) { cap *= 2; leaders = realloc(leaders, sizeof(ZyanU64) * cap); } \
				leaders[leader_count++] = _a; \
				if (wl_count >= wl_cap) { wl_cap *= 2; worklist = realloc(worklist, sizeof(ZyanU64) * wl_cap); } \
				worklist[wl_count++] = _a; \
			} \
		} \
	} while (0)

	for (size_t e = 0; e < entry_count; e++)
	{
		ADD_LEADER(entry_offsets[e]);
	}
	if (leader_count == 0)
	{
		ADD_LEADER(0);
	}

	/* Pass 1: Discover all reachable leaders */
	bool *visited_byte = calloc(size + 1, sizeof(bool));
	for (size_t w = 0; w < wl_count; w++)
	{
		ZyanUSize offset = worklist[w];
		ZydisDecodedInstruction instr;
		ZydisDecodedOperand operands[ZYDIS_MAX_OPERAND_COUNT];

		while (offset < size && !visited_byte[offset] &&
		       ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder, payload + offset, size - offset, &instr, operands)))
		{
			visited_byte[offset] = true;
			ZyanU64 instr_addr = offset;
			offset += instr.length;

			if (instr.mnemonic == ZYDIS_MNEMONIC_RET)
			{
				break;
			}

			if (instr.mnemonic == ZYDIS_MNEMONIC_CALL)
			{
				ZyanU64 target_addr = 0;
				if (ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&instr, &operands[0], instr_addr, &target_addr)) && target_addr < size)
				{
					ADD_LEADER(target_addr);
				}
				ADD_LEADER(offset);
				break;
			}

			if (instr.mnemonic == ZYDIS_MNEMONIC_JMP)
			{
				ZyanU64 target_addr = 0;
				if (ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&instr, &operands[0], instr_addr, &target_addr)) && target_addr < size)
				{
					ADD_LEADER(target_addr);
				}
				break;
			}

			if (instr.meta.category == ZYDIS_CATEGORY_COND_BR)
			{
				ZyanU64 target_addr = 0;
				if (ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&instr, &operands[0], instr_addr, &target_addr)) && target_addr < size)
				{
					ADD_LEADER(target_addr);
				}
				ADD_LEADER(offset);
				break;
			}
		}
	}
	free(visited_byte);
	free(worklist);
	#undef ADD_LEADER

	qsort(leaders, leader_count, sizeof(ZyanU64), cmp_u64);

	/* Pass 2: Decode disjoint basic blocks */
	for (size_t i = 0; i < leader_count; i++)
	{
		ZyanU64 start = leaders[i];
		ZyanU64 next_leader = (i + 1 < leader_count) ? leaders[i + 1] : size;

		BasicBlock *bb = calloc(1, sizeof(BasicBlock));
		bb->original_addr = start;
		add_to_cache(bb);

		MetaInstruction *meta_array = NULL;
		size_t meta_count = 0;
		ZyanUSize offset = start;

		ZydisDecodedInstruction instr;
		ZydisDecodedOperand operands[ZYDIS_MAX_OPERAND_COUNT];

		while (offset < next_leader && offset < size &&
		       ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder, payload + offset, size - offset, &instr, operands)))
		{
			meta_array = realloc(meta_array, sizeof(MetaInstruction) * (meta_count + 1));
			MetaInstruction *m = &meta_array[meta_count++];

			fill_meta_instruction(m, &instr, operands, payload, runtime_base, offset);

			if (m->has_branch_target && m->target_abs_addr < size)
			{
				m->is_internal_branch = true;
			}
			else if ((m->is_call || m->instr.mnemonic == ZYDIS_MNEMONIC_JMP) && m->has_branch_target)
			{
				/* External call or tail-call JMP: convert to actual runtime address & mark ABI args */
				m->is_call = true;
				ZyanU64 ext_addr = 0;
				if (ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&instr, &operands[0], runtime_base + offset, &ext_addr)))
				{
					m->target_abs_addr = ext_addr;
				}
				m->used_regs_mask |= get_abi_arg_mask();
			}

			offset += instr.length;

			if (instr.mnemonic == ZYDIS_MNEMONIC_RET ||
			    instr.mnemonic == ZYDIS_MNEMONIC_JMP ||
			    instr.mnemonic == ZYDIS_MNEMONIC_CALL ||
			    instr.meta.category == ZYDIS_CATEGORY_COND_BR)
			{
				break;
			}
		}

		bb->meta = meta_array;
		bb->meta_count = meta_count;
		bb->end_addr = offset;
	}
	free(leaders);

	/* Mark all known function entries before linking edges */
	for (size_t e = 0; e < entry_count; e++)
	{
		BasicBlock *fe = find_in_cache(entry_offsets[e]);
		if (fe)
		{
			fe->is_func_entry = true;
		}
	}

	/* Pass 3: Link edges */
	for (size_t i = 0; i < cache.size; i++)
	{
		BasicBlock *bb = cache.items[i];
		if (bb->meta_count == 0)
		{
			continue;
		}

		MetaInstruction *last = &bb->meta[bb->meta_count - 1];
		ZydisMnemonic mn = last->instr.mnemonic;

		if (mn == ZYDIS_MNEMONIC_RET)
		{
			continue;
		}

		if (mn == ZYDIS_MNEMONIC_CALL)
		{
			if (last->is_internal_branch)
			{
				bb->target = find_in_cache(last->target_abs_addr);
				if (bb->target)
				{
					bb->target->is_func_entry = true;
					bb->is_target_loop_back = (bb->target->original_addr <= bb->original_addr);
				}
			}
			bb->fallthrough = find_in_cache(bb->end_addr);
			if (bb->fallthrough)
			{
				bb->is_fallthrough_loop_back = (bb->fallthrough->original_addr <= bb->original_addr);
			}
		}
		else if (mn == ZYDIS_MNEMONIC_JMP)
		{
			if (last->is_internal_branch)
			{
				bb->target = find_in_cache(last->target_abs_addr);
				if (bb->target)
				{
					bb->is_target_loop_back = (bb->target->original_addr <= bb->original_addr);
					if (bb->target->is_func_entry)
					{
						last->is_call = true;
						last->used_regs_mask |= get_abi_arg_mask();
					}
				}
			}
		}
		else if (last->instr.meta.category == ZYDIS_CATEGORY_COND_BR)
		{
			if (last->is_internal_branch)
			{
				bb->target = find_in_cache(last->target_abs_addr);
				if (bb->target)
				{
					bb->is_target_loop_back = (bb->target->original_addr <= bb->original_addr);
				}
			}
			bb->fallthrough = find_in_cache(bb->end_addr);
			if (bb->fallthrough)
			{
				bb->is_fallthrough_loop_back = (bb->fallthrough->original_addr <= bb->original_addr);
			}
		}
		else
		{
			/* Block ended because it hit the next leader */
			bb->fallthrough = find_in_cache(bb->end_addr);
			if (bb->fallthrough)
			{
				bb->is_fallthrough_loop_back = (bb->fallthrough->original_addr <= bb->original_addr);
			}
		}
	}

	BasicBlock *entry = find_in_cache(entry_count > 0 ? entry_offsets[0] : 0);
	if (!entry && cache.size > 0)
	{
		entry = cache.items[0];
	}
	if (entry)
	{
		entry->is_func_entry = true;
	}
	return entry;
}

void
collect_recursive(BasicBlock* bb, Vector* all_blocks)
{
	if (!bb)
	{
		return;
	}

	for (size_t i = 0; i < vector_size(all_blocks); i++)
	{
		if (vector_get(all_blocks, i) == bb)
		{
			return;
		}
	}

	vector_push_back(all_blocks, bb);
	collect_recursive(bb->target, all_blocks);
	collect_recursive(bb->fallthrough, all_blocks);
}

Vector*
get_all_blocks_from_graph(BasicBlock* root)
{
	Vector* all_blocks = vector_new(sizeof(BasicBlock*), 16);
	collect_recursive(root, all_blocks);
	return all_blocks;
}

static ZydisRegister
remap_register_preserving_width(ZydisRegister orig_reg, const ZydisRegister rename_map[ZYDIS_REGISTER_MAX_VALUE])
{
	ZydisRegister canonical = ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LONG_64, orig_reg);
	if (canonical == ZYDIS_REGISTER_NONE)
	{
		return orig_reg;
	}

	ZydisRegister new_canon = rename_map[canonical];
	if (new_canon == ZYDIS_REGISTER_NONE || new_canon == canonical)
	{
		return orig_reg;
	}

	ZydisRegisterClass reg_class = ZydisRegisterGetClass(orig_reg);
	ZyanU8 hw_id = (ZyanU8)ZydisRegisterGetId(new_canon);

	ZydisRegister final_reg = ZYDIS_REGISTER_NONE;
	if (reg_class == ZYDIS_REGCLASS_GPR8)
	{
		if (is_high8_reg(orig_reg))
		{
			return orig_reg;
		}
		final_reg = ZydisRegisterEncode(reg_class, (hw_id >= 4) ? (hw_id + 4) : hw_id);
	}
	else
	{
		final_reg = ZydisRegisterEncode(reg_class, hw_id);
	}

	return (final_reg != ZYDIS_REGISTER_NONE) ? final_reg : orig_reg;
}

typedef struct {
	ZyanU64 orig_addr;
	ZyanU64 new_addr;
} AddrMapping;

static ZyanU64
lookup_new_addr(const AddrMapping *map, size_t count, ZyanU64 orig_addr, bool *found)
{
	for (size_t i = 0; i < count; i++)
	{
		if (map[i].orig_addr == orig_addr)
		{
			*found = true;
			return map[i].new_addr;
		}
	}
	*found = false;
	return 0;
}

static bool
encode_meta_instruction(const MetaInstruction *meta, const BasicBlock *bb,
                        ZyanU64 new_runtime_addr, const AddrMapping *addr_map, size_t map_count,
                        bool fit_in_place, uint8_t *out_buf, ZyanUSize *out_len)
{
	/* Preserve multi-byte alignment NOPs verbatim */
	if (meta->instr.mnemonic == ZYDIS_MNEMONIC_NOP && !meta->has_custom_request)
	{
		*out_len = meta->length;
		memcpy(out_buf, meta->raw_bytes, meta->length);
		return true;
	}

	/* If instruction is not custom, has no branch/RIP-rel, and uses no renamed register, copy verbatim */
	if (!meta->has_custom_request && !meta->has_branch_target && !meta->has_rip_rel)
	{
		bool any_renamed = false;
		for (int i = 0; i < meta->instr.operand_count_visible; i++)
		{
			const ZydisDecodedOperand *op = &meta->operands[i];
			if (op->type == ZYDIS_OPERAND_TYPE_REGISTER)
			{
				if (remap_register_preserving_width(op->reg.value, bb->rename_map) != op->reg.value)
				{
					any_renamed = true;
					break;
				}
			}
			else if (op->type == ZYDIS_OPERAND_TYPE_MEMORY)
			{
				if ((op->mem.base != ZYDIS_REGISTER_NONE && op->mem.base != ZYDIS_REGISTER_RIP &&
				     remap_register_preserving_width(op->mem.base, bb->rename_map) != op->mem.base) ||
				    (op->mem.index != ZYDIS_REGISTER_NONE &&
				     remap_register_preserving_width(op->mem.index, bb->rename_map) != op->mem.index))
				{
					any_renamed = true;
					break;
				}
			}
		}
		if (!any_renamed)
		{
			*out_len = meta->length;
			memcpy(out_buf, meta->raw_bytes, meta->length);
			return true;
		}
	}

	ZydisEncoderRequest req;
	if (meta->has_custom_request)
	{
		req = meta->custom_request;
	}
	else
	{
		if (!ZYAN_SUCCESS(ZydisEncoderDecodedInstructionToEncoderRequest(
				&meta->instr, meta->operands, meta->instr.operand_count_visible, &req)))
		{
			return false;
		}
	}

	/* Apply register renaming to explicit operands */
	for (ZyanU8 i = 0; i < req.operand_count; i++)
	{
		if (req.operands[i].type == ZYDIS_OPERAND_TYPE_REGISTER)
		{
			req.operands[i].reg.value = remap_register_preserving_width(req.operands[i].reg.value, bb->rename_map);
		}
		else if (req.operands[i].type == ZYDIS_OPERAND_TYPE_MEMORY)
		{
			if (req.operands[i].mem.base != ZYDIS_REGISTER_NONE && req.operands[i].mem.base != ZYDIS_REGISTER_RIP)
			{
				req.operands[i].mem.base = remap_register_preserving_width(req.operands[i].mem.base, bb->rename_map);
			}
			if (req.operands[i].mem.index != ZYDIS_REGISTER_NONE)
			{
				req.operands[i].mem.index = remap_register_preserving_width(req.operands[i].mem.index, bb->rename_map);
			}

			if (meta->has_rip_rel && req.operands[i].mem.base == ZYDIS_REGISTER_RIP)
			{
				req.operands[i].mem.displacement = (ZyanI64)meta->rip_target_abs;
			}
		}
	}

	/* Handle branch relocation */
	if (meta->has_branch_target)
	{
		ZyanU64 target_runtime = meta->target_abs_addr;
		if (meta->is_internal_branch)
		{
			bool found = false;
			ZyanU64 mapped = lookup_new_addr(addr_map, map_count, meta->target_abs_addr, &found);
			target_runtime = found ? mapped : new_runtime_addr;
			if (fit_in_place)
			{
				req.branch_type = ZYDIS_BRANCH_TYPE_NONE;
				req.branch_width = ZYDIS_BRANCH_WIDTH_NONE;
			}
			else
			{
				req.branch_type = ZYDIS_BRANCH_TYPE_NEAR;
				req.branch_width = ZYDIS_BRANCH_WIDTH_32;
			}
		}
		for (ZyanU8 i = 0; i < req.operand_count; i++)
		{
			if (req.operands[i].type == ZYDIS_OPERAND_TYPE_IMMEDIATE)
			{
				req.operands[i].imm.u = target_runtime;
				break;
			}
		}
		*out_len = 15;
		return ZYAN_SUCCESS(ZydisEncoderEncodeInstructionAbsolute(&req, out_buf, out_len, new_runtime_addr));
	}

	if (meta->has_rip_rel)
	{
		*out_len = 15;
		return ZYAN_SUCCESS(ZydisEncoderEncodeInstructionAbsolute(&req, out_buf, out_len, new_runtime_addr));
	}

	*out_len = 15;
	return ZYAN_SUCCESS(ZydisEncoderEncodeInstruction(&req, out_buf, out_len));
}

static uint8_t*
alloc_near_executable(uint8_t *anchor, size_t alloc_size)
{
	long page_size = sysconf(_SC_PAGESIZE);
	size_t aligned_size = ((alloc_size + page_size - 1) / page_size) * page_size;

	/* Try hinting near anchor so rel32/RIP-relative displacements fit in 32 bits */
	uintptr_t base = (uintptr_t)anchor & ~(uintptr_t)(page_size - 1);
	for (uintptr_t delta = 0x100000; delta <= 0x40000000; delta += 0x100000)
	{
		void *hint = (void*)(base + delta);
		void *p = mmap(hint, aligned_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
		if (p != MAP_FAILED)
		{
			int64_t diff = (int64_t)(uintptr_t)p - (int64_t)(uintptr_t)anchor;
			if (diff > -0x70000000LL && diff < 0x70000000LL)
			{
				return (uint8_t*)p;
			}
			munmap(p, aligned_size);
		}
	}

	void *p = mmap(NULL, aligned_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
	return (p == MAP_FAILED) ? NULL : (uint8_t*)p;
}

static MutatedPayload
emit_mutated_in_place(uint8_t* orig_data, size_t orig_length, ZyanU64 runtime_base,
                      const ZyanU64 *entry_offsets, size_t entry_count,
                      bool verbose, MetaStats *stats)
{
	uint8_t *out_buf = malloc(orig_length);
	if (!out_buf)
	{
		return (MutatedPayload){NULL, 0, 0, false, {0}};
	}
	memcpy(out_buf, orig_data, orig_length);

	/* Build sorted function slot boundaries [slots[f], slots[f+1]) */
	size_t slot_cap = entry_count + 2;
	ZyanU64 *slots = malloc(sizeof(ZyanU64) * slot_cap);
	size_t n_slots = 0;
	slots[n_slots++] = 0;
	for (size_t e = 0; e < entry_count; e++)
	{
		if (entry_offsets[e] < orig_length)
		{
			slots[n_slots++] = entry_offsets[e];
		}
	}
	qsort(slots, n_slots, sizeof(ZyanU64), cmp_u64);
	/* Deduplicate */
	size_t uniq = 0;
	for (size_t i = 0; i < n_slots; i++)
	{
		if (uniq == 0 || slots[i] != slots[uniq - 1])
		{
			slots[uniq++] = slots[i];
		}
	}
	slots[uniq] = orig_length;
	size_t num_funcs = uniq;

	bool *reverted = calloc(num_funcs, sizeof(bool));

	/* Protect function slots that contain indirect jumps (e.g. switch jump tables) */
	for (size_t f = 0; f < num_funcs; f++)
	{
		ZyanU64 slot_start = slots[f];
		ZyanU64 slot_end = slots[f + 1];
		for (size_t b = 0; b < cache.size; b++)
		{
			BasicBlock *bb = cache.items[b];
			if (bb->original_addr < slot_start || bb->original_addr >= slot_end)
			{
				continue;
			}
			if (bb->meta_count > 0)
			{
				MetaInstruction *last = &bb->meta[bb->meta_count - 1];
				if (last->instr.mnemonic == ZYDIS_MNEMONIC_JMP && !last->has_branch_target)
				{
					reverted[f] = true;
					break;
				}
			}
		}
	}

	size_t max_instrs = 0;
	for (size_t b = 0; b < cache.size; b++)
	{
		max_instrs += cache.items[b]->meta_count;
	}

	AddrMapping *addr_map = calloc(max_instrs + cache.size + 1, sizeof(AddrMapping));
	size_t map_count = 0;

	for (int pass = 0; pass < 16; pass++)
	{
		size_t cur_map_idx = 0;
		bool layout_changed = false;

		for (size_t f = 0; f < num_funcs; f++)
		{
			ZyanU64 slot_start = slots[f];
			ZyanU64 slot_end = slots[f + 1];

			if (reverted[f])
			{
				memcpy(out_buf + slot_start, orig_data + slot_start, slot_end - slot_start);
				if (pass == 0)
				{
					addr_map[cur_map_idx].orig_addr = slot_start;
					addr_map[cur_map_idx].new_addr = runtime_base + slot_start;
					cur_map_idx++;
					for (size_t b = 0; b < cache.size; b++)
					{
						BasicBlock *bb = cache.items[b];
						if (bb->original_addr > slot_start && bb->original_addr < slot_end)
						{
							addr_map[cur_map_idx].orig_addr = bb->original_addr;
							addr_map[cur_map_idx].new_addr = runtime_base + bb->original_addr;
							cur_map_idx++;
						}
					}
				}
				continue;
			}

			size_t cursor = (size_t)slot_start;
			size_t slot_map_start = cur_map_idx;
			bool overflowed = false;

			for (size_t b = 0; b < cache.size; b++)
			{
				BasicBlock *bb = cache.items[b];
				if (bb->original_addr < slot_start || bb->original_addr >= slot_end)
				{
					continue;
				}

				bb->new_addr = runtime_base + cursor;

				for (size_t i = 0; i < bb->meta_count; i++)
				{
					MetaInstruction *meta = &bb->meta[i];
					ZyanU64 instr_new_addr = runtime_base + cursor;

					if (pass == 0)
					{
						if (i == 0 || meta->original_addr != bb->meta[i - 1].original_addr)
						{
							addr_map[cur_map_idx].orig_addr = meta->original_addr;
							addr_map[cur_map_idx].new_addr = instr_new_addr;
							cur_map_idx++;
						}
					}
					else
					{
						for (size_t m = 0; m < map_count; m++)
						{
							if (addr_map[m].orig_addr == meta->original_addr &&
							    (i == 0 || meta->original_addr != bb->meta[i - 1].original_addr))
							{
								if (addr_map[m].new_addr != instr_new_addr)
								{
									layout_changed = true;
								}
								addr_map[m].new_addr = instr_new_addr;
								break;
							}
						}
					}

					uint8_t enc_tmp[15];
					ZyanUSize enc_len = sizeof(enc_tmp);
					if (!encode_meta_instruction(meta, bb, instr_new_addr, addr_map,
					                             (pass == 0) ? 0 : map_count, true, enc_tmp, &enc_len))
					{
						enc_len = meta->length;
						memcpy(enc_tmp, meta->raw_bytes, enc_len);
					}

					if (cursor + enc_len > slot_end)
					{
						overflowed = true;
						break;
					}
					memcpy(out_buf + cursor, enc_tmp, enc_len);
					cursor += enc_len;
				}
				if (overflowed)
				{
					break;
				}
			}

			if (overflowed)
			{
				reverted[f] = true;
				memcpy(out_buf + slot_start, orig_data + slot_start, slot_end - slot_start);
				if (pass == 0)
				{
					for (size_t m = slot_map_start; m < cur_map_idx; m++)
					{
						addr_map[m].new_addr = runtime_base + addr_map[m].orig_addr;
					}
				}
				else
				{
					layout_changed = true;
					for (size_t m = 0; m < map_count; m++)
					{
						if (addr_map[m].orig_addr >= slot_start && addr_map[m].orig_addr < slot_end)
						{
							addr_map[m].new_addr = runtime_base + addr_map[m].orig_addr;
						}
					}
				}
			}
			else if (cursor < slot_end)
			{
				ZydisEncoderNopFill(out_buf + cursor, slot_end - cursor);
			}
		}

		if (pass == 0)
		{
			map_count = cur_map_idx;
		}
		else if (!layout_changed)
		{
			break;
		}
	}

	size_t reverted_count = 0;
	for (size_t f = 0; f < num_funcs; f++)
	{
		if (reverted[f])
		{
			reverted_count++;
		}
	}
	if (stats)
	{
		stats->functions_total = num_funcs;
		stats->functions_reverted = reverted_count;
		stats->functions_mutated = num_funcs - reverted_count;
		stats->original_code_size = orig_length;
		stats->mutated_code_size = orig_length;
	}
	if (verbose)
	{
		printf("[+] In-place encoding: %zu/%zu function slots mutated (%zu reverted for size)\n",
		       num_funcs - reverted_count, num_funcs, reverted_count);
	}

	free(addr_map);
	free(reverted);
	free(slots);
	return (MutatedPayload){out_buf, orig_length, orig_length, false, stats ? *stats : (MetaStats){0}};
}

static MutatedPayload
emit_mutated_payload(uint8_t* orig_data, size_t orig_length, bool verbose, MetaStats *stats)
{
	if (verbose)
	{
		printf("\n----------- Re-encoding & Relocating Mutated Code -----------\n");
	}

	size_t max_instrs = 0;
	for (size_t b = 0; b < cache.size; b++)
	{
		max_instrs += cache.items[b]->meta_count;
	}

	size_t buf_cap = orig_length * 4 + 4096;
	uint8_t *out_buf = alloc_near_executable(orig_data, buf_cap);
	if (!out_buf)
	{
		perror("[-] mmap failed for mutated payload");
		return (MutatedPayload){orig_data, orig_length, 0, false, {0}};
	}

	AddrMapping *addr_map = calloc(max_instrs + cache.size + 1, sizeof(AddrMapping));
	size_t map_count = 0;

	/* Pass 1 & 2: Encode blocks in address order; iterate until layout stabilizes */
	size_t total_written = 0;
	for (int pass = 0; pass < 3; pass++)
	{
		size_t cursor = 0;
		size_t cur_map_idx = 0;

		for (size_t b = 0; b < cache.size; b++)
		{
			BasicBlock *bb = cache.items[b];
			bb->new_addr = (ZyanU64)out_buf + cursor;

			for (size_t i = 0; i < bb->meta_count; i++)
			{
				MetaInstruction *meta = &bb->meta[i];
				ZyanU64 instr_new_addr = (ZyanU64)out_buf + cursor;

				if (pass == 0)
				{
					if (i == 0 || meta->original_addr != bb->meta[i - 1].original_addr)
					{
						addr_map[cur_map_idx].orig_addr = meta->original_addr;
						addr_map[cur_map_idx].new_addr = instr_new_addr;
						cur_map_idx++;
					}
				}
				else
				{
					for (size_t m = 0; m < map_count; m++)
					{
						if (addr_map[m].orig_addr == meta->original_addr &&
						    (i == 0 || meta->original_addr != bb->meta[i - 1].original_addr))
						{
							addr_map[m].new_addr = instr_new_addr;
							break;
						}
					}
				}

				uint8_t enc_tmp[15];
				ZyanUSize enc_len = sizeof(enc_tmp);
				if (!encode_meta_instruction(meta, bb, instr_new_addr, addr_map,
				                             (pass == 0) ? 0 : map_count, false, enc_tmp, &enc_len))
				{
					/* Fallback to raw bytes if encoder rejects an exotic instruction */
					enc_len = meta->length;
					memcpy(enc_tmp, meta->raw_bytes, enc_len);
				}

				if (cursor + enc_len > buf_cap)
				{
					fprintf(stderr, "[-] Output buffer overflow during relocation\n");
					free(addr_map);
					return (MutatedPayload){orig_data, orig_length, 0, false, {0}};
				}
				memcpy(out_buf + cursor, enc_tmp, enc_len);
				cursor += enc_len;
			}
		}
		if (pass == 0)
		{
			map_count = cur_map_idx;
		}
		total_written = cursor;
	}

	free(addr_map);

	long page_size = sysconf(_SC_PAGESIZE);
	size_t aligned_size = ((buf_cap + page_size - 1) / page_size) * page_size;
	if (mprotect(out_buf, aligned_size, PROT_READ | PROT_EXEC) == -1)
	{
		perror("[-] mprotect(PROT_READ|PROT_EXEC) failed");
		munmap(out_buf, aligned_size);
		return (MutatedPayload){orig_data, orig_length, 0, false, {0}};
	}

	if (stats)
	{
		stats->functions_total = 1;
		stats->functions_mutated = 1;
		stats->functions_reverted = 0;
		stats->original_code_size = orig_length;
		stats->mutated_code_size = total_written;
	}

	if (verbose)
	{
		printf("[+] Relocated & encoded %zu bytes (original: %zu bytes) at %p\n",
		       total_written, orig_length, (void*)out_buf);
	}

	return (MutatedPayload){out_buf, total_written, aligned_size, true, stats ? *stats : (MetaStats){0}};
}

MutatedPayload
analyze_code_buffer(uint8_t* data, size_t length, ZyanU64 runtime_base,
                    const ZyanU64* entry_offsets, size_t entry_count,
                    const MetaOptions* opts, bool analyze_only)
{
	bool verbose = !opts || opts->verbose;
	uint32_t flags = verbose ? (opts ? opts->log_flags : META_LOG_DEFAULT) : 0;
	bool fit_in_place = opts && opts->fit_in_place;
	MetaStats stats;
	memset(&stats, 0, sizeof(stats));
	stats.original_code_size = length;
	stats.functions_total = entry_count;

	clear_cache();
	if (flags & META_LOG_SUMMARY)
	{
		printf("\nAnalyzing code at 0x%" PRIx64 " (size: %zu bytes, entries: %zu)\n",
		       runtime_base, length, entry_count);
	}

	BasicBlock* entry_bb = build_cfg(data, length, runtime_base, entry_offsets, entry_count);
	Vector* all_blocks = vector_new(sizeof(BasicBlock*), cache.size + 1);
	for (size_t i = 0; i < cache.size; i++)
	{
		vector_push_back(all_blocks, cache.items[i]);
	}

	for (size_t i = 0; i < vector_size(all_blocks); i++)
	{
		compute_block_registers(vector_get(all_blocks, i));
	}

	analyze_liveness(all_blocks);
	stats.blocks_total = vector_size(all_blocks);

	if (flags & META_LOG_SUMMARY)
	{
		printf("Control-flow analysis completed. Total blocks: %zu\n", vector_size(all_blocks));
	}

	ZydisFormatter formatter;
	ZydisFormatterInit(&formatter, ZYDIS_FORMATTER_STYLE_INTEL);

	if (flags & META_LOG_CFG)
	{
		printf("\n----------- Control Flow Graph -----------\n");
		print_graph_cfg(&formatter, entry_bb, "ENTRY");
	}
	if (flags & META_LOG_REGISTERS)
	{
		printf("\n----------- Register Usage Analysis -----------\n");
		print_graph_registers(entry_bb);
	}

	MutatedPayload result = {0};
	if (analyze_only)
	{
		result.stats = stats;
		vector_delete(all_blocks);
		clear_cache();
		return result;
	}

	if (flags & META_LOG_MUTATIONS)
	{
		printf("\n----------- Starting Mutation -----------\n");
	}

	mutate_all(&cache, entry_bb, opts, &stats);

	if (flags & META_LOG_MUTATED_CFG)
	{
		printf("\n----------- Mutated Control Flow Graph -----------\n");
		print_mutated_cfg(&formatter, entry_bb, "ENTRY");
	}

	bool show_emit = (flags & META_LOG_SUMMARY) != 0;
	result = fit_in_place
		? emit_mutated_in_place(data, length, runtime_base, entry_offsets, entry_count, show_emit, &stats)
		: emit_mutated_payload(data, length, show_emit, &stats);

	vector_delete(all_blocks);
	clear_cache();
	return result;
}

MutatedPayload
analyze_payload(uint8_t* data, size_t length)
{
	ZyanU64 zero = 0;
	MetaOptions opts = meta_default_options();
	opts.verbose = true;
	opts.fit_in_place = false;
	return analyze_code_buffer(data, length, (ZyanU64)data, &zero, 1, &opts, false);
}
