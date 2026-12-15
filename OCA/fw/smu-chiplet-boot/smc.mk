# SMC (RV64) half of smu-chiplet-boot; see Makefile
SMC_COMMON = $(OCAH_SRC)/sw/smc-vp-tests/common
SRCS   = $(SMC_COMMON)/start.S smc_main.c $(SMC_COMMON)/printf.c
OBJS   = $(SRCS:.c=.o)
OBJS  := $(OBJS:.S=.o)
TARGET = smu_chiplet_boot_smc
LDFLAGS += -T $(SMC_COMMON)/link.ld

include $(OCAH_SRC)/sw/smc-vp-tests/Makefile.common
