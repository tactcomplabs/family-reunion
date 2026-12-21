/*
 * Copyright (C) 2026 Tactical Computing Laboratories, LLC
 * All Rights Reserved
 * contact@tactcomplabs.com
 *
 * See LICENSE.txt in the top level directory for licensing details
 *
 * chiplet_nvdla.c: Rev RV64 host program for the OCA-NVDLA model.  Rev0 is
 * booted by the OCA SMC (../fw/smu-nvdla-boot/mailbox.h), then acts as the
 * host CPU of the NVDLA accelerator chiplet:
 *
 *   - computes sum(i*i, i < N) through a buffer on MEM1, the NVDLA die's
 *     memory chiplet;
 *   - probes the NVDLA over its CSB register window: reads the GLB hardware
 *     version, and writes and reads back the GLB interrupt mask;
 *   - reports the result and the NVDLA status through the mailbox.
 *
 * Rev runs entirely out of MEM0 (enableMemH, no L1), so every load and
 * store below crosses the die-to-die network.
 *
 * Pass the argument "standalone" to run without the OCA die (bring-up).
 *
 * Returns from main (never rev_exit: that calls host exit() and would end
 * the whole SST process, including the OCA harness).
 */
#include <stdint.h>
#include "syscalls.h"
#include "mailbox.h"

#define PFX     "[rev0] "

/* Own section, placed by the linker at REV_MBOX_LOCAL (rev/Makefile);
 * chiplets.py locates it by symbol name. */
volatile uint32_t oca_mbox[MBOX_WORDS]
    __attribute__((section(".oca_mbox"), aligned(64))) = { 0 };

#define POLL_DELAY 256      /* register-only spin between mailbox polls */

#define MEM1_BUF  ((volatile uint32_t *)(uintptr_t)MEM1_BUF_BASE)
#define CSB(off)  (*(volatile uint32_t *)(uintptr_t)(NVDLA_CSB_BASE + (off)))

static void say(const char *s)
{
    unsigned n = 0;
    while (s[n])
        n++;
    rev_write(STDOUT_FILENO, s, n);
}

/* One write per line so console output does not interleave */
static void say_hex(const char *msg, uint32_t v)
{
    static const char pfx[] = PFX;
    char buf[96];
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

/* Writes pat to the NVDLA interrupt mask and reads it back */
static int mask_roundtrip(uint32_t pat)
{
    CSB(NVDLA_GLB_INTR_MASK) = pat;
    __asm__ volatile("fence rw,rw" ::: "memory");
    const uint32_t got = CSB(NVDLA_GLB_INTR_MASK);
    say_hex("nvdla INTR_MASK readback=", got);
    return got == pat;
}

int main(int argc, char **argv)
{
    /* "standalone" argument: no OCA die, use the default boot argument */
    const int standalone = argc > 1 && argv[1][0] == 's';

    say(PFX "chiplet-nvdla: up, signalling REV_READY\n");
    oca_mbox[MBOX_READY] = REV_READY;
    if (standalone) {
        say(PFX "standalone: not waiting for OCA\n");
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
    say_hex("OCA_GO received, polls=", (uint32_t)polls);
    say_hex("boot argument N=", n);

    /* sum of squares through a buffer on MEM1 */
    for (uint32_t i = 0; i < n; i++)
        MEM1_BUF[i] = i * i;
    __asm__ volatile("fence rw,rw" ::: "memory");
    uint32_t result = 0;
    for (uint32_t i = 0; i < n; i++)
        result += MEM1_BUF[i];
    say_hex("result (via MEM1)=", result);

    /* NVDLA register test over the CSB window */
    uint32_t status = 0;
    const uint32_t hwver = CSB(NVDLA_GLB_HW_VERSION);
    say_hex("nvdla HW_VERSION=", hwver);
    if (hwver == NVDLA_HW_VERSION_VAL)
        status |= NVDLA_ST_HWVER;
    const uint32_t mask = CSB(NVDLA_GLB_INTR_MASK);
    say_hex("nvdla INTR_MASK after reset=", mask);
    if (mask == 0)
        status |= NVDLA_ST_MASK0;
    if (mask_roundtrip(NVDLA_INTR_MASK_PAT0))
        status |= NVDLA_ST_PAT0;
    if (mask_roundtrip(NVDLA_INTR_MASK_PAT1))
        status |= NVDLA_ST_PAT1;
    say_hex("nvdla register test status=", status);

    oca_mbox[MBOX_RESULT]       = result;
    oca_mbox[MBOX_NVDLA_HWVER]  = hwver;
    oca_mbox[MBOX_NVDLA_STATUS] = status;
    __asm__ volatile("fence w,w" ::: "memory");
    oca_mbox[MBOX_DONE] = REV_DONE;

    say(status == NVDLA_ST_ALL && result == mbox_expected(n)
            ? PFX "chiplet-nvdla: done (PASS)\n"
            : PFX "chiplet-nvdla: done (FAIL)\n");
    return 0;
}
