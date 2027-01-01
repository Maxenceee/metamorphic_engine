#include "analysis.h"
#include "vector/vector.h"

void 
print_register_mask(uint32_t mask)
{
	if (mask == 0)
	{
		printf("\033[90mnone\033[0m");
		return;
	}

	bool first = true;
	for (int i = 0; i < REGISTER_COUNT; i++)
	{
		if (mask & (1 << i))
		{
			if (!first) printf(", ");
			printf("\033[1;33m%s\033[0m", REGISTER_NAMES[i]);
			first = false;
		}
	}
}

void
print_block_registers(BasicBlock* bb)
{
	if (!bb) return;

	printf("\033[1;36m[Analyse Flux de Données - 0x%" PRIx64 "]\033[0m\n", bb->original_addr);
	
	printf("  \033[1mGEN\033[0m  (Lus en entrée)   : ");
	print_register_mask(bb->regs_read);
	printf("\n");

	printf("  \033[1mKILL\033[0m (Écrasés dans bb) : ");
	print_register_mask(bb->regs_write);
	printf("\n");

	printf("  \033[1;31mLIVE-IN\033[0m (Vifs en entrée)  : ");
	print_register_mask(bb->live_in);
	printf("\n");

	printf("  \033[1;32mLIVE-OUT\033[0m (Vifs après) : ");
	print_register_mask(bb->live_out);
	printf("\n");
	printf("  \033[1mFLAGS\033[0m    (RFLAGS)       : R=%d W=%d | IN=%d OUT=%d\n",
		bb->flags_read, bb->flags_write, bb->flags_live_in, bb->flags_live_out);
	printf("------------------------------------------\n");
}

int
cmp_basic_block(void *a, void *b)
{
	BasicBlock *bb_a = (BasicBlock*)a;
	BasicBlock *bb_b = (BasicBlock*)b;
	return (bb_a->original_addr == bb_b->original_addr) ? 0 : (bb_a->original_addr < bb_b->original_addr ? -1 : 1);
}

void
print_indent(size_t depth)
{
	for (size_t i = 0; i < depth; i++)
	{
		printf("    ");
	}
}

static void
render_tokens(BasicBlock* bb, MetaInstruction* meta, const ZydisFormatterToken* token, bool is_mutation_line, bool show_new_reg)
{
	const ZydisFormatterToken* t = token;

	while (ZYAN_TRUE)
	{
		ZydisTokenType type;
		ZyanConstCharPointer value;
		ZydisFormatterTokenGetValue(t, &type, &value);

		switch (type)
		{
			case ZYDIS_TOKEN_MNEMONIC: {
				if (show_new_reg)
					printf("\033[1;90m%s\033[0m", value);
				else
					printf("\033[1;37m%s\033[0m", value);
				break;
			}
			case ZYDIS_TOKEN_REGISTER: {
				ZydisRegister actual_reg = ZYDIS_REGISTER_NONE;
				// Identification du registre
				for (int i = 0; i < meta->instr.operand_count; i++)
				{
					if (meta->operands[i].type == ZYDIS_OPERAND_TYPE_REGISTER)
					{
						ZydisRegister r = meta->operands[i].reg.value;
						// On récupère le nom exact que Zydis donne à ce registre
						const char* zydis_name = ZydisRegisterGetString(r);

						// Si le texte du token correspond au nom du registre de l'opérande
						if (zydis_name && strcmp(zydis_name, value) == 0)
						{
							actual_reg = r;
							break;
						}
					}
				}

				ZydisRegister renamed_to = ZYDIS_REGISTER_NONE;
				ZydisRegister canonical = ZYDIS_REGISTER_NONE;

				if (actual_reg != ZYDIS_REGISTER_NONE)
				{
					canonical = ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LONG_64, actual_reg);
					renamed_to = bb->rename_map[canonical];
				}

				// Affichage selon le contexte (Mutation ou Normal)
				if (is_mutation_line && renamed_to != ZYDIS_REGISTER_NONE && renamed_to != actual_reg)
				{
					if (show_new_reg)
					{
						ZyanU8 hw_id = (ZyanU8)ZydisRegisterGetId(renamed_to);
						ZydisRegisterClass reg_class = ZydisRegisterGetClass(actual_reg);
						
						ZydisRegister final_reg;
						if (reg_class == ZYDIS_REGCLASS_GPR8)
						{
							// Dans ton enum Zydis, les GPR8 sont mappés ainsi :
							// 0-3: AL, CL, DL, BL
							// 4-7: AH, CH, DH, BH  <-- LE TROU NOIR
							// 8-11: SPL, BPL, SIL, DIL
							// 12-15: R8B, R9B, R10B, R11B
							
							// Si on veut les registres uniformes du x64 (SPL, DIL, R8B...), 
							// on doit ajouter +4 à l'ID matériel pour sauter AH-BH
							if (hw_id >= 4)
							{
								final_reg = ZydisRegisterEncode(reg_class, hw_id + 4);
							}
							else
							{ 
								final_reg = ZydisRegisterEncode(reg_class, hw_id);
							}
						}
						else
						{
							// Pour 16, 32 et 64 bits, le mapping est linéaire (0=AX, 11=R11W, etc.)
							final_reg = ZydisRegisterEncode(reg_class, hw_id);
						}

						// Sécurité au cas où l'encodage échoue
						const char* name = (final_reg == ZYDIS_REGISTER_NONE) ? 
										ZydisRegisterGetString(renamed_to) : 
										ZydisRegisterGetString(final_reg);

						printf("\033[42;30m%s\033[0m", name);
					}
					else
						printf("\033[41;37m%s\033[0m", value);
				}
				else
				{
					printf("\033[33m%s\033[0m", value);
				}
				break;
			}
			case ZYDIS_TOKEN_IMMEDIATE:
				printf("\033[32m%s\033[0m", value);
				break;
			case ZYDIS_TOKEN_ADDRESS_ABS:   
			case ZYDIS_TOKEN_DISPLACEMENT:
				printf("\033[35m%s\033[0m", value);
				break;
			default:
				printf("\033[0m%s", value);
				break;
		}

		if (ZYAN_FAILED(ZydisFormatterTokenNext(&t)))
			break;
	}
}

