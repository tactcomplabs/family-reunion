/*
 * Copyright (C) 2026 Tactical Computing Laboratories, LLC
 * All Rights Reserved
 * contact@tactcomplabs.com
 *
 * See LICENSE.txt in the top level directory for licensing details
 *
 * smu-nvdla-boot (SMC side): the OCA management chiplet boots the Rev RV64
 * host chiplet, which then drives the NVDLA accelerator chiplet over the
 * die-to-die network and reports back.
 *
 *   1. Activate the local AoU (the SST-provided remote die auto-acks).
 *   2. Poll Rev0's mailbox until it reports REV_READY.
 *   3. Write the boot argument N, then OCA_GO.
 *   4. Poll until Rev0 reports REV_DONE, then check its result and the
 *      NVDLA register test it ran.
 *
 * All mailbox accesses leave the harness through the AoU and travel
 * oca.StdMemEndpoint -> MemNIC -> Mordred -> Rev0's memory chiplet (MEM0).
 */
#include "smc_common.h"
#include "mailbox.h"
extern int printf(const char *fmt, ...);

#define AOU_INIT                0x08u
#define AOU_INIT_ACTIVATE_START (1u << 0)
#define AOU_INIT_STATE_ENABLED  (1u << 2)

#define SPIN_LIMIT              2000000u
#define MBOX(i)                 (*(volatile uint32_t *)(uintptr_t)(OCA_MBOX_BASE0 + 4u * (i)))

/* Polls mailbox word idx until it equals want */
static int wait_for(unsigned int idx, uint32_t want, const char *what)
{
    for (uint32_t spins = 0; spins <= SPIN_LIMIT; spins++) {
        if (MBOX(idx) == want) {
            printf("rev0: %s seen after %u polls\n", what, spins);
            return 0;
        }
    }
    printf("FAIL: timeout waiting for rev0 %s (mbox[%u]=0x%08x)\n", what, idx, MBOX(idx));
    return 1;
}

int main(void)
{
    printf("\n=== SMU NVDLA chiplet test (SMC side) ===\n");

    REG_WRITE(SMC_AOU_BASE + AOU_INIT, AOU_INIT_ACTIVATE_START);
    const uint32_t init = REG_READ(SMC_AOU_BASE + AOU_INIT);
    if ((init & AOU_INIT_STATE_ENABLED) == 0) {
        printf("FAIL: AOU not ENABLED after activate (INIT=0x%x)\n", init);
        return 1;
    }
    printf("AOU ENABLED\n");

    if (wait_for(MBOX_READY, REV_READY, "REV_READY"))
        return 1;

    MBOX(MBOX_ARG) = BOOT_ARG_N;
    MBOX(MBOX_GO)  = OCA_GO;
    printf("rev0: boot descriptor sent: N=%u\n", BOOT_ARG_N);

    if (wait_for(MBOX_DONE, REV_DONE, "REV_DONE"))
        return 1;

    int fail = 0;
    const uint32_t got  = MBOX(MBOX_RESULT);
    const uint32_t want = mbox_expected(BOOT_ARG_N);
    if (got != want) {
        printf("FAIL: rev0 result 0x%08x want 0x%08x\n", got, want);
        fail = 1;
    } else {
        printf("rev0: result 0x%08x (%u) verified\n", got, got);
    }

    const uint32_t hwver  = MBOX(MBOX_NVDLA_HWVER);
    const uint32_t status = MBOX(MBOX_NVDLA_STATUS);
    if (hwver != NVDLA_HW_VERSION_VAL) {
        printf("FAIL: NVDLA HW_VERSION 0x%08x want 0x%08x\n", hwver, NVDLA_HW_VERSION_VAL);
        fail = 1;
    }
    if (status != NVDLA_ST_ALL) {
        printf("FAIL: NVDLA register test status 0x%x want 0x%x\n", status, NVDLA_ST_ALL);
        fail = 1;
    }
    if (!fail)
        printf("nvdla: HW_VERSION 0x%08x, register test status 0x%x verified\n", hwver, status);
    if (fail)
        return 1;

    printf("PASS: SMU NVDLA chiplet test (SMC side)\n");
    return 0;
}
