#
# Copyright (C) 2026 Tactical Computing Laboratories, LLC
# All Rights Reserved
# contact@tactcomplabs.com
#
# See LICENSE.txt in the top level directory for licensing details
#
# Builds the Rev0 host program of the OCA-NVDLA model.  It is linked at 0
# (MEM0) with its mailbox (section .oca_mbox) at REV_MBOX_LOCAL; these must
# match ../fw/smu-nvdla-boot/mailbox.h.  Requires RISCV (or RVCC) and a Rev
# source tree for common/syscalls/syscalls.h (REV_SRC).
#

RISCV   ?= $(error set RISCV to the RISC-V toolchain prefix)
RVCC    ?= $(RISCV)/bin/riscv64-unknown-elf-gcc
REV_SRC ?= $(abspath ../../../../SST-DEV/GHRev-devel)
# Freestanding (-nostdlib): Rev starts at main and syscalls.h is header-only.
# The C extension needs a Rev with the DecodeCSInst c.sw/c.fsw fix; with an
# older Rev, build with ARCH=rv64imafd and run with --rev-machine=RV64G.
ARCH    ?= rv64imafdc
ABI     ?= lp64d

FW      = ../fw/smu-nvdla-boot
EXAMPLE = chiplet_nvdla
CFLAGS  = -march=$(ARCH) -mabi=$(ABI) -O1 -static -nostdlib -nostartfiles \
          -ffreestanding -fno-builtin -Wl,-e,main \
          -I$(REV_SRC)/common/syscalls -I$(FW)

# link base and mailbox (REV_MBOX_LOCAL = 0x100000)
BASE    = 0x0000000
MBOX    = 0x0100000

.PHONY: all clean

all: $(EXAMPLE).exe

$(EXAMPLE).exe: $(EXAMPLE).c $(FW)/mailbox.h
	$(RVCC) $(CFLAGS) -Wl,-Ttext-segment=$(BASE) \
	    -Wl,--section-start=.oca_mbox=$(MBOX) -o $@ $<

clean:
	rm -f $(EXAMPLE).exe