void
print_block_content(ZydisFormatter* formatter, BasicBlock* bb, size_t depth)
{
	MetaInstruction* current = bb->meta;
	ZyanU64 current_addr = bb->original_addr;
	uint8_t token_buffer[256]; 

	for (size_t i = 0; i < bb->meta_count; i++)
	{
		const ZydisFormatterToken* token;
		bool has_mutation = false;

		if (ZYAN_SUCCESS(ZydisFormatterTokenizeInstruction(formatter, &current->instr, current->operands,
			current->instr.operand_count, token_buffer, sizeof(token_buffer), current_addr, &token, ZYAN_NULL))) 
		{
			// Scan pour détecter si on doit faire un diff
			const ZydisFormatterToken* scan = token;
			while (ZYAN_TRUE)
			{
				ZydisTokenType type; ZyanConstCharPointer val;
				ZydisFormatterTokenGetValue(scan, &type, &val);
				if (type == ZYDIS_TOKEN_REGISTER)
				{
					for (int o = 0; o < current->instr.operand_count; o++)
					{
						if (current->operands[o].type == ZYDIS_OPERAND_TYPE_REGISTER && strcmp(ZydisRegisterGetString(current->operands[o].reg.value), val) == 0)
						{
							ZydisRegister cano = ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LONG_64, current->operands[o].reg.value);
							if (bb->rename_map[cano] != ZYDIS_REGISTER_NONE && bb->rename_map[cano] != current->operands[o].reg.value)
							{
								has_mutation = true;
								break;
							}
						}
					}
				}
				if (has_mutation || ZYAN_FAILED(ZydisFormatterTokenNext(&scan)))
					break;
			}

			if (has_mutation)
			{
				// --- LIGNE ANCIENNE (-) ---
				print_indent(depth);
				printf("\033[31m[-] \033[36m");
				int addr_size = printf("%04" PRIx64 , current_addr);
				printf("\033[0m: ");
				for (int b = 0; b < current->instr.length; b++)
				{
					printf("\033[90m%02X\033[0m ", current->raw_bytes[b]);
				}
				int pad = 30 - (current->instr.length * 3);
				printf("%*s", (pad > 0 ? pad : 1), "");
				render_tokens(bb, current, token, true, false);
				printf("\n");

				// --- LIGNE NOUVELLE (+) ---
				print_indent(depth);
				printf("\033[32m[+]%*s\033[0m: ", addr_size + 1, ""); // On s'aligne après l'adresse
				printf("%*s", 30 + (current->instr.length * 0), ""); // On saute les bytes pour la ligne +
				render_tokens(bb, current, token, true, true);
			}
			else
			{
				// --- AFFICHAGE NORMAL ---
				print_indent(depth);
				printf("|   \033[36m%04" PRIx64 "\033[0m: ", current_addr);
				for (int b = 0; b < current->instr.length; b++)
				{
					printf("\033[90m%02X\033[0m ", current->raw_bytes[b]);
				}
				int pad = 30 - (current->instr.length * 3);
				printf("%*s", (pad > 0 ? pad : 1), "");
				render_tokens(bb, current, token, false, false);
			}
		}
		else
		{
			// Fallback
			print_indent(depth);
			printf("|   \033[36m%04" PRIx64 "\033[0m: ", current_addr);

			char buffer[256];
			ZydisFormatterFormatInstruction(formatter, &current->instr, current->operands,
				current->instr.operand_count, buffer, sizeof(buffer), current_addr, ZYAN_NULL);
			printf("%s", buffer);
		}

		printf("\n");
		current_addr += current->instr.length;
		current++;
	}
}

