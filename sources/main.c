#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <string.h>
#include "payload/payload.h"
#include "parse.h"

typedef void (*payload_func)();

void
parse_payload(uint8_t *payload_ptr, size_t total_size)
{
    size_t offset = 0;

    while (offset < total_size)
	{
        printf("--- Offset: %zu ---\n", offset);
        
        // On passe le pointeur vers l'instruction actuelle
        Instruction instr = parse_next_instruction(payload_ptr + offset);

        // Si la taille est 0, on risque une boucle infinie (erreur de parsing)
        if (instr.size == 0)
		{
            printf("Erreur: Taille d'instruction nulle à l'offset %zu\n", offset);
            break;
        }

        // Affichage des infos extraites
        printf("  Opcode: 0x%02X\n", instr.opcode);
        if (instr.prefix) printf("  Prefix REX: 0x%02X\n", instr.prefix);
        if (instr.has_imm) printf("  Immediate: 0x%X\n", (uint32_t)instr.immediate);
        printf("  Total Size: %d bytes\n", instr.size);

        // On avance le curseur du nombre d'octets consommés
        offset += instr.size;
    }
}

int
main(void)
{
	payload_func execute_me = (payload_func)wd_payload;

    printf("Exécution du payload à l'adresse : %p\nTaille du payload : %llu octets\n", (void*)execute_me, wd_payload_size);


	parse_payload(wd_payload, wd_payload_size);

	return 0;
}