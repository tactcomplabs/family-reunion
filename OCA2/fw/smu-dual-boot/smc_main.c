/*
 * Copyright (C) 2026 Tactical Computing Laboratories, LLC
 * All Rights Reserved
 * contact@tactcomplabs.com
 *
 * See LICENSE.txt in the top level directory for licensing details
 *
 * smu-dual-boot (SMC side): the OCA management chiplet boots two Rev RV64
 * compute chiplets, each of whose memory lives on its own memory chiplet.
 *
 *   1. Activate the local AoU (the SST-provided remote die auto-acks).
 *   2. Poll both Rev mailboxes until each reports REV_READY.
 *   3. Write each Rev its own boot argument, then OCA_GO.
 *   4. Poll until both Revs report REV_DONE and check both results.
 *
 * All mailbox accesses leave the harness through the AoU and travel
 * oca.StdMemEndpoint -> MemNIC -> Mordred -> the Rev's memory chiplet.
 */
#include "smc_common.h"
#include "mailbox.h"
extern int printf(const char *fmt, ...);

#define AOU_INIT                0x08u
#define AOU_INIT_ACTIVATE_START (1u << 0)
#define AOU_INIT_STATE_ENABLED  (1u << 2)

#define SPIN_LIMIT              2000000u
#define MBOX(r, i)              (*(volatile uint32_t *)(uintptr_t)(OCA_MBOX_BASE(r) + 4u * (i)))

/* Polls word idx of every Rev's mailbox until all equal want */
static int wait_all(unsigned int idx, uint32_t want, const char *what)
{
    unsigned int seen = 0;
    uint32_t spins = 0;
    while (seen != (1u << NUM_REVS) - 1u) {
        for (unsigned int r = 0; r < NUM_REVS; r++) {
            if ((seen & (1u << r)) == 0 && MBOX(r, idx) == want) {
                seen |= 1u << r;
                printf("rev%u: %s seen after %u polls\n", r, what, spins);
            }
        }
        if (++spins > SPIN_LIMIT) {
            for (unsigned int r = 0; r < NUM_REVS; r++)
                if ((seen & (1u << r)) == 0)
                    printf("FAIL: timeout waiting for rev%u %s (mbox[%u]=0x%08x)\n",
                           r, what, idx, MBOX(r, idx));
            return 1;
        }
    }
    return 0;
}

int main(void)
{
    printf("\n=== SMU dual-chiplet-boot test (SMC side) ===\n");

    REG_WRITE(SMC_AOU_BASE + AOU_INIT, AOU_INIT_ACTIVATE_START);
    const uint32_t init = REG_READ(SMC_AOU_BASE + AOU_INIT);
    if ((init & AOU_INIT_STATE_ENABLED) == 0) {
        printf("FAIL: AOU not ENABLED after activate (INIT=0x%x)\n", init);
        return 1;
    }
    printf("AOU ENABLED\n");

    if (wait_all(MBOX_READY, REV_READY, "REV_READY"))
        return 1;

    for (unsigned int r = 0; r < NUM_REVS; r++) {
        MBOX(r, MBOX_ARG) = BOOT_ARG_N(r);
        MBOX(r, MBOX_GO)  = OCA_GO;
        printf("rev%u: boot descriptor sent: N=%u\n", r, BOOT_ARG_N(r));
    }

    if (wait_all(MBOX_DONE, REV_DONE, "REV_DONE"))
        return 1;

    int fail = 0;
    for (unsigned int r = 0; r < NUM_REVS; r++) {
        const uint32_t got  = MBOX(r, MBOX_RESULT);
        const uint32_t want = mbox_expected(BOOT_ARG_N(r));
        if (got != want) {
            printf("FAIL: rev%u result 0x%08x want 0x%08x\n", r, got, want);
            fail = 1;
        } else {
            printf("rev%u: result 0x%08x (%u) verified\n", r, got, got);
        }
    }
    if (fail)
        return 1;

    printf("PASS: SMU dual-chiplet-boot test (SMC side)\n");
    return 0;
}
