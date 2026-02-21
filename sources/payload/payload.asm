[BITS 64]

global _payload
global _payload_size

section .rodata
    msg_start:  db "--- START METAMORPH TEST ---", 0x0a, 0
    msg_even:   db "Counter is EVEN", 0x0a, 0
    msg_odd:    db "Counter is ODD", 0x0a, 0
    msg_end:    db "--- END TEST ---", 0x0a, 0
    secret:     db "SUPER_SECRET_KEY", 0

section .text

align 16
_payload:
    push rbp
    mov rbp, rsp
    
    ; 1. Appel initial
    lea rsi, [rel msg_start]
    mov rdx, 29
    call _print_msg

    ; 2. Boucle complexe avec branchements
    mov r12, 0          ; Notre compteur de boucle
.main_loop:
    ; Test de parité pour créer deux branches (JCC)
    mov rax, r12
    test rax, 1
    jz .is_even
    
.is_odd:
    lea rsi, [rel msg_odd]
    mov rdx, 15
    call _print_msg
    jmp .continue

.is_even:
    lea rsi, [rel msg_even]
    mov rdx, 16
    call _print_msg

.continue:
    ; 3. Appel d'une fonction qui manipule des données
    mov rdi, r12
    call _complex_math
    
    inc r12
    cmp r12, 4
    jne .main_loop

    ; 4. Fin
    lea rsi, [rel msg_end]
    mov rdx, 17
    call _print_msg
    
    pop rbp
    ret

; --- Fonction : Calculs inutiles pour tester l'analyse de registres ---
_complex_math:
    push rbx
    mov rax, rdi
    imul rax, 1337      ; Multiplication
    xor rax, 0xDEADBEEF ; Opération logique
    mov rbx, 0x12345678
    add rax, rbx
    shl rax, 2          ; Shift
    pop rbx
    ret

; --- Fonction : Wrapper de Syscall Write ---
_print_msg:
    ; RSI et RDX doivent être settés avant l'appel
    mov rax, 0x2000004  ; syscall: write (macOS)
    mov rdi, 1          ; stdout
    syscall
    ret

; --- Fonction : Manipulation de chaîne (test LEA et loops) ---
_xor_logic:
    lea r8, [rel secret]
    mov rcx, 0
.loop_xor:
    mov al, byte [r8 + rcx]
    test al, al
    jz .done
    xor al, 0xFF        ; Mutation simple
    inc rcx
    jmp .loop_xor
.done:
    ret

_payload_size: dq $ - _payload