#include "analysis.h"
#include "vector/vector.h"

static const char* REGISTER_NAMES[] = {
	"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
	"r8",  "r9",  "r10", "r11", "r12", "r13", "r14", "r15",
	"r16", "r17", "r18", "r19", "r20", "r21", "r22", "r23",
	"r24", "r25", "r26", "r27", "r28", "r29", "r30", "r31"
};
static const size_t REGISTER_COUNT = sizeof(REGISTER_NAMES) / sizeof(REGISTER_NAMES[0]);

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
	printf("\n------------------------------------------\n");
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

void
print_block_content(ZydisFormatter* formatter, BasicBlock* bb, size_t depth)
{
	MetaInstruction* current = bb->meta;
	ZyanU64 current_addr = bb->original_addr;

	uint8_t token_buffer[256]; 

	for (size_t i = 0; i < bb->meta_count; i++)
	{
		print_indent(depth);

		printf("|   \033[36m%04" PRIx64 "\033[0m: ", current_addr);

		for (int b = 0; b < current->instr.length; b++)
		{
			printf("\033[90m%02X\033[0m ", current->raw_bytes[b]);
		}

		int padding = 30 - (current->instr.length * 3);
		for (int p = 0; p < (padding > 0 ? padding : 1); p++) printf(" ");

		const ZydisFormatterToken* token;

		if (ZYAN_SUCCESS(ZydisFormatterTokenizeInstruction(
			formatter, 
			&current->instr, 
			current->operands,
			current->instr.operand_count_visible, 
			token_buffer,
			sizeof(token_buffer),
			current_addr,
			&token,
			ZYAN_NULL
		))) 
		{
			while (ZYAN_TRUE) 
			{
				ZydisTokenType type;
				ZyanConstCharPointer value;
				ZydisFormatterTokenGetValue(token, &type, &value);

				switch (type)
				{
					case ZYDIS_TOKEN_MNEMONIC:      printf("\033[1;37m%s\033[0m", value); break;
					case ZYDIS_TOKEN_REGISTER:      printf("\033[33m%s\033[0m", value);   break;
					case ZYDIS_TOKEN_IMMEDIATE:     printf("\033[32m%s\033[0m", value);   break;
					case ZYDIS_TOKEN_ADDRESS_ABS:   
					case ZYDIS_TOKEN_DISPLACEMENT:  printf("\033[35m%s\033[0m", value);   break;
					default:                        printf("\033[0m%s", value);           break;
				}

				if (ZYAN_FAILED(ZydisFormatterTokenNext(&token))) break;
			}
		}
		else
		{
			char buffer[256];
			ZydisFormatterFormatInstruction(formatter, &current->instr, current->operands,
											current->instr.operand_count_visible, 
											buffer, sizeof(buffer), current_addr, ZYAN_NULL);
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
__print_graph_registers(BasicBlock* bb, BasicBlock* prev)
{
	if (!bb) return;

	print_block_registers(bb);

	if (bb->target && (!prev || prev && !prev->is_target_loop_back)) __print_graph_registers(bb->target, bb);
	if (bb->fallthrough && (!prev || prev && !prev->is_fallthrough_loop_back)) __print_graph_registers(bb->fallthrough, bb);
}

void
print_graph_registers(BasicBlock* bb)
{
	__print_graph_registers(bb, NULL);
}
