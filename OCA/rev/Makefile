#
# Copyright (C) 2026 Tactical Computing Laboratories, LLC
# All Rights Reserved
# contact@tactcomplabs.com
#
# See LICENSE.txt in the top level directory for licensing details
#
# Builds the Rev side of the chiplet-boot test.  Requires RISCV (or RVCC) and
# a Rev source tree for common/syscalls/syscalls.h (REV_SRC).
#

RISCV   ?= $(error set RISCV to the RISC-V toolchain prefix)
RVCC    ?= $(RISCV)/bin/riscv64-unknown-elf-gcc
REV_SRC ?= $(abspath ../../../../SST-DEV/GHRev-devel)
# Freestanding (-nostdlib): Rev starts at main and syscalls.h is header-only.
# The C extension needs a Rev with the DecodeCSInst c.sw/c.fsw fix; with an
# older Rev, build with ARCH=rv64imafd and run with --rev-machine=RV64G.
ARCH    ?= rv64imafdc
ABI     ?= lp64d

EXAMPLE = chiplet_boot
CFLAGS  = -march=$(ARCH) -mabi=$(ABI) -O1 -static -nostdlib -nostartfiles \
          -ffreestanding -fno-builtin -Wl,-e,main \
          -I$(REV_SRC)/common/syscalls -I../fw/smu-chiplet-boot

.PHONY: all clean

all: $(EXAMPLE).exe

$(EXAMPLE).exe: $(EXAMPLE).c ../fw/smu-chiplet-boot/mailbox.h
	$(RVCC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(EXAMPLE).exe
