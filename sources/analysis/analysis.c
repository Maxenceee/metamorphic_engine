#include <unistd.h>
#include <sys/mman.h>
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
	if (cache.items)
		free(cache.items);
	cache = (BlockVector){NULL, 0, 0};
}

void
compute_block_registers(BasicBlock* bb)
{
	if (!bb) return;

	uint32_t current_read = 0;  // Ce que le bloc "consomme" (GEN)
	uint32_t current_write = 0; // Ce que le bloc "tue" (KILL)

	// for (int i = 0; i < ZYDIS_REGISTER_MAX_VALUE; i++)
	// {
	// 	bb->rename_map[i] = ZYDIS_REGISTER_NONE;
	// }

	for (size_t i = 0; i < bb->meta_count; i++)
	{
		MetaInstruction* meta = &bb->meta[i];

		// 1. Détecter les lectures "pures" (GEN)
		// On ne compte un registre comme "lu" par le bloc QUE s'il n'a pas 
		// encore été écrit par une instruction précédente du MÊME bloc.
		uint32_t read_before_write = meta->used_regs_mask & ~current_write;
		current_read |= read_before_write;

		// 2. Accumuler les écritures (KILL)
		// Tout registre écrit devient "mort" pour les instructions précédentes.
		current_write |= meta->modified_regs_mask;
	}

	bb->regs_read = current_read;   // Le set "GEN"
	bb->regs_write = current_write; // Le set "KILL"
}

void
analyze_liveness(Vector* all_blocks)
{
	bool changed = true;
	while (changed)
	{
		changed = false;

		// On parcourt tous les blocs du graphe
		for (size_t i = 0; i < vector_size(all_blocks); i++)
		{
			BasicBlock* bb = vector_get(all_blocks, i);

			uint32_t old_live_out = bb->live_out;
			uint32_t new_live_out = 0;

			// 1. LIVE-OUT : Ce qui est vivant à la sortie, c'est ce qui est 
			// vivant à l'entrée des successeurs
			if (bb->target)
				new_live_out |= bb->target->live_in;
			if (bb->fallthrough)
				new_live_out |= bb->fallthrough->live_in;

			bb->live_out = new_live_out;

			// 2. LIVE-IN : Ce qui est vivant à l'entrée de ce bloc
			// Formule : GEN | (LIVE_OUT & ~KILL)
			uint32_t new_live_in = bb->regs_read | (bb->live_out & ~bb->regs_write);

			if (new_live_in != bb->live_in)
			{
				bb->live_in = new_live_in;
				changed = true;
			}
		}
	}
}

void
fill_meta_instruction(MetaInstruction *meta, ZydisDecodedInstruction *instr, ZydisDecodedOperand *operands, uint8_t *raw_ptr)
{
	// 1. Copie des structures de base
	meta->instr = *instr;
	memcpy(meta->operands, operands, sizeof(ZydisDecodedOperand) * instr->operand_count);
	memcpy(meta->raw_bytes, raw_ptr, instr->length);
	
	meta->used_regs_mask = 0;
	meta->modified_regs_mask = 0;

	// 2. Détection du XOR REG, REG (Mise à zéro)
	bool is_zeroing_xor = (instr->mnemonic == ZYDIS_MNEMONIC_XOR && 
						instr->operand_count_visible >= 2 &&
						operands[0].type == ZYDIS_OPERAND_TYPE_REGISTER &&
						operands[1].type == ZYDIS_OPERAND_TYPE_REGISTER &&
						operands[0].reg.value == operands[1].reg.value);

	// 3. Analyse de TOUS les opérandes (visibles + cachés/implicites)
	// Zydis place les registres implicites (comme RAX/RDX pour DIV) 
	// dans le tableau des opérandes, mais ils sont marqués comme HIDDEN.
	for (int i = 0; i < instr->operand_count; i++)
	{
		const ZydisDecodedOperand* op = &meta->operands[i];

		if (op->type == ZYDIS_OPERAND_TYPE_REGISTER)
		{
			uint32_t bit = get_reg_mask_bit(op->reg.value);
			if (bit == 0) continue;

			// Action de lecture
			if (op->actions & ZYDIS_OPERAND_ACTION_READ)
			{
				// On n'ajoute pas en lecture si c'est un XOR d'initialisation
				if (!is_zeroing_xor)
				{
					meta->used_regs_mask |= bit;
				}
			}

			// Action d'écriture
			if (op->actions & ZYDIS_OPERAND_ACTION_WRITE)
			{
				meta->modified_regs_mask |= bit;
			}
		}
		else if (op->type == ZYDIS_OPERAND_TYPE_MEMORY)
		{
			// Registres utilisés pour l'adresse (toujours une lecture)
			if (op->mem.base != ZYDIS_REGISTER_NONE)
				meta->used_regs_mask |= get_reg_mask_bit(op->mem.base);
			
			if (op->mem.index != ZYDIS_REGISTER_NONE)
				meta->used_regs_mask |= get_reg_mask_bit(op->mem.index);
		}
	}
}

