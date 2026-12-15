#
# Copyright (C) 2026 Tactical Computing Laboratories, LLC
# All Rights Reserved
# contact@tactcomplabs.com
#
# See LICENSE.txt in the top level directory for licensing details
#
# Builds smu_chiplet_boot_smc / smu_chiplet_boot_sep with the tt-oca-harness-model firmware
# infrastructure.  Requires OCAH_SRC and a RISC-V toolchain (RISCV_PREFIX).
#

OCAH_SRC ?= $(error set OCAH_SRC to the tt-oca-harness-model source tree)

.PHONY: all smc sep clean

all: smc sep

smc:
	$(MAKE) -f smc.mk OCAH_SRC=$(OCAH_SRC)

sep:
	$(MAKE) -f sep.mk OCAH_SRC=$(OCAH_SRC)

clean:
	$(MAKE) -f smc.mk OCAH_SRC=$(OCAH_SRC) clean
	$(MAKE) -f sep.mk OCAH_SRC=$(OCAH_SRC) clean
