#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include <Zydis/Zydis.h>
#include "analysis.h"

typedef enum {
	EDGE_TYPE_NONE,
	EDGE_TYPE_JMP,      // Saut inconditionnel
	EDGE_TYPE_JCC,      // Saut conditionnel (True/False)
	EDGE_TYPE_CALL,     // Appel de fonction
	EDGE_TYPE_RET       // Fin de branche
} EdgeType;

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

	struct BasicBlock *target;     // Cible du CALL ou JMP
	struct BasicBlock *fallthrough; // Bloc suivant si le saut n'est pas pris (JCC)
	
	EdgeType exit_type;
	ZyanBool visited;
} BasicBlock;

typedef struct {
    BasicBlock **items;
    size_t size;
    size_t capacity;
} BlockVector;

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

uint32_t
get_reg_mask_bit(ZydisRegister reg)
{
	if (reg == ZYDIS_REGISTER_NONE) return 0;

	ZydisRegister root = ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LONG_64, reg);

	if (root >= ZYDIS_REGISTER_RAX && root <= ZYDIS_REGISTER_R15)
	{
		return (1 << (root - ZYDIS_REGISTER_RAX));
	}
	return 0;
}

void
fill_meta_instruction(
	MetaInstruction *meta, 
	ZydisDecodedInstruction *instr, 
	ZydisDecodedOperand *operands, 
	uint8_t *raw_ptr)
{
	// Copie de la structure décodée
	meta->instr = *instr;
	memcpy(meta->operands, operands, sizeof(ZydisDecodedOperand) * instr->operand_count);
	
	// Copie des octets bruts pour mutation ultérieure
	memcpy(meta->raw_bytes, raw_ptr, instr->length);
	
	meta->used_regs_mask = 0;
	meta->modified_regs_mask = 0;

	// Analyse des registres par opérande
	for (int i = 0; i < instr->operand_count; i++)
	{
		if (meta->operands[i].type == ZYDIS_OPERAND_TYPE_REGISTER)
		{
			uint32_t bit = get_reg_mask_bit(meta->operands[i].reg.value);
			
			if (meta->operands[i].actions & ZYDIS_OPERAND_ACTION_READ)
				meta->used_regs_mask |= bit;
			if (meta->operands[i].actions & ZYDIS_OPERAND_ACTION_WRITE)
				meta->modified_regs_mask |= bit;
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
            bb->exit_type = EDGE_TYPE_RET;
            break;
        }

		if (instr.mnemonic == ZYDIS_MNEMONIC_CALL)
		{
			ZyanU64 target_addr;
			if (ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&instr, &operands[0], instr_absolute_addr, &target_addr)) && target_addr < size)
			{
				bb->target = build_block_recursive(payload, size, target_addr);
			}
			// Un CALL continue TOUJOURS sur l'instruction suivante
			bb->fallthrough = build_block_recursive(payload, size, offset);
			break;
        }

		if (instr.mnemonic == ZYDIS_MNEMONIC_JMP)
		{
            ZyanU64 target_addr;
            if (ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&instr, &operands[0], instr_absolute_addr, &target_addr)) && target_addr < size)
			{
                bb->target = build_block_recursive(payload, size, target_addr);
            }
            break; // Pas de fallthrough pour un JMP
        }

		if (instr.meta.category == ZYDIS_CATEGORY_COND_BR)
		{
            ZyanU64 target_addr;
            if (ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&instr, &operands[0], instr_absolute_addr, &target_addr)) && target_addr < size)
			{
                bb->target = build_block_recursive(payload, size, target_addr);
            }
            // Important : On analyse aussi la suite (si la condition est fausse)
            bb->fallthrough = build_block_recursive(payload, size, offset);
            break;
        }
	}

	bb->meta = meta_array;
	bb->meta_count = meta_count;
	return bb;
}

void
print_indent(size_t depth)
{
    for (size_t i = 0; i < depth; i++) {
        printf("    ");
    }
}

