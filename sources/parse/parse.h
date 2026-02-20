#ifndef PARSE_H
#define PARSE_H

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

Instruction	parse_next_instruction(uint8_t *buffer);

#endif /* PARSE_H */