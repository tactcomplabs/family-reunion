/*
 * Copyright (C) 2026 Tactical Computing Laboratories, LLC
 * All Rights Reserved
 * contact@tactcomplabs.com
 *
 * See LICENSE.txt in the top level directory for licensing details
 *
 * chiplet_boot.c: Rev RV64 side of the dual chiplet-boot handshake.  Built
 * once per Rev chiplet (REV_ID 0 or 1); Rev i's program is linked into
 * [i * REV_SPAN, (i + 1) * REV_SPAN), which its private memory chiplet
 * serves.  Rev runs entirely out of that memory chiplet (enableMemH, no L1),
 * so every load and store below crosses the die-to-die network.  The OCA SMC
 * reaches the mailbox through its AoU window (see
 * ../fw/smu-dual-boot/mailbox.h).
 *
 * Pass the argument "standalone" to run without the OCA die (bring-up).
 *
 * Returns from main (never rev_exit: that calls host exit() and would end
 * the whole SST process, including the OCA harness and the other Rev).
 */
#include <stdint.h>
#include "syscalls.h"
#include "mailbox.h"

#ifndef REV_ID
#error "build with -DREV_ID=<0|1>"
#endif

#define STR2(x) #x
#define STR(x)  STR2(x)
#define PFX     "[rev" STR(REV_ID) "] "

/* Own section, placed by the linker at REV_ID * REV_SPAN + REV_MBOX_LOCAL
 * (rev/Makefile); chiplets.py locates it by symbol name. */
volatile uint32_t oca_mbox[MBOX_WORDS]
    __attribute__((section(".oca_mbox"), aligned(64))) = { 0 };

#define POLL_DELAY 256      /* register-only spin between mailbox polls */

static void say(const char *s)
{
    unsigned n = 0;
    while (s[n])
        n++;
    rev_write(STDOUT_FILENO, s, n);
}

/* One write per line so the two Revs' console output does not interleave */
static void say_hex(const char *msg, uint32_t v)
{
    static const char pfx[] = PFX;
    char buf[80];
    unsigned n = 0;
    for (unsigned i = 0; pfx[i]; i++)
        buf[n++] = pfx[i];
    while (*msg && n < sizeof(buf) - 11)
        buf[n++] = *msg++;
    buf[n++] = '0';
    buf[n++] = 'x';
    for (int i = 0; i < 8; i++) {
        unsigned d = (v >> (28 - 4 * i)) & 0xF;
        buf[n++] = d < 10 ? '0' + d : 'a' + d - 10;
    }
    buf[n++] = '\n';
    rev_write(STDOUT_FILENO, buf, n);
}

int main(int argc, char **argv)
{
    /* "standalone" argument: no OCA die, use this Rev's default boot argument */
    const int standalone = argc > 1 && argv[1][0] == 's';

    say(PFX "chiplet-boot: up, signalling REV_READY\n");
    oca_mbox[MBOX_READY] = REV_READY;
    if (standalone) {
        say(PFX "standalone: not waiting for OCA\n");
        oca_mbox[MBOX_ARG] = BOOT_ARG_N(REV_ID);
        oca_mbox[MBOX_GO]  = OCA_GO;
    }

    uint64_t polls = 0;
    while (oca_mbox[MBOX_GO] != OCA_GO) {
        for (unsigned i = 0; i < POLL_DELAY; i++)
            __asm__ volatile("nop");
        polls++;
    }
    const uint32_t n = oca_mbox[MBOX_ARG];
    say_hex("OCA_GO received, polls=", (uint32_t)polls);
    say_hex("boot argument N=", n);

    const uint32_t result = mbox_expected(n);
    oca_mbox[MBOX_RESULT] = result;
    __asm__ volatile("fence w,w" ::: "memory");
    oca_mbox[MBOX_DONE] = REV_DONE;

    say_hex("result=", result);
    say(PFX "chiplet-boot: done\n");
    return 0;
}