void
print_block_content(ZydisFormatter* formatter, BasicBlock* bb, size_t depth)
{
	MetaInstruction* current = bb->meta;
	ZyanU64 current_addr = bb->original_addr;

	// Buffer pour stocker les tokens (256 octets suffisent largement pour une instruction x86)
	uint8_t token_buffer[256]; 

	for (size_t i = 0; i < bb->meta_count; i++)
	{
		print_indent(depth);
		
		// 1. ADRESSE (Cyan)
		printf("|   \033[36m%04" PRIx64 "\033[0m: ", current_addr);

		// 2. RAW BYTES (Gris)
		for (int b = 0; b < current->instr.length; b++) {
			printf("\033[90m%02X\033[0m ", current->raw_bytes[b]);
		}
		
		int padding = 30 - (current->instr.length * 3);
		for (int p = 0; p < (padding > 0 ? padding : 1); p++) printf(" ");

		// 3. TOKENIZATION (Fixé ici)
		const ZydisFormatterToken* token;

		if (ZYAN_SUCCESS(ZydisFormatterTokenizeInstruction(
            formatter, 
            &current->instr, 
            current->operands,
            current->instr.operand_count_visible, 
            token_buffer,           // void* buffer
            sizeof(token_buffer),   // ZyanUSize length
            current_addr,           // ZyanU64 runtime_address
            &token,                 // ZydisFormatterTokenConst** token
            ZYAN_NULL               // void* user_data
        ))) 
		{
			while (ZYAN_TRUE) 
			{
				ZydisTokenType type;
				ZyanConstCharPointer value;
				ZydisFormatterTokenGetValue(token, &type, &value);

				switch (type) {
					case ZYDIS_TOKEN_MNEMONIC:      printf("\033[1;37m%s\033[0m", value); break;
					case ZYDIS_TOKEN_REGISTER:      printf("\033[33m%s\033[0m", value);   break;
					case ZYDIS_TOKEN_IMMEDIATE:     printf("\033[32m%s\033[0m", value);   break;
					case ZYDIS_TOKEN_ADDRESS_ABS:   
					case ZYDIS_TOKEN_DISPLACEMENT:  printf("\033[35m%s\033[0m", value);   break;
					default:                        printf("\033[0m%s", value);           break;
				}

				if (ZYAN_FAILED(ZydisFormatterTokenNext(&token))) break;
			}
		} else {
			// Fallback si la tokenisation échoue (ne devrait pas arriver)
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
print_graph_visual(ZydisFormatter* formatter, BasicBlock* bb, size_t depth, char* label)
{
    if (!bb) return;

	if (bb->visited)
	{
        print_indent(depth);
        printf("\033[1;33m+-- %s\033[0m [Addr: 0x%" PRIx64 "] \033[1;31m(LOOP BACK TO 0x%" PRIx64 ")\033[0m\n", label, bb->original_addr, bb->original_addr);
        return;
    }

	bb->visited = ZYAN_TRUE;

    print_indent(depth);
    printf("\033[1;32m+-- %s\033[0m [Addr: \033[1;34m0x%" PRIx64 "\033[0m] (%zu instrs)\n", label, bb->original_addr, bb->meta_count);
    
    print_block_content(formatter, bb, depth);

    if (bb->target)
	{
        print_indent(depth);
        printf("|   |\n");
        
        char* target_label;
        if (bb->exit_type == EDGE_TYPE_CALL) target_label = "CALL TARGET";
        else if (bb->exit_type == EDGE_TYPE_JCC) target_label = "JUMP (TRUE)";
        else target_label = "JUMP TARGET";
        
        print_graph_visual(formatter, bb->target, depth + 1, target_label);
    }

    if (bb->fallthrough)
	{
        print_indent(depth);
        printf("|   |\n");
        
        char* ft_label = (bb->exit_type == EDGE_TYPE_JCC) ? "JUMP (FALSE)" : "FALLTHROUGH";
        print_graph_visual(formatter, bb->fallthrough, depth, ft_label);
    }
}

void
analyze_payload(uint8_t* data, size_t length)
{
	BasicBlock* bb = build_block_recursive(data, length, 0);

	ZydisFormatter formatter;
	ZydisFormatterInit(&formatter, ZYDIS_FORMATTER_STYLE_INTEL);

	print_graph_visual(&formatter, bb, 0, "Payload");
}