/*
 * Copyright (C) 2026 Tactical Computing Laboratories, LLC
 * All Rights Reserved
 * contact@tactcomplabs.com
 *
 * See LICENSE.txt in the top level directory for licensing details
 *
 * link.ld: picorv32 program image in the memory chiplet.  Code starts at 0
 * (PROGADDR_RESET); the stack grows down from 1 MiB.
 */
OUTPUT_ARCH(riscv)
ENTRY(_start)

MEMORY { RAM (rwx) : ORIGIN = 0x00000000, LENGTH = 1M }

SECTIONS
{
    .text : {
        KEEP(*(.text.start))
        *(.text .text.*)
    } > RAM
    .rodata : { *(.rodata .rodata.* .srodata .srodata.*) } > RAM
    .data : ALIGN(64) {
        KEEP(*(.data.oca_mbox))
        *(.data .data.* .sdata .sdata.*)
    } > RAM
    .bss : { *(.sbss .sbss.* .bss .bss.* COMMON) } > RAM
    __stack_top = ORIGIN(RAM) + LENGTH(RAM);
    /DISCARD/ : { *(.comment) *(.riscv.attributes) *(.note*) *(.eh_frame*) }
}
