; license:BSD-3-Clause
;
; VPMU's ELF host - the crossings from our code (Windows x64) into the program's (System V AMD64), and the
; System V functions that cannot be thunks (setjmp and longjmp keep the caller's own registers).

.code

; uint64_t elf_call(const void *fn, const uint64_t *args, uint64_t nargs, const double *fargs, uint64_t nfargs)
; args has at least 6 entries (the first 6 go in rdi, rsi, rdx, rcx, r8, r9; the rest on the stack), fargs 8 (in
; xmm0-7). The program's code may change rsi, rdi and xmm6-15, which ours keeps: they are saved here.
elf_call PROC FRAME
	push rbp
	.pushreg rbp
	mov rbp, rsp
	.setframe rbp, 0
	push rbx
	.pushreg rbx
	push rsi
	.pushreg rsi
	push rdi
	.pushreg rdi
	push r12
	.pushreg r12
	push r13
	.pushreg r13
	push r14
	.pushreg r14
	push r15
	.pushreg r15
	sub rsp, 168
	.allocstack 168
	movdqa [rsp], xmm6
	.savexmm128 xmm6, 0
	movdqa [rsp+16], xmm7
	.savexmm128 xmm7, 16
	movdqa [rsp+32], xmm8
	.savexmm128 xmm8, 32
	movdqa [rsp+48], xmm9
	.savexmm128 xmm9, 48
	movdqa [rsp+64], xmm10
	.savexmm128 xmm10, 64
	movdqa [rsp+80], xmm11
	.savexmm128 xmm11, 80
	movdqa [rsp+96], xmm12
	.savexmm128 xmm12, 96
	movdqa [rsp+112], xmm13
	.savexmm128 xmm13, 112
	movdqa [rsp+128], xmm14
	.savexmm128 xmm14, 128
	movdqa [rsp+144], xmm15
	.savexmm128 xmm15, 144
	.endprolog

	mov r10, rcx            ; fn
	mov r11, rdx            ; args
	mov r12, r8             ; nargs
	mov r13, r9             ; fargs
	mov r14, [rbp+48]       ; nfargs (the 5th argument, above the 32-byte home area)

	mov rax, r12
	sub rax, 6
	jle no_stack
	test rax, 1
	jz even_count
	sub rsp, 8              ; an odd number of stack arguments: keep rsp 16-aligned at the call
even_count:
	lea rbx, [r12-1]
push_loop:
	push qword ptr [r11+rbx*8]
	dec rbx
	cmp rbx, 6
	jge push_loop
no_stack:
	test r13, r13
	jz no_floats
	movsd xmm0, qword ptr [r13]
	movsd xmm1, qword ptr [r13+8]
	movsd xmm2, qword ptr [r13+16]
	movsd xmm3, qword ptr [r13+24]
	movsd xmm4, qword ptr [r13+32]
	movsd xmm5, qword ptr [r13+40]
	movsd xmm6, qword ptr [r13+48]
	movsd xmm7, qword ptr [r13+56]
no_floats:
	mov rdi, [r11]
	mov rsi, [r11+8]
	mov rdx, [r11+16]
	mov rcx, [r11+24]
	mov r8, [r11+32]
	mov r9, [r11+40]
	mov rax, r14            ; al: how many vector registers a variadic callee gets
	cld
	call r10

	lea rsp, [rbp-56-168]
	movdqa xmm6, [rsp]
	movdqa xmm7, [rsp+16]
	movdqa xmm8, [rsp+32]
	movdqa xmm9, [rsp+48]
	movdqa xmm10, [rsp+64]
	movdqa xmm11, [rsp+80]
	movdqa xmm12, [rsp+96]
	movdqa xmm13, [rsp+112]
	movdqa xmm14, [rsp+128]
	movdqa xmm15, [rsp+144]
	add rsp, 168
	pop r15
	pop r14
	pop r13
	pop r12
	pop rdi
	pop rsi
	pop rbx
	pop rbp
	ret
elf_call ENDP

; void elf_enter(const void *entry, void *sp): the program's entry point on the stack Linux would give it
; (argc, argv..., 0, envp..., 0, auxv); rdx = 0 (no function for the dynamic linker's exit). Does not return.
elf_enter PROC
	mov rsp, rdx
	xor ebp, ebp
	xor edx, edx
	cld
	jmp rcx
elf_enter ENDP

; System V: int __sigsetjmp(jmp_buf env, int savemask), _setjmp, setjmp. glibc's layout: rbx, rbp, r12-r15,
; rsp, rip, then __mask_was_saved.
elf_setjmp PROC
	mov [rdi], rbx
	mov [rdi+8], rbp
	mov [rdi+16], r12
	mov [rdi+24], r13
	mov [rdi+32], r14
	mov [rdi+40], r15
	lea rdx, [rsp+8]
	mov [rdi+48], rdx
	mov rdx, [rsp]
	mov [rdi+56], rdx
	mov dword ptr [rdi+64], 0
	xor eax, eax
	ret
elf_setjmp ENDP

; System V: void longjmp(jmp_buf env, int val), _longjmp, siglongjmp, __longjmp_chk.
elf_longjmp PROC
	mov eax, esi
	test eax, eax
	jnz have_value
	mov eax, 1
have_value:
	mov rbx, [rdi]
	mov rbp, [rdi+8]
	mov r12, [rdi+16]
	mov r13, [rdi+24]
	mov r14, [rdi+32]
	mov r15, [rdi+40]
	mov rsp, [rdi+48]
	jmp qword ptr [rdi+56]
elf_longjmp ENDP

; void elf_fpu_init(void): x87 as Linux sets it, 64-bit precision (Windows sets 53)
elf_fpu_init PROC
	sub rsp, 8
	mov word ptr [rsp], 037Fh
	fldcw word ptr [rsp]
	add rsp, 8
	ret
elf_fpu_init ENDP

; System V: _Unwind_RaiseException, _Unwind_Resume, _Unwind_Resume_or_Rethrow (exception). The caller's registers, by
; their DWARF numbers (those a call keeps; the rest 0), to elf_unwind_enter(regs, exception, how): it comes back only when
; the exception cannot go anywhere, and the caller then gets its answer.
EXTERN elf_unwind_enter:PROC
elf_unwind_raise PROC
	xor r8d, r8d
	jmp elf_unwind_common
elf_unwind_raise ENDP
elf_unwind_resume PROC
	mov r8d, 1
	jmp elf_unwind_common
elf_unwind_resume ENDP
elf_unwind_rethrow PROC
	mov r8d, 2
	jmp elf_unwind_common
elf_unwind_rethrow ENDP
elf_unwind_common PROC
	lea rdx, [rsp+8]        ; the caller's rsp after its call
	mov rcx, [rsp]
	mov r9, rsp
	sub rsp, 200
	and rsp, -16
	mov [rsp+184], r9
	xor eax, eax
	mov [rsp+32], rax       ; rax, rdx, rcx
	mov [rsp+40], rax
	mov [rsp+48], rax
	mov [rsp+56], rbx
	mov [rsp+64], rax       ; rsi, rdi
	mov [rsp+72], rax
	mov [rsp+80], rbp
	mov [rsp+88], rdx
	mov [rsp+96], rax       ; r8 to r11
	mov [rsp+104], rax
	mov [rsp+112], rax
	mov [rsp+120], rax
	mov [rsp+128], r12
	mov [rsp+136], r13
	mov [rsp+144], r14
	mov [rsp+152], r15
	mov [rsp+160], rcx
	lea rcx, [rsp+32]
	mov rdx, rdi
	call elf_unwind_enter
	mov rsp, [rsp+184]
	ret
elf_unwind_common ENDP

; void elf_unwind_install(const uint64_t *regs): on with the program at regs' rip, with its registers
elf_unwind_install PROC
	mov rax, [rcx]
	mov rdx, [rcx+8]
	mov rbx, [rcx+24]
	mov rbp, [rcx+48]
	mov r12, [rcx+96]
	mov r13, [rcx+104]
	mov r14, [rcx+112]
	mov r15, [rcx+120]
	mov r9, [rcx+128]
	mov rsp, [rcx+56]
	cld
	jmp r9
elf_unwind_install ENDP

END
