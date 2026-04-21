#include "analysis.h"
#include <stdlib.h>
#include <math.h>

inline uint32_t
get_reg_mask_bit(ZydisRegister reg)
{
	if (reg == ZYDIS_REGISTER_NONE) return 0;

	ZydisRegister root = ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LONG_64, reg);

	if (root >= ZYDIS_REG_START && root <= ZYDIS_REG_END)
	{
		return (1 << (root - ZYDIS_REG_START));
	}

	return 0;
}

inline ZydisRegister
get_reg_from_mask_bit(uint32_t bit_index)
{
	if (bit_index >= MAX_COMMON_REGISTERS) 
	{
		return ZYDIS_REGISTER_NONE;
	}

	return (ZydisRegister)(ZYDIS_REG_START + bit_index);
}

static inline int
get_new_random_reg(void)
{
	return REGISTER_FIRST_GENERAL_PURPOSE + rand() % (REGISTER_COUNT - REGISTER_FIRST_GENERAL_PURPOSE);
}

void
apply_global_rename(BasicBlock *bb, ZydisRegister old_reg, ZydisRegister new_reg)
{
	bb->rename_map[old_reg] = new_reg;

	uint32_t reg_bit = get_reg_mask_bit(old_reg);
	if (bb->live_out & reg_bit)
	{
		if (bb->target && !bb->is_target_loop_back && bb->target->rename_map[old_reg] == ZYDIS_REGISTER_NONE)
			apply_global_rename(bb->target, old_reg, new_reg);
		if (bb->fallthrough && !bb->is_fallthrough_loop_back && bb->fallthrough->rename_map[old_reg] == ZYDIS_REGISTER_NONE)
			apply_global_rename(bb->fallthrough, old_reg, new_reg);
	}
}

int
find_suitable_replacement(BasicBlock *bb, int old_reg_idx, uint32_t *used_mask)
{
	int attempts = 0;
	int new_idx = -1;

	if (old_reg_idx < REGISTER_FIRST_GENERAL_PURPOSE)
	{
		return -1; 
	}

	while (attempts < 64)
	{
		new_idx = get_new_random_reg();

		if (new_idx == old_reg_idx)
		{
			attempts++;
			continue;
		}

		uint32_t mask = (1 << new_idx);
		// Vérification de collision : 
		// Pas dans (LiveIn OR LiveOut OR Read OR Write) ET pas déjà utilisé par une autre mutation
		if (!((bb->live_in | bb->live_out | bb->regs_read | bb->regs_write | *used_mask) & mask))
		{
			return new_idx;
		}
		attempts++;
	}
	return -1;
}

/**
 * FIXME: 
 * Fix progation, in some branches the registers are not swapped.
 * 
 * For example, r13 should be replaced with parent block
 * +-- JUMP TARGET [Addr: 0x103] (2 instrs) (LOOP BACK)
    [-] 0103: 49 81 FD E8 03 00 00          cmp r13, 0x3E8
    [+]     :                               cmp r10, 0x3E8
    |   010a: 0F 8C 20 FF FF FF             jl 0x0000000000000030
 * +-- JUMP (TRUE) [LOOP BACK] [Addr: 0x30] (6 instrs)
        |   0030: 4C 89 E8                      mov rax, r13
        |   0033: 48 31 D2                      xor rdx, rdx
        |   0036: B9 64 00 00 00                mov ecx, 0x64
        |   003b: 48 F7 F1                      div rcx
        |   003e: 48 85 D2                      test rdx, rdx
 */

void
global_register_swap_search(BasicBlock *bb)
{
	printf("Searching for globally replaceable registers...\n");

	uint32_t block_replacement_mask = 0;

	for (int i = REGISTER_FIRST_GENERAL_PURPOSE; i < REGISTER_COUNT; i++)
	{
		uint32_t mask = (1 << i);
		bool in = (bb->live_in & mask) != 0;
		bool out = (bb->live_out & mask) != 0;
		bool write = (bb->regs_write & mask) != 0;

		ZydisRegister old_reg = get_reg_from_mask_bit(i);

		if (bb->rename_map[old_reg] != ZYDIS_REGISTER_NONE)
		{
			// On marque le registre de destination comme "occupé" localement
			// pour ne pas qu'une mutation locale saute dessus.
			int dest_idx = get_reg_mask_bit(bb->rename_map[old_reg]);
			block_replacement_mask |= (1 << dest_idx);
			continue;
		}

		if (!in && write)
		{
			int new_reg_idx = find_suitable_replacement(bb, i, &block_replacement_mask);

			if (new_reg_idx != -1)
			{
				ZydisRegister new_reg = get_reg_from_mask_bit(new_reg_idx);
				block_replacement_mask |= (1 << new_reg_idx);

				if (out)
				{
					printf(" [GLOBAL] %s -> %s (Propagating...)\n", REGISTER_NAMES[i], REGISTER_NAMES[new_reg_idx]);
					apply_global_rename(bb, old_reg, new_reg);
				}
				else
				{
					printf(" [LOCAL]  %s -> %s\n", REGISTER_NAMES[i], REGISTER_NAMES[new_reg_idx]);
					bb->rename_map[old_reg] = new_reg;
				}
			}
			else
			{
				printf(" [!] Failed to find replacement for %s\n", REGISTER_NAMES[i]);
			}
		}
		else if (in && !write && out)
		{
			printf(" - %s is PROPAGATED\n", REGISTER_NAMES[i]);
		}
		else if (in && write)
		{
			printf(" - %s is KILLED/REDEFINED\n", REGISTER_NAMES[i]);
		}
	}
}

void
depth_reg_finder(BasicBlock *bb)
{
	printf("\n----------- Analyzing Basic Block at 0x%" PRIx64 " with %zu instructions -----------\n", bb->original_addr, bb->meta_count);

	global_register_swap_search(bb);

	if (bb->target && bb->is_target_loop_back == false)
		depth_reg_finder(bb->target);
	if (bb->fallthrough && bb->is_fallthrough_loop_back == false)
		depth_reg_finder(bb->fallthrough);
}

void
mutate_registers(BasicBlock *bb)
{
	depth_reg_finder(bb);
	printf("\nRegister mutation analysis completed.\n");
}
