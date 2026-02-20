#ifndef BRANCH_H
#define BRANCH_H

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct BasicBlock {
    uint8_t *original_bytes;
    size_t size;
    struct BasicBlock *branch_true;  // Cible si condition respectée
    struct BasicBlock *branch_false; // Cible si condition non respectée (ou suivant)
    int is_exit;                     // Si le bloc finit par un RET
} BasicBlock;

#endif /* BRANCH_H */