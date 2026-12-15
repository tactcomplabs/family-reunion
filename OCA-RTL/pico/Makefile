#
# Copyright (C) 2026 Tactical Computing Laboratories, LLC
# All Rights Reserved
# contact@tactcomplabs.com
#
# See LICENSE.txt in the top level directory for licensing details
#
# Builds the picorv32 side of the chiplet-boot test.  The VerilatorSST
# PicoRV model uses picorv32's default parameters: RV32I only (no M, no C),
# reset vector 0.  Multiplies go through libgcc (__mulsi3).
#

RISCV   ?= $(error set RISCV to the RISC-V toolchain prefix)
RVCC    ?= $(RISCV)/bin/riscv64-unknown-elf-gcc
RVDUMP  ?= $(RISCV)/bin/riscv64-unknown-elf-objdump
ARCH    ?= rv32i
ABI     ?= ilp32

EXAMPLE = chiplet_boot
CFLAGS  = -march=$(ARCH) -mabi=$(ABI) -O1 -static -nostdlib -nostartfiles \
          -ffreestanding -fno-builtin -I. -I../fw/smu-chiplet-boot
LDFLAGS = -T link.ld -Wl,--no-relax -Wl,--no-warn-rwx-segments
SRCS    = start.S $(EXAMPLE).c
DEPS    = link.ld pico_mmio.h ../fw/smu-chiplet-boot/mailbox.h

.PHONY: all dump clean

all: $(EXAMPLE).elf

$(EXAMPLE).elf: $(SRCS) $(DEPS)
	$(RVCC) $(CFLAGS) $(LDFLAGS) -o $@ $(SRCS) -lgcc

dump: $(EXAMPLE).elf
	$(RVDUMP) -d $< | less

clean:
	rm -f $(EXAMPLE).elf
