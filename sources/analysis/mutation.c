#include "analysis.h"
#include <stdlib.h>
#include <math.h>

ZydisRegister
get_reg_from_mask_bit(uint32_t bit_index)
{
	// On s'assure que l'index est dans la plage des GPR (0-15)
	if (bit_index >= MAX_COMMON_REGISTERS) 
	{
		return ZYDIS_REGISTER_NONE;
	}

	// On repart de la base RAX (ID 0 dans ton masque) 
	// pour retrouver l'ID Zydis correct
	return (ZydisRegister)(ZYDIS_REGISTER_RAX + bit_index);
}

int
get_new_random_reg(void)
{
    return REGISTER_FIRST_GENERAL_PURPOSE + rand() % (REGISTER_COUNT - REGISTER_FIRST_GENERAL_PURPOSE);
}

void
local_register_swap_search(BasicBlock *bb)
{
	printf("Searching for locally replaceable general purpose registers (born and die in the same block)...\n");

	uint32_t local_usage_mask = 0;
	uint32_t used_as_replacement = 0;

	for (int i = REGISTER_FIRST_GENERAL_PURPOSE; i < REGISTER_COUNT; i++)
	{
		if (
			bb->regs_write & (1 << i) &&
			!(bb->live_out & (1 << i)) &&
			!(bb->live_in & (1 << i))
		)
		{
			local_usage_mask |= (1 << i);
			printf(" - REGISTER %s is available for local replacement\n", REGISTER_NAMES[i]);
		}
	}

	for (int bit_idx = REGISTER_FIRST_GENERAL_PURPOSE; bit_idx < REGISTER_COUNT; bit_idx++)
	{
		if (local_usage_mask & (1 << bit_idx))
        {
            ZydisRegister old_reg_zydis = get_reg_from_mask_bit(bit_idx);
            ZydisRegister new_reg_zydis = ZYDIS_REGISTER_NONE;
            int new_bit_pos = 0;
            int attempts = 0;

            do
			{
                new_bit_pos = rand() % 16; // On pioche dans les 16 GPR
                // On évite RSP (4) et RBP (5) pour la stabilité si nécessaire
                if (new_bit_pos == 4 || new_bit_pos == 5)
					continue; 

                new_reg_zydis = get_reg_from_mask_bit(new_bit_pos);
                attempts++;
            }
			while (attempts < REGISTER_COUNT && (
                (bb->live_in | bb->live_out | bb->regs_read | bb->regs_write) & (1 << new_bit_pos) ||
                (new_bit_pos == bit_idx) ||
                (used_as_replacement & (1 << new_bit_pos))
            ));

            if (attempts >= REGISTER_COUNT)
			{
                printf("   - Failed to find a new register for %s\n", ZydisRegisterGetString(old_reg_zydis));
                continue;
            }

            printf("   - Replacing %s with %s\n", ZydisRegisterGetString(old_reg_zydis), ZydisRegisterGetString(new_reg_zydis));

            bb->local_rename_map[old_reg_zydis] = new_reg_zydis;
            
            used_as_replacement |= (1 << new_bit_pos);
		}
	}
}

