[BITS 64]

global _payload
global _payload_size

section .rodata
	message: db "....WOODY....", 0x0a, 0

section .text

align 16
_payload:
	mov rax, 0x2000004  ; syscall: write (macOS)
	mov rdi, 1          ; file descriptor: stdout
	lea rsi, [rel message]  ; RIP-relative addressing for macOS
	mov rdx, 14         ; message length
	syscall             ; call kernel

	ret

_payload_size:		dq _payload_end - _payload
_payload_end: