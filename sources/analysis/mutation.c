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

bool is_callee_saved(int reg_idx)
{
    ZydisRegister reg = get_reg_from_mask_bit(reg_idx);

    return (reg == ZYDIS_REGISTER_R12 || 
            reg == ZYDIS_REGISTER_R13 || 
            reg == ZYDIS_REGISTER_R14 || 
            reg == ZYDIS_REGISTER_R15 || 
            reg == ZYDIS_REGISTER_RBX || 
            reg == ZYDIS_REGISTER_RBP);
}

static inline int
get_new_random_reg(void)
{
	return REGISTER_FIRST_GENERAL_PURPOSE + rand() % (REGISTER_COUNT - REGISTER_FIRST_GENERAL_PURPOSE);
}

static bool
check_global_collision_dfs(BasicBlock *bb, uint32_t target_reg_bit, BasicBlock **visited, int *visited_count)
{
    if (!bb) return true;

    for (int i = 0; i < *visited_count; i++) 
    {
        if (visited[i] == bb) return true;
    }
    visited[(*visited_count)++] = bb;

    // Si le registre cible est vivant (In/Out) ou modifié/lu dans ce bloc, il y a collision.
    uint32_t collision_mask = bb->live_in | bb->live_out | bb->regs_read | bb->regs_write;
    if (collision_mask & target_reg_bit)
    {
        return false;
    }

    if (bb->target && !check_global_collision_dfs(bb->target, target_reg_bit, visited, visited_count))
        return false;
    if (bb->fallthrough && !check_global_collision_dfs(bb->fallthrough, target_reg_bit, visited, visited_count))
        return false;

    return true;
}

static void
propagate_rename_dfs(BasicBlock *bb, ZydisRegister old_reg, ZydisRegister new_reg, uint32_t reg_bit, BasicBlock **visited, int *visited_count)
{
    if (!bb) return;

    for (int i = 0; i < *visited_count; i++) 
    {
        if (visited[i] == bb) return;
    }
    visited[(*visited_count)++] = bb;

    if ((bb->live_in & reg_bit) || (bb->live_out & reg_bit))
    {
        if (bb->rename_map[old_reg] == ZYDIS_REGISTER_NONE)
        {
            bb->rename_map[old_reg] = new_reg;
        }
    }

    if (bb->target)
        propagate_rename_dfs(bb->target, old_reg, new_reg, reg_bit, visited, visited_count);
    if (bb->fallthrough)
        propagate_rename_dfs(bb->fallthrough, old_reg, new_reg, reg_bit, visited, visited_count);
}

void
apply_global_rename(BasicBlock *bb, ZydisRegister old_reg, ZydisRegister new_reg)
{
    uint32_t reg_bit = get_reg_mask_bit(old_reg);

    BasicBlock *visited[1024];
    int visited_count = 0;

    propagate_rename_dfs(bb, old_reg, new_reg, reg_bit, visited, &visited_count);
}

int
find_suitable_replacement(BasicBlock *bb, int old_reg_idx, uint32_t *used_mask, bool block_has_call)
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

		if (is_callee_saved(old_reg_idx) != is_callee_saved(new_idx))
		{
			attempts++;
			continue;
		}

		uint32_t mask = (1 << new_idx);
		// Vérification de collision : 
		// Pas dans (LiveIn OR LiveOut OR Read OR Write) ET pas déjà utilisé par une autre mutation
		if (!((bb->live_in | bb->live_out | bb->regs_read | bb->regs_write | *used_mask) & mask))
        {
            BasicBlock *check_visited[1024];
            int check_count = 0;
            if (check_global_collision_dfs(bb, mask, check_visited, &check_count))
            {
                return new_idx;
            }
        }
		attempts++;
	}
	return -1;
}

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
			bool block_has_call = false;
			for (size_t inst_idx = 0; inst_idx < bb->meta_count; inst_idx++) 
			{
				if (bb->meta[inst_idx].instr.mnemonic == ZYDIS_MNEMONIC_CALL) 
				{
					block_has_call = true;
					break;
				}
			}

			int new_reg_idx = find_suitable_replacement(bb, i, &block_replacement_mask, block_has_call);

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