BasicBlock*
build_block_recursive(uint8_t *payload, size_t size, ZyanU64 start_offset)
{
	if (start_offset >= size) return NULL;

	BasicBlock *existing = find_in_cache(start_offset);
	if (existing) return existing;

	ZydisDecoder decoder;
	ZydisDecoderInit(&decoder, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64);

	BasicBlock *bb = calloc(1, sizeof(BasicBlock));
	bb->original_addr = start_offset;
	add_to_cache(bb);

	MetaInstruction *meta_array = NULL;
	size_t meta_count = 0;
	ZyanUSize offset = start_offset;

	ZydisDecodedInstruction instr;
	ZydisDecodedOperand operands[ZYDIS_MAX_OPERAND_COUNT];

	while (offset < size && ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder, payload + offset, size - offset, &instr, operands)))
	{
		meta_array = realloc(meta_array, sizeof(MetaInstruction) * (meta_count + 1));

		fill_meta_instruction(&meta_array[meta_count], &instr, operands, payload + offset);
		meta_count++;

		ZyanU64 instr_absolute_addr = offset;
		offset += instr.length;

		if (instr.mnemonic == ZYDIS_MNEMONIC_RET)
		{
			break;
		}

		if (instr.mnemonic == ZYDIS_MNEMONIC_CALL)
		{
			ZyanU64 target_addr;
			if (ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&instr, &operands[0], instr_absolute_addr, &target_addr)) && target_addr < size)
			{
				bb->is_target_loop_back = (target_addr <= bb->original_addr);
				bb->target = build_block_recursive(payload, size, target_addr);
			}

			bb->is_fallthrough_loop_back = (offset <= bb->original_addr);
			bb->fallthrough = build_block_recursive(payload, size, offset);
			break;
		}

		if (instr.mnemonic == ZYDIS_MNEMONIC_JMP)
		{
			ZyanU64 target_addr;
			if (ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&instr, &operands[0], instr_absolute_addr, &target_addr)) && target_addr < size)
			{
				bb->is_target_loop_back = (target_addr <= bb->original_addr);
				bb->target = build_block_recursive(payload, size, target_addr);
			}
			break; // Pas de fallthrough pour un JMP
		}

		if (instr.meta.category == ZYDIS_CATEGORY_COND_BR)
		{
			ZyanU64 target_addr;
			if (ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&instr, &operands[0], instr_absolute_addr, &target_addr)) && target_addr < size)
			{
				bb->is_target_loop_back = (target_addr <= bb->original_addr);
				bb->target = build_block_recursive(payload, size, target_addr);
			}

			bb->is_fallthrough_loop_back = (offset <= bb->original_addr);
			bb->fallthrough = build_block_recursive(payload, size, offset);
			break;
		}
	}

	bb->meta = meta_array;
	bb->meta_count = meta_count;
	return bb;
}

void 
collect_recursive(BasicBlock* bb, Vector* all_blocks)
{
	if (!bb) return;

	// On vérifie si on a déjà ajouté ce bloc au vecteur
	// (Tu peux utiliser ta fonction cmp_basic_block ici)
	for (size_t i = 0; i < vector_size(all_blocks); i++)
	{
		if (vector_get(all_blocks, i) == bb) return;
	}

	// On ajoute le bloc actuel
	vector_push_back(all_blocks, bb);

	// On va voir les voisins
	collect_recursive(bb->target, all_blocks);
	collect_recursive(bb->fallthrough, all_blocks);
}

Vector*
get_all_blocks_from_graph(BasicBlock* root)
{
	Vector* all_blocks = vector_new(sizeof(BasicBlock*), 0);
	collect_recursive(root, all_blocks);
	return all_blocks;
}

