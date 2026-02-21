#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include <Zydis/Zydis.h>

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
