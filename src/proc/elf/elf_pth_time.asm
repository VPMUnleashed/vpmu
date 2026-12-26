; license:BSD-3-Clause

; VPMU's ELF host - pth_time for libpthsem.so.20 (elf_pthsem.cpp). It is called with the System V convention and
; returns a pth_time_t, a struct timeval of two longs, in rax:rdx: pth_time(sec, usec) = { sec, usec }.

.code

elf_pth_time PROC
	mov rax, rdi
	mov rdx, rsi
	ret
elf_pth_time ENDP

END
