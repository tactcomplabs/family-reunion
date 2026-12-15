/*
 * Copyright (C) 2026 Tactical Computing Laboratories, LLC
 * All Rights Reserved
 * contact@tactcomplabs.com
 *
 * See LICENSE.txt in the top level directory for licensing details
 *
 * smu-chiplet-boot (SMC side): the OCA management chiplet boots a Rev RV64
 * compute chiplet whose memory lives on a third (memory) chiplet.
 *
 *   1. Activate the local AoU (the SST-provided remote die auto-acks).
 *   2. Poll the Rev mailbox until Rev reports REV_READY.
 *   3. Write the boot argument, then OCA_GO.
 *   4. Poll until Rev reports REV_DONE and check its result.
 *
 * All mailbox accesses leave the harness through the AoU and travel
 * oca.StdMemEndpoint -> MemNIC -> Mordred -> memory chiplet.
 */
#include "smc_common.h"
#include "mailbox.h"
extern int printf(const char *fmt, ...);

#define AOU_INIT                0x08u
#define AOU_INIT_ACTIVATE_START (1u << 0)
#define AOU_INIT_STATE_ENABLED  (1u << 2)

#define SPIN_LIMIT              2000000u
#define MBOX(i)                 (*(volatile uint32_t *)(uintptr_t)(OCA_MBOX_BASE + 4u * (i)))

static int wait_word(unsigned int idx, uint32_t want, const char *what)
{
    uint32_t spins = 0;
    while (MBOX(idx) != want) {
        if (++spins > SPIN_LIMIT) {
            printf("FAIL: timeout waiting for %s (mbox[%u]=0x%08x)\n", what, idx, MBOX(idx));
            return 1;
        }
    }
    printf("%s seen after %u polls\n", what, spins);
    return 0;
}

int main(void)
{
    printf("\n=== SMU chiplet-boot test (SMC side) ===\n");

    REG_WRITE(SMC_AOU_BASE + AOU_INIT, AOU_INIT_ACTIVATE_START);
    const uint32_t init = REG_READ(SMC_AOU_BASE + AOU_INIT);
    if ((init & AOU_INIT_STATE_ENABLED) == 0) {
        printf("FAIL: AOU not ENABLED after activate (INIT=0x%x)\n", init);
        return 1;
    }
    printf("AOU ENABLED\n");

    if (wait_word(MBOX_READY, REV_READY, "REV_READY"))
        return 1;

    MBOX(MBOX_ARG) = BOOT_ARG_N;
    MBOX(MBOX_GO)  = OCA_GO;
    printf("boot descriptor sent: N=%u\n", BOOT_ARG_N);

    if (wait_word(MBOX_DONE, REV_DONE, "REV_DONE"))
        return 1;

    const uint32_t got  = MBOX(MBOX_RESULT);
    const uint32_t want = mbox_expected(BOOT_ARG_N);
    if (got != want) {
        printf("FAIL: Rev result 0x%08x want 0x%08x\n", got, want);
        return 1;
    }
    printf("Rev result 0x%08x (%u) verified\n", got, got);
    printf("PASS: SMU chiplet-boot test (SMC side)\n");
    return 0;
}
