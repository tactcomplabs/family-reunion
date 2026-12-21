/*
 * Copyright (C) 2026 Tactical Computing Laboratories, LLC
 * All Rights Reserved
 * contact@tactcomplabs.com
 *
 * See LICENSE.txt in the top level directory for licensing details
 *
 * mailbox.h: OCA <-> Rev boot mailbox and the global address map shared by
 * the SMC firmware, the Rev host program and chiplets.py.
 *
 * Global address map (memHierarchy address routing over the Mordred mesh):
 *
 *   [0,                REV_SPAN)          MEM0: Rev0 program, mailbox, stack
 *   [MEM1_BUF_BASE,    + REV_SPAN)        MEM1: the NVDLA die's memory; Rev0
 *                                         uses it as a shared buffer
 *   [NVDLA_CSB_BASE,   + NVDLA_CSB_SIZE)  NVDLA CSB register window
 *                                         (nvdlabridge.NvdlaCsbBridge)
 *
 * The Rev program places its mailbox, the ELF symbol "oca_mbox" (section
 * .oca_mbox, 64B aligned, 32-bit words), at REV_MBOX_LOCAL.  The OCA SMC
 * reaches it through its AoU window: chiplets.py sets the StdMemEndpoint
 * addr_offset so that OCA_MBOX_BASE0 lands on it.
 */
#ifndef NVDLA_BOOT_MAILBOX_H
#define NVDLA_BOOT_MAILBOX_H

#define REV_SPAN        0x1000000ULL    /* bytes of memory per memory chiplet */
#define REV_MBOX_LOCAL  0x100000ULL     /* mailbox offset in Rev0's memory    */
#define MEM1_BUF_BASE   0x1000000ULL    /* MEM1 (NVDLA die memory)            */
#define NVDLA_CSB_BASE  0x2000000ULL    /* NVDLA CSB register window          */
#define NVDLA_CSB_SIZE  0x40000ULL      /* 64Ki 32-bit CSB registers          */

/* harness (AoU) address of word 0 of Rev0's mailbox */
#define OCA_MBOX_BASE0  0xA0001000ULL

/* word indices (32-bit) */
#define MBOX_READY        0   /* Rev -> OCA: REV_READY once main() runs        */
#define MBOX_ARG          1   /* OCA -> Rev: boot argument N                   */
#define MBOX_GO           2   /* OCA -> Rev: OCA_GO, written after MBOX_ARG    */
#define MBOX_RESULT       3   /* Rev -> OCA: sum(i*i, i < N), via MEM1         */
#define MBOX_DONE         4   /* Rev -> OCA: REV_DONE, written last            */
#define MBOX_NVDLA_HWVER  5   /* Rev -> OCA: NVDLA GLB HW_VERSION as read      */
#define MBOX_NVDLA_STATUS 6   /* Rev -> OCA: NVDLA_ST_* bits that passed       */
#define MBOX_WORDS        16

#define REV_READY       0x52455644u     /* "REVD" */
#define OCA_GO          0x0CA0B007u
#define REV_DONE        0x0000D0DEu

#define BOOT_ARG_N      64u

/* NVDLA nv_small GLB registers (CSB byte offsets) */
#define NVDLA_GLB_HW_VERSION   0x1000u
#define NVDLA_GLB_INTR_MASK    0x1004u
#define NVDLA_HW_VERSION_VAL   0x00303031u
#define NVDLA_INTR_MASK_PAT0   0x002A0015u  /* writable bits [21:16], [5:0] */
#define NVDLA_INTR_MASK_PAT1   0x0015002Au

/* MBOX_NVDLA_STATUS bits */
#define NVDLA_ST_HWVER  (1u << 0)   /* HW_VERSION == NVDLA_HW_VERSION_VAL */
#define NVDLA_ST_MASK0  (1u << 1)   /* INTR_MASK reads 0 after reset      */
#define NVDLA_ST_PAT0   (1u << 2)   /* INTR_MASK readback of PAT0         */
#define NVDLA_ST_PAT1   (1u << 3)   /* INTR_MASK readback of PAT1         */
#define NVDLA_ST_ALL    0xFu

static inline unsigned int mbox_expected(unsigned int n)
{
    unsigned int s = 0;
    for (unsigned int i = 0; i < n; i++)
        s += i * i;
    return s;
}

#endif
