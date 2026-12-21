# Family Reunion
![dune](imgs/family-reunion.jpeg)


## Introduction

Family Reunion is a collection of chiplet simulation experiments for the DoE MEERCAT/DeCoDe effort.  The goal 
with this repository is to provide a set of reproducible test harnesses that can be utilized to generate 
larger, more comprehensive experiments for the DeCoDe effort (see Acknowledgements below).  These tests 
may not necessarily execute anything inherently useful, but they can be used as a guide to construct 
application-specific experiments with mixtures of different SST simulation component artifacts developed 
in or near the DeCoDE/MEERCAT effort.

## Required Packages

There are several packages required for these full chiplet simulations to run.  We summarize these as follows:
* SST 16.1.0 - (Core and Elements) - https://sst-simulator.org/
* Rev - (devel branch) https://github.com/tactcomplabs/rev
* Modred - https://github.com/tactcomplabs/mordred
* Prydwen - https://github.com/tactcomplabs/prydwen
* SST-OCA - https://github.com/tactcomplabs/sst-oca
* Verilator-SST - https://github.com/tactcomplabs/verilator-sst (OCA-RTL and OCA-NVDLA; OCA-NVDLA needs `-DENABLE_NVDLA_TEST=ON`)

## Test Layout

### OCA

[`OCA/`](OCA): three chiplets on a Mordred mesh. A Rev RV64GC compute die runs out of a memHierarchy memory die,
and an OCA SMC/SEP management die boots it through a shared mailbox.

![OCA](imgs/OCA.png)

### OCA2

[`OCA2/`](OCA2): five chiplets. Two Rev compute dies and two memory dies are booted by one OCA SMC/SEP die.

![OCA](imgs/OCA2.png)

### OCA-RTL

[`OCA-RTL/`](OCA-RTL): the OCA model with the Rev compute die replaced by the picorv32 RTL, run cycle by cycle
under VerilatorSST. A small bridge component (`picobridge.PicoMemBridge`) maps picorv32's native memory bus onto
SST StandardMem, so every fetch, load and store crosses the die-to-die network.

![OCA](imgs/OCA-RTL.png)

### OCA-NVDLA

[`OCA-NVDLA/`](OCA-NVDLA): the OCA2 model with the second Rev compute die replaced by the NVDLA `nv_small` RTL,
run cycle by cycle under VerilatorSST. A bridge component (`nvdlabridge.NvdlaCsbBridge`) exposes NVDLA's CSB
register bus as a memory-mapped target on the network. OCA boots the Rev host, which probes and programs the
NVDLA over the die-to-die network and uses MEM1, the NVDLA die's memory, as a shared buffer.

![OCA](imgs/OCA-NVDLA.png)


## Acknowledgements

This work was supported by the U.S. Department of Energy, Office of Science, Advanced Scientific Computing Research program under project 84245 — Democratization of Co-design for Energy-Efficient Heterogeneous Computing (DeCoDe) at Pacific Northwest National Laboratory (PNNL). PNNL is a multi-program national laboratory operated for the U.S. Department of Energy (DOE) by Battelle Memorial Institute under Contract No. DE-AC05-76RL01830.
