#
# Copyright (C) 2026 Tactical Computing Laboratories, LLC
# All Rights Reserved
# contact@tactcomplabs.com
#
# See LICENSE.txt in the top level directory for licensing details
#
# Builds the Rev side of the dual chiplet-boot test: one program per Rev
# chiplet.  Rev i's program is linked at i * REV_SPAN with its mailbox
# (section .oca_mbox) at i * REV_SPAN + REV_MBOX_LOCAL; these must match
# ../fw/smu-dual-boot/mailbox.h.  Requires RISCV (or RVCC) and a Rev source
# tree for common/syscalls/syscalls.h (REV_SRC).
#

RISCV   ?= $(error set RISCV to the RISC-V toolchain prefix)
RVCC    ?= $(RISCV)/bin/riscv64-unknown-elf-gcc
REV_SRC ?= $(abspath ../../../../SST-DEV/GHRev-devel)
# Freestanding (-nostdlib): Rev starts at main and syscalls.h is header-only.
# The C extension needs a Rev with the DecodeCSInst c.sw/c.fsw fix; with an
# older Rev, build with ARCH=rv64imafd and run with --rev-machine=RV64G.
ARCH    ?= rv64imafdc
ABI     ?= lp64d

FW      = ../fw/smu-dual-boot
EXAMPLE = chiplet_boot
CFLAGS  = -march=$(ARCH) -mabi=$(ABI) -O1 -static -nostdlib -nostartfiles \
          -ffreestanding -fno-builtin -Wl,-e,main \
          -I$(REV_SRC)/common/syscalls -I$(FW)

# per-Rev link bases (REV_SPAN = 0x1000000, REV_MBOX_LOCAL = 0x100000)
BASE_0  = 0x0000000
MBOX_0  = 0x0100000
BASE_1  = 0x1000000
MBOX_1  = 0x1100000

.PHONY: all clean

all: $(EXAMPLE)_r0.exe $(EXAMPLE)_r1.exe

$(EXAMPLE)_r%.exe: $(EXAMPLE).c $(FW)/mailbox.h
	$(RVCC) $(CFLAGS) -DREV_ID=$* -Wl,-Ttext-segment=$(BASE_$*) \
	    -Wl,--section-start=.oca_mbox=$(MBOX_$*) -o $@ $<

clean:
	rm -f $(EXAMPLE)_r*.exe
