/*
 * Copyright (C) 2026 Tactical Computing Laboratories, LLC
 * All Rights Reserved
 * contact@tactcomplabs.com
 *
 * See LICENSE.txt in the top level directory for licensing details
 *
 * chiplet_boot.c: Rev RV64 side of the chiplet-boot handshake.  Rev runs
 * entirely out of the memory chiplet (enableMemH, no L1), so every load and
 * store below crosses the die-to-die network.  The OCA SMC reaches the same
 * mailbox through its AoU window (see ../fw/smu-chiplet-boot/mailbox.h).
 *
 * Pass the argument "standalone" to run without the OCA die (bring-up).
 *
 * Returns from main (never rev_exit: that calls host exit() and would end
 * the whole SST process, including the OCA harness).
 */
#include <stdint.h>
#include "syscalls.h"
#include "mailbox.h"

/* Own 64B line in .data so the ELF loader writes it; chiplets.py locates it
 * by symbol name. */
volatile uint32_t oca_mbox[MBOX_WORDS]
    __attribute__((section(".data.oca_mbox"), aligned(64))) = { 0 };

#define POLL_DELAY 256      /* register-only spin between mailbox polls */

static void say(const char *s)
{
    unsigned n = 0;
    while (s[n])
        n++;
    rev_write(STDOUT_FILENO, s, n);
}

static void say_hex(const char *pfx, uint32_t v)
{
    char buf[11];
    buf[0] = '0';
    buf[1] = 'x';
    for (int i = 0; i < 8; i++) {
        unsigned d = (v >> (28 - 4 * i)) & 0xF;
        buf[2 + i] = d < 10 ? '0' + d : 'a' + d - 10;
    }
    buf[10] = '\n';
    say(pfx);
    rev_write(STDOUT_FILENO, buf, sizeof(buf));
}

int main(int argc, char **argv)
{
    /* "standalone" argument: no OCA die, use the default boot argument */
    const int standalone = argc > 1 && argv[1][0] == 's';

    say("[rev] chiplet-boot: up, signalling REV_READY\n");
    oca_mbox[MBOX_READY] = REV_READY;
    if (standalone) {
        say("[rev] standalone: not waiting for OCA\n");
        oca_mbox[MBOX_ARG] = BOOT_ARG_N;
        oca_mbox[MBOX_GO]  = OCA_GO;
    }

    uint64_t polls = 0;
    while (oca_mbox[MBOX_GO] != OCA_GO) {
        for (unsigned i = 0; i < POLL_DELAY; i++)
            __asm__ volatile("nop");
        polls++;
    }
    const uint32_t n = oca_mbox[MBOX_ARG];
    say_hex("[rev] OCA_GO received, polls=", (uint32_t)polls);
    say_hex("[rev] boot argument N=", n);

    const uint32_t result = mbox_expected(n);
    oca_mbox[MBOX_RESULT] = result;
    __asm__ volatile("fence w,w" ::: "memory");
    oca_mbox[MBOX_DONE] = REV_DONE;

    say_hex("[rev] result=", result);
    say("[rev] chiplet-boot: done\n");
    return 0;
}
