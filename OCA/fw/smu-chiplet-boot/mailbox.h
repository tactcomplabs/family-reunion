/*
 * Copyright (C) 2026 Tactical Computing Laboratories, LLC
 * All Rights Reserved
 * contact@tactcomplabs.com
 *
 * See LICENSE.txt in the top level directory for licensing details
 *
 * mailbox.h: OCA <-> Rev boot mailbox shared by the SMC firmware and the Rev
 * program.  The mailbox is the Rev ELF symbol "oca_mbox" (64B aligned, 32-bit
 * words).  On the OCA side it is reached through the AoU window at
 * OCA_MBOX_BASE; chiplets.py sets the StdMemEndpoint addr_offset so that
 * OCA_MBOX_BASE lands on &oca_mbox in the memory chiplet.
 */
#ifndef CHIPLET_BOOT_MAILBOX_H
#define CHIPLET_BOOT_MAILBOX_H

#define OCA_MBOX_BASE   0xA0001000ULL   /* harness (AoU) address of word 0 */

/* word indices (32-bit) */
#define MBOX_READY      0   /* Rev -> OCA: REV_READY once main() runs        */
#define MBOX_ARG        1   /* OCA -> Rev: boot argument N                   */
#define MBOX_GO         2   /* OCA -> Rev: OCA_GO, written after MBOX_ARG    */
#define MBOX_RESULT     3   /* Rev -> OCA: sum(i*i, i < N)                   */
#define MBOX_DONE       4   /* Rev -> OCA: REV_DONE, written after RESULT    */
#define MBOX_WORDS      16

#define REV_READY       0x52455644u     /* "REVD" */
#define OCA_GO          0x0CA0B007u
#define REV_DONE        0x0000D0DEu
#define BOOT_ARG_N      64u

static inline unsigned int mbox_expected(unsigned int n)
{
    unsigned int s = 0;
    for (unsigned int i = 0; i < n; i++)
        s += i * i;
    return s;
}

#endif
