/*
 * Copyright (C) 2026 Tactical Computing Laboratories, LLC
 * All Rights Reserved
 * contact@tactcomplabs.com
 *
 * See LICENSE.txt in the top level directory for licensing details
 *
 * start.S: picorv32 reset entry (PROGADDR_RESET = 0).  The ELF is preloaded
 * into the memory chiplet (.data and .bss included) by picobridge, so no
 * copy/clear loop is needed.  main's return value goes to the bridge's MMIO
 * exit register.
 */
#include "pico_mmio.h"

    .section .text.start, "ax"
    .globl _start
_start:
    la      sp, __stack_top
    call    main
    li      t0, PICO_MMIO_EXIT
    sw      a0, 0(t0)
1:  j       1b
