#include "parse.h"

Instruction
parse_next_instruction(uint8_t *buffer)
{
    Instruction instr = {0};
    int cursor = 0;

    // 1. Préfixe REX (0x40 - 0x4F)
    if (buffer[cursor] >= 0x40 && buffer[cursor] <= 0x4F)
	{
        instr.prefix = buffer[cursor];
        cursor++;
    }

    instr.opcode = buffer[cursor++];

    switch (instr.opcode)
	{
        // MOV RAX, imm32 (ou imm64 si préfixe 0x48)
        // Les opcodes 0xB8 + reg (B8=RAX, BF=RDI, BA=RDX)
        case 0xB8: case 0xB9: case 0xBA: case 0xBB: 
        case 0xBC: case 0xBD: case 0xBE: case 0xBF:
            instr.has_imm = 1;
            // Si préfixe 0x48, c'est souvent un imm64, mais MOV EAX (B8) 
            // reste souvent sur 4 octets pour les petites valeurs.
            // Dans ton payload, NASM encode MOV RDI, 1 sur 5 octets (BF 01 00 00 00)
            instr.immediate = *(uint32_t*)(buffer + cursor);
            cursor += 4;
            break;

        // LEA r64, [rel ...]
        case 0x8D:
            instr.modrm = buffer[cursor++]; // Octet ModR/M
            // En x64, Mod=00 et R/M=101 signifie RIP-relative
            instr.immediate = *(uint32_t*)(buffer + cursor); // Le déplacement 32-bit
            instr.has_imm = 1;
            cursor += 4;
            break;

        // SYSCALL (0x0F 0x05)
        case 0x0F:
            if (buffer[cursor] == 0x05)
			{
                cursor++; // On consomme le 0x05
            }
            break;

        // RET
        case 0xC3:
            break;

        default:
            printf("Opcode inconnu: 0x%02X\n", instr.opcode);
            break;
    }

    instr.size = cursor;
    return instr;
}