void
global_register_swap_search(BasicBlock *bb)
{
	printf("Searching for globally replaceable registers...\n");

	for (int i = REGISTER_FIRST_GENERAL_PURPOSE; i < REGISTER_COUNT; i++)
	{
		uint32_t mask = (1 << i);
    	bool in = (bb->live_in & mask) != 0;
		bool out = (bb->live_out & mask) != 0;
		bool write = (bb->regs_write & mask) != 0;

		// 1. NAISSANCE GLOBALE : Pas vivant à l'entrée, écrit, et vivant à la sortie
		if (!in && write && out)
		{
			printf(" - REGISTER %s is BORN (Global Candidate)\n", REGISTER_NAMES[i]);
		}

		// 2. PROPAGATION : Vivant à l'entrée, pas écrit, vivant à la sortie
		if (in && !write && out)
		{
			printf(" - REGISTER %s is PROPAGATED\n", REGISTER_NAMES[i]);
		}

		// 3. KILL / REDÉFINITION : Vivant à l'entrée, écrit (la valeur change)
		if (in && write)
		{
			printf(" - REGISTER %s is KILLED/REDEFINED\n", REGISTER_NAMES[i]);
		}
		
		// 4. USAGE LOCAL (ce que tu as déjà fait)
		if (!in && write && !out)
		{
			printf(" - REGISTER %s is LOCAL (Born and Died here)\n", REGISTER_NAMES[i]);
			/**
			 * In this case use the local rename. see function local_register_swap_search().
			 * TODO: move the local_register_swap_search() logic here so we don't do two analysis
			 * passes on the same block depending on the register usage.
			 */
		}
	}

	// for (size_t current = 0; current < bb->meta_count; current++)
	// {
	// 	MetaInstruction* meta = &bb->meta[current];
	// 	printf("-- Analyzing instruction at 0x%" PRIx64 ": --\n", bb->original_addr + (meta - bb->meta) * sizeof(MetaInstruction));

	// 	uint32_t new_mask = 0;

	// 	// Pour chaque registre utilisé par l'instruction
	// 	// for (int i = 0; i < REGISTER_COUNT; i++)
	// 	// {
	// 	// 	if (meta->used_regs_mask & (1 << i))
	// 	// 	{
	// 	// 		printf(" - Trying to replace register %s\n", REGISTER_NAMES[i]);

	// 	// 		if (!(live_in_mask & (1 << i)))
	// 	// 		{
	// 	// 			printf("  - Register %s is a candidate for replacement\n", REGISTER_NAMES[i]);
	// 	// 			for (int i = REGISTER_FIRST_GENERAL_PURPOSE; i < REGISTER_COUNT; i++)
	// 	// 			{
	// 	// 				int new_reg = get_new_random_reg();
	// 	// 				if (used & (1 << new_reg)) continue; // Si le registre est déjà utilisé, on en prend un autre
	// 	// 				if (new_reg == i) continue; // On ne peut pas remplacer un registre par lui-même
	// 	// 				if (bb->live_in & (1 << new_reg)) continue; // On ne peut pas remplacer par un registre déjà vivant à l'entrée
	// 	// 				if (bb->live_out & (1 << new_reg)) continue; // On ne peut pas remplacer par un registre vivant à la sortie
	// 	// 				used |= (1 << new_reg);
	// 	// 				new_mask |= (1 << new_reg); // Ce registre devient vivant à partir de cette instruction
	// 	// 			}
	// 	// 		}
	// 	// 		else
	// 	// 		{
	// 	// 			printf("  - Register %s is still needed, cannot replace\n", REGISTER_NAMES[i]);
	// 	// 			new_mask |= (1 << i); // Ce registre reste vivant
	// 	// 		}
	// 	// 	}
	// 	// }

	// 	uint32_t modified_here = meta->modified_regs_mask;
	// 	uint32_t used_here = meta->used_regs_mask;

	// 	printf("Registers USED by this instruction %s:\n", meta->instr.mnemonic ? ZydisMnemonicGetString(meta->instr.mnemonic) : "UNKNOWN");
	// 	for (int i = 0; i < REGISTER_COUNT; i++)
	// 	{
	// 		if (used_here & (1 << i))
	// 		{
	// 			printf(" - [READ] REGISTER %s\n", REGISTER_NAMES[i]);
	// 		}
	// 		if (modified_here & (1 << i))
	// 		{
	// 			printf(" - [WRITE] REGISTER %s\n", REGISTER_NAMES[i]);
	// 		}
	// 	}

	// 	printf("Meta mask %x\n", modified_here);

	// 	printf("RESTERS with value born in this instruction:\n");
	// 	for (int i = 0; i < REGISTER_COUNT; i++)
	// 	{
	// 		if (modified_here & (1 << i))
	// 		{
	// 			printf(" Analyzing register %s\n", REGISTER_NAMES[i]);
	// 			if (!(live_out_mask & (1 << i)))
	// 			{
	// 				printf(" - REGISTER %s used locally in this block, can be replaced in this fixed scope\n", REGISTER_NAMES[i]);
	// 			}
	// 			else
	// 			{
	// 				printf(" - REGISTER %s is live after this block, deeep analysis must be done\n", REGISTER_NAMES[i]);
	// 			}
	// 		}
	// 	}
	// 	printf("\n");

		/**
		 * Search through the children branches while the register found is :
		 * - is in the LIVE_IN of the child block
		 * - is not modified in the child block (KILL)
		 * 
		 * For that search, store the starting block, and the ending block. Then find
		 * a new register that is not used in the starting block, and not in the ending block.
		 */

		// printf("Original REGISTERS: ");
		// bool first = true;
		// for (int i = 0; i < REGISTER_COUNT; i++)
		// {
		// 	if (meta->used_regs_mask & (1 << i))
		// 	{
		// 		if (!first) printf(", ");
		// 		printf("\033[1;33m%s\033[0m", REGISTER_NAMES[i]);
		// 		first = false;
		// 	}
		// }
		// printf("\n");
		// printf("New REGISTERS: ");
		// first = true;
		// for (int i = 0; i < REGISTER_COUNT; i++)
		// {
		// 	if (new_mask & (1 << i))
		// 	{
		// 		if (!first) printf(", ");
		// 		printf("\033[1;32m%s\033[0m", REGISTER_NAMES[i]);
		// 		first = false;
		// 	}
		// }
		// printf("\n\n");
	// }
}

void
depth_reg_finder(BasicBlock *bb)
{
	printf("\n----------- Analyzing Basic Block at 0x%" PRIx64 " with %zu instructions -----------\n", bb->original_addr, bb->meta_count);

	// local_register_swap_search(bb);

	global_register_swap_search(bb);

	if (bb->target && bb->is_target_loop_back == false)
		depth_reg_finder(bb->target);
	if (bb->fallthrough && bb->is_fallthrough_loop_back == false)
		depth_reg_finder(bb->fallthrough);
}

void
mutate_registers(BasicBlock *bb)
{
	/**
	 * 1. Le Swap Local
	 * Condition : Le registre naît dans le bloc (KILL) et meurt à la fin du bloc (NOT LIVE-OUT).
	 * Portée : Uniquement les instructions à l'intérieur de ce BasicBlock.
	 * 
	 * 2. Le Swap Global
	 * Condition : Le registre naît dans le bloc (KILL) et survit après (LIVE-OUT).
	 * Portée : Le bloc actuel + tous les blocs descendants où ce registre est LIVE-IN.
	 */

	depth_reg_finder(bb);
	printf("\nRegister mutation analysis completed.\n");
}
