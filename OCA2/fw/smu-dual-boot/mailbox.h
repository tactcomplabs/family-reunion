/*
 * Copyright (C) 2026 Tactical Computing Laboratories, LLC
 * All Rights Reserved
 * contact@tactcomplabs.com
 *
 * See LICENSE.txt in the top level directory for licensing details
 *
 * mailbox.h: OCA <-> Rev boot mailboxes shared by the SMC firmware and the
 * two Rev programs.
 *
 * Each Rev chiplet owns a private memory chiplet; Rev i's memory occupies
 * [i * REV_SPAN, (i + 1) * REV_SPAN) of the global address space (Rev 1's
 * program is linked at REV_SPAN).  Each Rev program places its mailbox, the
 * ELF symbol "oca_mbox" (section .oca_mbox, 64B aligned, 32-bit words), at
 * i * REV_SPAN + REV_MBOX_LOCAL.
 *
 * On the OCA side the mailboxes are reached through the AoU window:
 * chiplets.py sets the StdMemEndpoint addr_offset so that OCA_MBOX_BASE(0)
 * lands on Rev 0's mailbox; Rev 1's mailbox then sits REV_SPAN higher.
 */
#ifndef DUAL_BOOT_MAILBOX_H
#define DUAL_BOOT_MAILBOX_H

#define NUM_REVS        2
#define REV_SPAN        0x1000000ULL    /* bytes of memory per Rev chiplet   */
#define REV_MBOX_LOCAL  0x100000ULL     /* mailbox offset inside a Rev span  */

/* harness (AoU) address of word 0 of Rev i's mailbox */
#define OCA_MBOX_BASE0  0xA0001000ULL
#define OCA_MBOX_BASE(i) (OCA_MBOX_BASE0 + (unsigned long long)(i) * REV_SPAN)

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

/* boot argument per Rev; distinct so a crossed mailbox is caught */
#define BOOT_ARG_N0     64u
#define BOOT_ARG_N1     100u
#define BOOT_ARG_N(i)   ((i) == 0 ? BOOT_ARG_N0 : BOOT_ARG_N1)

static inline unsigned int mbox_expected(unsigned int n)
{
    unsigned int s = 0;
    for (unsigned int i = 0; i < n; i++)
        s += i * i;
    return s;
}

#endif
