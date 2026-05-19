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
extern _printf, _malloc, _free

section .data
	cx_val    dq -0.7
	cy_val    dq 0.27015
	scale     dq 0.004
	val_500   dq 500.0

section .rodata
	fmt_init  db "[INIT] Allocating 1MB for fractal image...", 0x0a, 0
	fmt_row   db "[LOG] Processing row: %d / 1000", 0x0a, 0
	fmt_done  db "[FINISH] Julia set computed. Memory freed.", 0x0a, 0

section .text

align 16
_payload:
	push rbp
	mov rbp, rsp
	sub rsp, 64         ; Variables locales et alignement

	call _register_locallity_usage

	; --- LOG INIT ---
	lea rdi, [rel fmt_init]
	xor eax, eax
	call _printf

	; Allocation 1000x1000 pixels
	mov rdi, 1000000
	call _malloc
	mov r12, rax        ; r12 = image buffer

	xor r13, r13        ; Y counter
	jmp .loop_y_check

.loop_y_start:
	; --- LOG ROW (tous les 100 rangs pour pas trop spammer) ---
	mov rax, r13
	xor rdx, rdx
	mov rcx, 100
	div rcx
	test rdx, rdx
	jnz .skip_log

	mov rdi, r13
	call _print_progress

.skip_log:
	xor r14, r14        ; X counter
	jmp .loop_x_check

.pixel_entry:
	; Calcul initial zx, zy
	cvtsi2sd xmm0, r14
	subsd xmm0, [rel val_500]
	mulsd xmm0, [rel scale]
	movsd [rbp-8], xmm0 ; zx

	cvtsi2sd xmm1, r13
	subsd xmm1, [rel val_500]
	mulsd xmm1, [rel scale]
	movsd [rbp-16], xmm1 ; zy

	mov r15, 0          ; Iterations
	jmp .julia_test

.math_step:
	; Spécialité Spaghetti : on utilise le FPU pour le cœur du calcul
	fld qword [rbp-8]
	fld st0
	fmulp               ; zx^2
	
	fld qword [rbp-16]
	fld st0
	fmulp               ; zy^2
	
	; On garde zy^2 sur st0, zx^2 sur st1
	fsubr st1, st0      ; st1 = zx^2 - zy^2
	
	; Calcul zy = 2*zx*zy + cy
	fld qword [rbp-8]
	fmul qword [rbp-16]
	fadd st0, st0
	fadd qword [rel cy_val]
	fstp qword [rbp-16] ; nouveau zy
	
	; nouveau zx = xtemp + cx
	fld st1
	fadd qword [rel cx_val]
	fstp qword [rbp-8]
	
	; Nettoyage pile FPU (st0 = zy^2 qu'on a gardé)
	; On l'utilise pour le test d'échappement (zx^2 + zy^2 > 4)
	fld qword [rbp-8]
	fmul st0, st0       ; st0 = zx^2
	faddp               ; st0 = zx^2 + zy^2
	
	fld1
	fld1
	faddp
	fadd st0, st0       ; st0 = 4.0
	
	fcomip st0, st1     ; Compare 4.0 avec le rayon
	fstp st0            ; Vide la pile
	
	ja .escaped         ; Si 4.0 > rayon, on continue
	jmp .pixel_done     ; Sinon, on a fini l'itération

.julia_test:
	inc r15
	cmp r15, 64
	jl .math_step
	jmp .pixel_done

.escaped:
	; On continue la boucle julia
	jmp .julia_test

.pixel_done:
	; Écriture dans le buffer
	mov rax, r13
	imul rax, 1000
	add rax, r14
	mov [r12 + rax], r15b

	inc r14
.loop_x_check:
	cmp r14, 1000
	jl .pixel_entry

	inc r13
.loop_y_check:
	cmp r13, 1000
	jl .loop_y_start

	; --- FINISH ---
	lea rdi, [rel fmt_done]
	xor eax, eax
	call _printf

	mov rdi, r12
	call _free

	add rsp, 64
	pop rbp
	ret

_print_progress:
	push rbp
	mov rbp, rsp

	mov rsi, rdi
	lea rdi, [rel fmt_row]
	xor eax, eax
	call _printf
	pop rbp
	ret

; --- Début du Basic Block ---

_register_locallity_usage:
	push rbp
	mov rbp, rsp
	push rbx
	push r12
	push r13
	push r14
	push r15
	sub rsp, 40

	mov rax, 0x1337
	mov rbx, 0x42
	lea r9, [rax+rbx]    
	mul r9              
	mov r10b, 0xAA      
	xor r10d, edx       
	add r10, r9         
	mov rax, r10

	add rsp, 40
	pop r15
	pop r14
	pop r13
	pop r12
	pop rbx
	pop rbp
	ret

; --- Fin du Basic Block ---

_payload_size: dq $ - _payload