/*
 * Copyright 2005-2019, the legacy project authors. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _ARCH_DEFS_H
#define _ARCH_DEFS_H


typedef struct x86_fp_register {
	uint8		value[10];
	uint8		reserved[6];
} x86_fp_register;


typedef struct x86_xmm_register {
	uint8		value[16];
} x86_xmm_register;


typedef struct x86_extended_registers {
	uint16				control;
	uint16				status;
	uint8				tag;
	uint8				reserved1;
	uint16				opcode;
	uint32				instruction_pointer;
	uint16				cs;
	uint16				reserved2;
	uint32				data_pointer;
	uint16				ds;
	uint16				reserved3;
	uint32				mxcsr;
	uint32				mxcsr_mask;
	union {
		x86_fp_register	fp_registers[8];	// st0-st7
		x86_fp_register	mmx_registers[8];	// mm0-mm7
	};
	x86_xmm_register	xmm_registers[8];	// xmm0-xmm7
	uint8				reserved4[224];		// 288 - 512
} x86_extended_registers;


struct x86_debug_cpu_state {
	x86_extended_registers	extended_registers;

	uint32	gs;
	uint32	fs;
	uint32	es;
	uint32	ds;
	uint32	edi;
	uint32	esi;
	uint32	ebp;
	uint32	esp;
	uint32	ebx;
	uint32	edx;
	uint32	ecx;
	uint32	eax;
	uint32	vector;
	uint32	error_code;
	uint32	eip;
	uint32	cs;
	uint32	eflags;
	uint32	user_esp;
	uint32	user_ss;
} __attribute__((aligned(16)));


typedef struct x86_64_fp_register {
	uint8		value[10];
	uint8		reserved[6];
} x86_64_fp_register;


typedef struct x86_64_xmm_register {
	uint8		value[16];
} x86_64_xmm_register;


typedef struct x86_64_extended_registers {
	uint16					control;
	uint16					status;
	uint8					tag;
	uint8					reserved1;
	uint16					opcode;
	uint64					instruction_pointer;
	uint64					data_pointer;
	uint32					mxcsr;
	uint32					mxcsr_mask;
	union {
		x86_64_fp_register	fp_registers[8];	// st0-st7
		x86_64_fp_register	mmx_registers[8];	// mm0-mm7
	};
	x86_64_xmm_register		xmm_registers[16];	// xmm0-xmm15
	uint8					reserved2[96];		// 416 - 512
} x86_64_extended_registers;


struct x86_64_debug_cpu_state {
	x86_64_extended_registers	extended_registers;

	uint64	gs;
	uint64	fs;
	uint64	es;
	uint64	ds;
	uint64	r15;
	uint64	r14;
	uint64	r13;
	uint64	r12;
	uint64	r11;
	uint64	r10;
	uint64	r9;
	uint64	r8;
	uint64	rbp;
	uint64	rsi;
	uint64	rdi;
	uint64	rdx;
	uint64	rcx;
	uint64	rbx;
	uint64	rax;
	uint64	vector;
	uint64	error_code;
	uint64	rip;
	uint64	cs;
	uint64	rflags;
	uint64	rsp;
	uint64	ss;
} __attribute__((aligned(16)));


struct arm_debug_cpu_state {
	ulong r0;
	ulong r1;
	ulong r2;
	ulong r3;
	ulong r4;
	ulong r5;
	ulong r6;
	ulong r7;
	ulong r8;
	ulong r9;
	ulong r10;
	ulong r11;
	ulong r12;
	ulong r13;      /* stack pointer */
	ulong r14;      /* link register */
	ulong r15;      /* program counter */
	ulong cpsr;
	uint32	dummy;
} __attribute__((aligned(8)));


struct arm64_debug_cpu_state {
	unsigned long x[30];
	unsigned long lr;
	unsigned long sp;
	unsigned long elr;
	unsigned int  spsr;
} __attribute__((aligned(16)));


struct riscv64_debug_cpu_state {
	uint32	dummy;
} __attribute__((aligned(8)));


#endif	// _ARCH_DEFS_H
