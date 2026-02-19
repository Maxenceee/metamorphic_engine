#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct {
    uint8_t  prefix;      // REX prefix (pour le 64-bit)
    uint8_t  opcode;      // L'instruction elle-même
    uint8_t  modrm;       // L'octet de mode (registres/mémoire)
    uint32_t immediate;   // Valeur constante (si présente)
    int      size;        // Taille totale en octets
    int      has_imm;     // Flag pour savoir s'il y a un paramètre immédiat
} Instruction;

Instruction parse_next_instruction(uint8_t *buffer) {
    Instruction instr = {0};
    int cursor = 0;

    // 1. Gestion du préfixe REX (spécifique au x64)
    // En x64, les octets 0x40 à 0x4F sont des préfixes pour étendre les registres
    if (buffer[cursor] >= 0x40 && buffer[cursor] <= 0x4F) {
        instr.prefix = buffer[cursor];
        cursor++;
    }

    // 2. Extraction de l'Opcode
    instr.opcode = buffer[cursor];
    cursor++;

    // 3. Analyse de l'Opcode pour déterminer la suite
    // C'est ici que le "moteur" doit connaître les règles de l'architecture
    switch (instr.opcode) {
        
        case 0x89: // MOV r/m64, r64 (Déplacement entre registres)
            instr.modrm = buffer[cursor];
            // On décode le ModR/M
            int reg_source = (instr.modrm >> 3) & 0x07;
            int reg_dest   = instr.modrm & 0x07;
            cursor++;
            break;

        case 0xB8: // MOV EAX, imm32 (ou RAX avec préfixe)
        case 0xB9: // MOV ECX, imm32
            // Ces opcodes incluent le registre dans l'octet lui-même !
            int target_reg = instr.opcode - 0xB8; 
            instr.immediate = *(uint32_t*)(buffer + cursor);
            instr.has_imm = 1;
            cursor += 4;
            break;

        case 0x90: // NOP
            // Instruction d'un seul octet, rien à faire
            break;

        case 0x05: // ADD EAX, imm32
            instr.immediate = *(uint32_t*)(buffer + cursor);
            instr.has_imm = 1;
            cursor += 4;
            break;

        default:
            // Si l'opcode est inconnu, on a un problème de désynchronisation
            printf("Opcode inconnu ou trop complexe pour ce parser simple\n");
            break;
    }

    instr.size = cursor;
    return instr;
}