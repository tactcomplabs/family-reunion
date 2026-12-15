# SEP (RV32) half of smu-chiplet-boot; see Makefile
SEP_COMMON = $(OCAH_SRC)/sw/sep-vp-tests/common
SRCS   = $(SEP_COMMON)/start.S sep_main.c $(SEP_COMMON)/printf.c
OBJS   = $(SRCS:.c=.o)
OBJS  := $(OBJS:.S=.o)
TARGET = smu_chiplet_boot_sep
LDFLAGS += -T $(SEP_COMMON)/link.ld

include $(OCAH_SRC)/sw/sep-vp-tests/Makefile.common
