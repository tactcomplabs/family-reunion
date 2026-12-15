/*
 * Copyright (C) 2026 Tactical Computing Laboratories, LLC
 * All Rights Reserved
 * contact@tactcomplabs.com
 *
 * See LICENSE.txt in the top level directory for licensing details
 *
 * chiplet_boot.c: picorv32 (RV32I RTL) side of the chiplet-boot handshake.
 * A port of ../../OCA/rev/chiplet_boot.c.  picorv32 has no caches, and the
 * bridge sends every fetch, load and store to the memory chiplet, so all of
 * this program's memory traffic crosses the die-to-die network.  The OCA SMC
 * reaches the same mailbox through its AoU window (see
 * ../fw/smu-chiplet-boot/mailbox.h).
 *
 * Console output and the standalone flag go through picobridge's local MMIO
 * page (pico_mmio.h).  main's return value is the bridge's exit code.
 */
#include <stdint.h>
#include "mailbox.h"
#include "pico_mmio.h"

#define MMIO(a) (*(volatile uint32_t *)(uintptr_t)(a))

/* Own 64B line in .data so the ELF loader writes it; chiplets.py locates it
 * by symbol name. */
volatile uint32_t oca_mbox[MBOX_WORDS]
    __attribute__((section(".data.oca_mbox"), aligned(64))) = { 0 };

#define POLL_DELAY 16       /* register-only spin between mailbox polls */

static void say(const char *s)
{
    while (*s)
        MMIO(PICO_MMIO_PUTCHAR) = (uint8_t)*s++;
}

static void say_hex(const char *pfx, uint32_t v)
{
    say(pfx);
    say("0x");
    for (int i = 0; i < 8; i++) {
        unsigned d = (v >> (28 - 4 * i)) & 0xF;
        MMIO(PICO_MMIO_PUTCHAR) = d < 10 ? '0' + d : 'a' + d - 10;
    }
    say("\n");
}

int main(void)
{
    /* standalone: no OCA die, use the default boot argument */
    const int standalone = MMIO(PICO_MMIO_SYSINFO) & SYSINFO_STANDALONE;

    say("chiplet-boot: up, signalling REV_READY\n");
    oca_mbox[MBOX_READY] = REV_READY;
    if (standalone) {
        say("standalone: not waiting for OCA\n");
        oca_mbox[MBOX_ARG] = BOOT_ARG_N;
        oca_mbox[MBOX_GO]  = OCA_GO;
    }

    uint32_t polls = 0;
    while (oca_mbox[MBOX_GO] != OCA_GO) {
        for (unsigned i = 0; i < POLL_DELAY; i++)
            __asm__ volatile("nop");
        polls++;
    }
    const uint32_t n = oca_mbox[MBOX_ARG];
    say_hex("OCA_GO received, polls=", polls);
    say_hex("boot argument N=", n);

    const uint32_t result = mbox_expected(n);
    oca_mbox[MBOX_RESULT] = result;
    __asm__ volatile("fence w,w" ::: "memory");
    oca_mbox[MBOX_DONE] = REV_DONE;

    say_hex("result=", result);
    say("chiplet-boot: done\n");
    return 0;
}
