#include <linkage.h>
#include <riscv64.h>

	.global _start
_start:
	li t1, 0x1 << 22
	csrs mxstatus, t1
	li t1, 0x30013
	csrs mcor, t1
	mv t0, sp
	li sp, 0x33000
	addi sp, sp, -16
	sd t0, 0(sp)
	sd ra, 8(sp)
	call sd_main
	ld ra, 8(sp)
	ld t0, 0(sp)
	mv sp, t0
	ret
