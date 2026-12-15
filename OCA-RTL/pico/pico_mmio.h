/*
 * Copyright (C) 2026 Tactical Computing Laboratories, LLC
 * All Rights Reserved
 * contact@tactcomplabs.com
 *
 * See LICENSE.txt in the top level directory for licensing details
 *
 * pico_mmio.h: picobridge's local MMIO page (PicoMemBridge mmio_base).
 * These accesses are answered by the bridge on the compute die and never
 * reach the network.
 */
#ifndef PICO_MMIO_H
#define PICO_MMIO_H

#define PICO_MMIO_BASE      0x10000000
#define PICO_MMIO_PUTCHAR   (PICO_MMIO_BASE + 0x0)  /* W: low byte to console */
#define PICO_MMIO_EXIT      (PICO_MMIO_BASE + 0x4)  /* W: exit(code)          */
#define PICO_MMIO_SYSINFO   (PICO_MMIO_BASE + 0x8)  /* R: bit 0 = standalone  */

#define SYSINFO_STANDALONE  0x1u

#endif