static void
patch_instruction_in_memory(uint8_t* payload_base, size_t instr_offset, MetaInstruction* meta, BasicBlock* bb)
{
    uint8_t* target_bytes = payload_base + instr_offset;

    // Récupérer la carte des segments de l'instruction (offsets de l'opcode, modrm, etc.)
    ZydisInstructionSegments segments;
    if (!ZYAN_SUCCESS(ZydisGetInstructionSegments(&meta->instr, &segments)))
    {
        return; // Échec de la récupération des segments
    }

    // On boucle sur les opérandes de l'instruction
    for (int i = 0; i < meta->instr.operand_count; i++)
    {
        ZydisDecodedOperand* op = &meta->operands[i];

        if (op->type == ZYDIS_OPERAND_TYPE_REGISTER)
        {
            ZydisRegister orig_reg = op->reg.value;
            ZydisRegister new_reg = bb->rename_map[orig_reg]; // Ton dictionnaire de swap

            if (new_reg != ZYDIS_REGISTER_NONE && new_reg != orig_reg)
            {
                // Calcul de l'ID brut sur 3 bits du registre (0 à 7)
                uint8_t new_reg_id = 0;
                if (orig_reg >= ZYDIS_REGISTER_RAX && orig_reg <= ZYDIS_REGISTER_RDI) {
                    new_reg_id = (uint8_t)(new_reg - ZYDIS_REGISTER_RAX);
                } else if (orig_reg >= ZYDIS_REGISTER_R8 && orig_reg <= ZYDIS_REGISTER_R15) {
                    new_reg_id = (uint8_t)(new_reg - ZYDIS_REGISTER_R8);
                }

                // CAS 1 : Le registre est encodé dans l'Opcode (ex: mov r10b, 0xAA)
                if (op->encoding == ZYDIS_OPERAND_ENCODING_OPCODE)
                {
                    // On cherche le segment de l'opcode
                    for (int j = 0; j < segments.count; ++j)
                    {
                        if (segments.segments[j].type == ZYDIS_INSTR_SEGMENT_OPCODE)
                        {
                            size_t opcode_offset = segments.segments[j].offset;
                            // Nettoie les 3 derniers bits de l'opcode et injecte le nouvel ID
                            target_bytes[opcode_offset] = (target_bytes[opcode_offset] & 0xF8) | (new_reg_id & 0x07);
                            break;
                        }
                    }
                }
                
                // CAS 2 : Le registre est dans l'octet ModR/M (ex: add, xor, mov reg, reg)
                else if (meta->instr.raw.modrm.offset > 0)
                {
                    size_t modrm_offset = meta->instr.raw.modrm.offset;
                    uint8_t modrm = target_bytes[modrm_offset];

                    if (op->encoding == ZYDIS_OPERAND_ENCODING_MODRM_REG)
                    {
                        // Le champ 'Reg' correspond aux bits 3, 4 et 5 (masque 0xC7 pour nettoyer)
                        target_bytes[modrm_offset] = (modrm & 0xC7) | ((new_reg_id & 0x07) << 3);
                    }
                    else if (op->encoding == ZYDIS_OPERAND_ENCODING_MODRM_RM)
                    {
                        // Le champ 'R/M' correspond aux bits 0, 1 et 2 (masque 0xF8 pour nettoyer)
                        target_bytes[modrm_offset] = (modrm & 0xF8) | (new_reg_id & 0x07);
                    }
                }
            }
        }
    }
}

void
apply_mutations(uint8_t* data, size_t length, BasicBlock* root)
{
    printf("\n----------- Applying Mutations to Memory -----------\n");

    // 1. Débloquer la protection en écriture de la mémoire (.text)
    long page_size = sysconf(_SC_PAGESIZE);
    uintptr_t page_start = (uintptr_t)data & ~(page_size - 1);
    if (mprotect((void*)page_start, page_size * 2, PROT_READ | PROT_WRITE | PROT_EXEC) == -1)
    {
        perror("[-] mprotect failed in apply_mutations");
        return;
    }

    for (size_t b = 0; b < cache.size; b++)
    {
        BasicBlock* bb = cache.items[b];
        size_t current_instr_offset = bb->original_addr;

        for (size_t i = 0; i < bb->meta_count; i++)
        {
            MetaInstruction* meta = &bb->meta[i];

            patch_instruction_in_memory(data, current_instr_offset, meta, bb);

            current_instr_offset += meta->instr.length;
        }
    }

    printf("[+] Mutations successfully flashed into memory.\n");
}

void
analyze_payload(uint8_t* data, size_t length)
{
	printf("\nAnalyzing payload at %p (size: %zu bytes)\n", data, length);

	// 1. Construction du graphe (ton code actuel)
	BasicBlock* entry_bb = build_block_recursive(data, length, 0);

	// 2. Récupérer TOUS les blocs uniques dans un Vector
	// On réutilise ton cache global ou on fait un petit parcours
	Vector* all_blocks = get_all_blocks_from_graph(entry_bb);

	// 3. Analyser les registres GEN/KILL pour CHAQUE bloc (le calcul local)
	for (size_t i = 0; i < vector_size(all_blocks); i++)
	{
		compute_block_registers(vector_get(all_blocks, i));
	}

	// 4. Analyser la Liveness (la propagation globale dont je parlais)
	analyze_liveness(all_blocks);

	printf("Control-flow analysis completed. Total blocks: %zu\n", vector_size(all_blocks));

	// 5. Affichage final
	ZydisFormatter formatter;
	ZydisFormatterInit(&formatter, ZYDIS_FORMATTER_STYLE_INTEL);

	printf("\n----------- Control Flow Graph -----------\n");
	print_graph_cfg(&formatter, entry_bb, "ENTRY");

	printf("\n----------- Register Usage Analysis -----------\n");
	print_graph_registers(entry_bb);

	printf("\n----------- Starting Mutation -----------\n");

	mutate_registers(entry_bb);

	printf("\n----------- Mutated Control Flow Graph -----------\n");
	print_graph_cfg(&formatter, entry_bb, "ENTRY");
	printf("Ready for code generation...\n");

	apply_mutations(data, length, entry_bb);
	printf("Mutations applied to the payload in memory.\n");
	
	vector_delete(all_blocks);
}
