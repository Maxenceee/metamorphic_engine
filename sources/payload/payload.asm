[BITS 64]

%ifdef __LINUX__
    %define _printf  printf
    %define _malloc  malloc
    %define _free    free
%endif

extern _printf
extern _malloc
extern _free

global _payload
global _payload_size

section .data
    crypto_key    dq 0xDEADBEEFCAFEBABE
    init_vector   dq 0x0123456789ABCDEF
    block_count   dq 20000              

section .rodata
    fmt_start     db "[STRESS-TEST] Starting Crypto-Simulation Engine...", 0x0a, 0
    fmt_progress  db "[PROGRESS] Blocks processed: %d / %d", 0x0a, 0
    fmt_checksum  db "[SUCCESS] Simulation finished. Checksum: 0x%016LLX", 0x0a, 0

section .text

align 16
_payload:
    push rbp
    mov rbp, rsp
    push r12
    push r13
    sub rsp, 16                 ; Aligné sur 16 octets

    ; --- LOG START ---
    lea rdi, [rel fmt_start]
    xor eax, eax
    call _printf

    ; Allocation buffer (20000 * 8 octets = 160KB)
    mov rdi, [rel block_count]
    shl rdi, 3                  
    call _malloc
    mov r12, rax                ; r12 = adresse du buffer (préservé)

    ; Initialisation du buffer
    xor rcx, rcx
.init_loop:
    mov [r12 + rcx*8], rcx
    inc rcx
    cmp rcx, [rel block_count]
    jl .init_loop

    ; --- EXECUTION DU BLOC ---
    mov rdi, r12
    mov rsi, [rel block_count]
    call _stress_crypto_core

    mov r13, rax                ; r13 = Checksum final

    ; --- LOG SUCCESS ---
    lea rdi, [rel fmt_checksum]
    mov rsi, r13                
    xor eax, eax
    call _printf

    ; Nettoyage
    mov rdi, r12
    call _free

    xor eax, eax
    add rsp, 16
    pop r13
    pop r12
    pop rbp
    ret


align 16
_stress_crypto_core:
    push rbp
    mov rbp, rsp
    push rbx
    push r12
    push r13
    push r14
    push r15
    sub rsp, 8                  ; Aligne la pile parfaitement à 16 octets

    mov r12, rdi                ; r12 = Base du buffer (Non-volatile)
    mov r13, rsi                ; r13 = Total des blocs (Non-volatile)
    
    mov r14, [rel crypto_key]    
    mov r15, [rel init_vector]   

    xor rbx, rbx                ; rbx = Compteur de boucle (0 à 20000) -> GARANTI PRÉSERVÉ PAR C

.block_loop:
    ; Calcul du modulo sans l'instruction 'div' instable
    ; On regarde si rbx est un multiple de 5000 via une méthode simple
    mov rax, rbx
    xor rdx, rdx
    mov rcx, 5000
    div rcx
    test rdx, rdx
    jnz .skip_log_stress

    ; Préparation sécurisée des arguments (printf va détruire rdi, rsi, rdx, r8...)
    mov rdi, rbx                ; Blocs traités actuels
    mov rsi, r13                ; Total des blocs
    call _print_crypto_progress

.skip_log_stress:
    ; On recharge l'élément du buffer (rbx est intact)
    mov r9, [r12 + rbx*8]        

    ; --- Mixage de registres ---
    mov r10, r9
    xor r10, r14                
    mov r11, r15
    add r11, 0x9E3779B9         
    
    mov rcx, 4
.feistel_round:
    shl r10, 4
    add r10, r14
    xor r10, r11
    
    ; Utilisation temporaire de rax à la place de rbx pour ne pas casser le compteur !
    mov rax, r11
    shr rax, 5
    add rax, r15
    xor r10, rax                
    
    mov rdi, r10
    not rdi
    add r11, rdi                
    ror r11, 3
    
    dec rcx
    jnz .feistel_round          

    ; Accumulation Checksum
    xor r15, r10
    add r15, r11

    mov [r12 + rbx*8], r15

    inc rbx                     ; Incrémente notre registre protégé !
    cmp rbx, r13
    jl .block_loop              

    mov rax, r15

    add rsp, 8                 
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret


_print_crypto_progress:
    push rbp
    mov rbp, rsp
    mov rdx, rsi                
    mov rsi, rdi                
    lea rdi, [rel fmt_progress]
    xor eax, eax
    call _printf
    pop rbp
    ret

_payload_size: dq $ - _payload