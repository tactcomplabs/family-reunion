#
# Copyright (C) 2026 Tactical Computing Laboratories, LLC
# All Rights Reserved
# contact@tactcomplabs.com
#
# See LICENSE.txt in the top level directory for licensing details
#
# Builds the picobridge SST element (libpicobridge.so).  Only the
# VerilatorSST API header is needed: VerilatorSSTBase is resolved at load
# time from the installed verilatorsstPicoRVDirect library.
#
#   make              build libpicobridge.so
#   make install      build and register with SST (sst-register)
#

VERILATOR_SST_SRC ?= $(abspath ../../../verilator-sst)
VERILATOR_ROOT    ?= $(shell verilator --getenv VERILATOR_ROOT)

CXX      := $(shell sst-config --CXX)
CXXFLAGS := $(shell sst-config --ELEMENT_CXXFLAGS) -O2 -Wall \
            -I$(VERILATOR_SST_SRC)/verilator-sst-element \
            -I$(VERILATOR_ROOT)/include -I$(VERILATOR_ROOT)/include/vltstd
LDFLAGS  := $(shell sst-config --ELEMENT_LDFLAGS)

LIB = libpicobridge.so
SRC = PicoMemBridge.cc
HDR = PicoMemBridge.h

.PHONY: all install clean

all: $(LIB)

$(LIB): $(SRC) $(HDR)
	$(CXX) $(CXXFLAGS) -o $@ $(SRC) $(LDFLAGS)

install: $(LIB)
	sst-register picobridge picobridge_LIBDIR=$(CURDIR)

clean:
	rm -f $(LIB)