void
print_graph_visual(Vector* cache, ZydisFormatter* formatter, BasicBlock* bb, size_t depth, char* label)
{
	if (!bb) return;

	if (vector_find(cache, cmp_basic_block, bb) != NULL)
	{
		print_indent(depth);
		printf("\033[1;33m+-- %s\033[0m [Addr: 0x%" PRIx64 "] \033[1;31m(LOOP BACK TO 0x%" PRIx64 ")\033[0m\n", label, bb->original_addr, bb->original_addr);
		return;
	}

	vector_push_back(cache, bb);

	print_indent(depth);
	printf("\033[1;32m+-- %s\033[0m [Addr: \033[1;34m0x%" PRIx64 "\033[0m] (%zu instrs)", label, bb->original_addr, bb->meta_count);

	if (bb->is_target_loop_back || bb->is_fallthrough_loop_back)
	{
		printf(" \033[1;31m(LOOP BACK)\033[0m");
	}

	printf("\n");

	print_block_content(formatter, bb, depth);

	if (bb->target)
	{
		print_indent(depth);
		printf("|   |\n");

		char* target_label = "JUMP TARGET";

		// On regarde la dernière instruction du bloc pour déterminer le label
		if (bb->meta_count > 0)
		{
			ZyanU32 last_mnemonic = bb->meta[bb->meta_count - 1].instr.mnemonic;
			
			if (last_mnemonic == ZYDIS_MNEMONIC_CALL)
			{
				target_label = "CALL TARGET";
			}
			else if (bb->fallthrough)
			{ 
				// S'il y a un target ET un fallthrough, c'est un saut conditionnel (Jcc)
				target_label = "JUMP (TRUE)";
			}
		}

		// On ajoute une indication visuelle si c'est une boucle
		char final_label[256];
		if (bb->is_target_loop_back)
		{
			snprintf(final_label, sizeof(final_label), "%s [LOOP BACK]", target_label);
		}
		else
		{
			snprintf(final_label, sizeof(final_label), "%s", target_label);
		}

		print_graph_visual(cache, formatter, bb->target, depth + 1, final_label);
	}

	if (bb->fallthrough)
	{
		print_indent(depth);
		printf("|   |\n");

		char* ft_label = "FALLTHROUGH";

		if (bb->meta_count > 0)
		{
			ZyanU32 last_mnemonic = bb->meta[bb->meta_count - 1].instr.mnemonic;
			if (bb->target && last_mnemonic != ZYDIS_MNEMONIC_CALL)
			{
				ft_label = "JUMP (FALSE)";
			}
		}

		print_graph_visual(cache, formatter, bb->fallthrough, depth, ft_label);
	}
}

void
print_graph_cfg(ZydisFormatter* formatter, BasicBlock* bb, char* label)
{
	Vector *cache = vector_new(sizeof(BasicBlock*), 0);

	print_graph_visual(cache, formatter, bb, 0, label);

	vector_delete(cache);
}

void
__print_graph_registers(Vector* visited, BasicBlock* bb)
{
	if (!bb) return;

	if (vector_find(visited, cmp_basic_block, bb) != NULL)
		return;
	vector_push_back(visited, bb);

	print_block_registers(bb);

	if (bb->target) __print_graph_registers(visited, bb->target);
	if (bb->fallthrough) __print_graph_registers(visited, bb->fallthrough);
}

void
print_graph_registers(BasicBlock* bb)
{
	Vector* visited = vector_new(sizeof(BasicBlock*), 16);
	__print_graph_registers(visited, bb);
	vector_delete(visited);
}
