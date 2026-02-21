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
} BasicBlock;

void mutate_registers(uint8_t *data, ZydisDecodedInstruction *instr, ZydisDecodedOperand *operands, ZyanUSize offset)
{
	
	// On cible : MOV REG, IMM (Opcodes 0xB8...0xBF)
	// Ces instructions sont encodées sur 1 octet d'opcode (qui contient le reg) + 4 octets d'imm
	if (instr->mnemonic == ZYDIS_MNEMONIC_MOV && 
		instr->length == 5 && 
		operands[0].type == ZYDIS_OPERAND_TYPE_REGISTER)
	{

		ZydisRegister old_reg = operands[0].reg.value;
		
		// On ne veut pas toucher à RAX (0x2000004) pour ne pas casser le syscall
		if (old_reg == ZYDIS_REGISTER_EAX || old_reg == ZYDIS_REGISTER_RAX) return;

		printf("   [REG-SWAP] Instruction MOV détectée à l'offset %zu\n", offset);

		// Simulation : On change le registre de destination
		// L'octet d'opcode est 0xB8 + index_du_registre
		// 0=EAX, 1=ECX, 2=EDX, 3=EBX, 7=EDI...
		
		uint8_t current_reg_id = data[offset] - 0xB8;
		uint8_t new_reg_id = 3; // On force vers EBX (pour le test)

		if (current_reg_id != new_reg_id)
		{
			data[offset] = 0xB8 + new_reg_id;
			printf("              Ancien Reg ID: %d -> Nouveau: %d (EBX)\n", current_reg_id, new_reg_id);
		}
	}
}

void
mutate_mov_to_push_pop(uint8_t *data, ZydisDecodedInstruction *instr, ZyanUSize offset)
{
	// On cible uniquement 'mov reg, imm32' (Opcodes 0xB8 à 0xBF)
	// Ces instructions font exactement 5 octets
	
	if (instr->mnemonic == ZYDIS_MNEMONIC_MOV && instr->length == 5)
	{
		printf("   [MUTATION] Remplacement de MOV par PUSH/POP à l'offset %zu\n", offset);

		uint8_t original_imm[4];
		memcpy(original_imm, data + offset + 1, 4); // On récupère l'immédiat (les 4 octets après l'opcode)
		
		uint8_t reg_index = data[offset] - 0xB8; // On identifie le registre (0=RAX, 1=RCX, etc.)

		// Nouvelle séquence : 
		// PUSH imm32 (0x68 + imm32) = 5 octets
		// POP reg (0x58 + reg_index) = 1 octet
		// TOTAL = 6 octets. Mince, ça dépasse de 1 octet !
		
		// Tentons une substitution de même taille :
		// MOV EAX, 1  (5 octets) -> B8 01 00 00 00
		// Parfois, on peut juste changer l'encodage pour tromper les signatures.
	}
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
	ZydisDecoder decoder;
	ZydisDecoderInit(&decoder, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64);

	BasicBlock *bb = calloc(1, sizeof(BasicBlock));
    bb->original_addr = start_offset;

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

		ZyanU64 current_instr_offset = offset;
		offset += instr.length;

		if (instr.mnemonic == ZYDIS_MNEMONIC_RET)
		{
            bb->exit_type = EDGE_TYPE_RET;
            break;
        }

		if (instr.mnemonic == ZYDIS_MNEMONIC_CALL || instr.mnemonic == ZYDIS_MNEMONIC_JMP)
		{
            ZyanU64 target_addr;
            ZydisCalcAbsoluteAddress(&instr, &operands[0], current_instr_offset, &target_addr);
            
            // Récursion vers la cible
            bb->target = build_block_recursive(payload, size, target_addr);
            
            // Pour un CALL, on doit aussi parser la suite du code (fallthrough) après le retour
            if (instr.mnemonic == ZYDIS_MNEMONIC_CALL) {
                bb->fallthrough = build_block_recursive(payload, size, offset);
            }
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
    ZyanUSize offset = 0;
    MetaInstruction* current = bb->meta;

    while (current && current < bb->meta + bb->meta_count)
	{
        print_indent(depth);
        printf("|   %04" PRIx64 ": ", offset);

        char buffer[256];
        ZydisFormatterFormatInstruction(formatter, &current->instr, current->operands,
                                        current->instr.operand_count_visible, 
                                        buffer, sizeof(buffer), offset, ZYAN_NULL);
        
        printf("%s\n", buffer);
        offset += current->instr.length;
        current++;
    }
}

void
print_graph_visual(ZydisFormatter* formatter, BasicBlock* bb, size_t depth, char* label)
{
    if (!bb) return;

    print_indent(depth);
    printf("\033[1;32m+-- %s\033[0m [Addr: \033[1;34m0x%" PRIx64 "\033[0m] (%zu instrs)\n", 
           label, bb->original_addr, bb->meta_count);
    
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