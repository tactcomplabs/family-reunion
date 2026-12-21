# OCA-NVDLA: a five-die SST model with an NVDLA accelerator die

This directory holds the [`../OCA2`](../OCA2) model with the second Rev compute die
replaced by the **NVDLA `nv_small` RTL**, simulated cycle by cycle with
[VerilatorSST](https://github.com/tactcomplabs/verilator-sst). The result is a
CPU-plus-accelerator chiplet system: the OCA management die boots the Rev host,
and the Rev then drives the NVDLA over the die-to-die network.

| Die | Element | Role |
|---|---|---|
| REV0 | `revcpu.RevCPU`: 1 RV64GC core, `enableMemH`, no L1 | host CPU. Its program, mailbox and stack live on MEM0. |
| NVDLA | `nvdlabridge.NvdlaCsbBridge` hosting `verilatorsstNVDLADirect.VerilatorSSTNVDLADirect` | accelerator die. Its CSB register bus is a memory-mapped target on the network. |
| MEM0, MEM1 | `memHierarchy.MemController`: `simpleMem`, 16 MiB each, `malloc` backing | memory dies. MEM0 is REV0's memory; MEM1 is the NVDLA die's memory, which REV0 uses as a shared buffer. |
| OCA | `oca.OCAHarness`: SMC + SEP, with `oca.StdMemEndpoint` | management die. It boots REV0 over the AoU link. |

```
          x=0                        x=1                        x=2
 y=1   MEM0 die                   (no die)                   MEM1 die
       MemController              pass-through router        MemController
        MemNIC (group 2)                                      MemNIC (group 2)
         mordredNIC                                            mordredNIC
            |                                                     |
         rtr_0_1 ========== D2D ==== rtr_1_1 ==== D2D ========== rtr_2_1
            ||                          ||                        ||
           D2D                         D2D                       D2D
            ||                          ||                        ||
         rtr_0_0 ========== D2D ==== rtr_1_0 ==== D2D ========== rtr_2_0
            |                           |                         |
 y=0   REV0 die                   OCA die                    NVDLA die
       RevCPU                     OCAHarness (SMC/SEP)       NvdlaCsbBridge
        RevBasicMemCtrl            StdMemEndpoint             model: NV_nvdla (Verilator)
         standardInterface          standardInterface         standardInterface (MMIO target)
          MemNIC (group 1)           MemNIC (group 1)           MemNIC (group 2)
           mordredNIC                 mordredNIC                 mordredNIC
```

- **Mesh:** each die is one Mordred router plus its endpoint, in a 3x2 `mordred.MeshTopology`.
  Router `rtr_1_1` (id 4) has no endpoint. Routing goes in X first, then Y, so REV0's
  NVDLA and MEM1 traffic crosses the OCA die's router.
- **D2D links:** with `--phys=<preset>`, the router-to-router ports go through
  `mordred.rtrPortControlPC` and a Prydwen physical channel (`oca_common.PHYS_PRESETS`).
  Local NIC links stay native.

## Address map

| Global range | Target |
|---|---|
| `0x0000000 - 0x0ffffff` | MEM0: REV0's program (linked at 0), `oca_mbox` at `0x100000`, and stack (Rev `memSize` = 16 MiB) |
| `0x1000000 - 0x1ffffff` | MEM1: shared buffer |
| `0x2000000 - 0x203ffff` | NVDLA CSB window: 64Ki 32-bit registers. CSB word address = `(addr - 0x2000000) >> 2` |

- With `enableMemH`, Rev sends every address to the network without checking
  it against `memSize`. REV0 therefore reaches MEM1 and the CSB window while its
  stack stays at the top of MEM0.
- The OCA SMC reaches the mailbox through its AoU window at `0xA0001000`.
  `chiplets.py` reads `oca_mbox` with `nm` and sets `StdMemEndpoint.addr_offset` to match.
- The map is defined in `fw/smu-nvdla-boot/mailbox.h`, `rev/Makefile` and
  `chiplets.py`. `chiplets.py` checks at startup that `mailbox.h` agrees with it.

## The bridge: `nvdlabridge.NvdlaCsbBridge`

The installed NVDLA model is built from `verilator-sst/test/nvdla/NVDLA.sv`.
That wrapper has a single clock and reset, and exposes only the CSB register
bus and `dla_intr`; NVDLA's AXI memory port is tied idle. The bridge owns the model
in its `model` slot through the VerilatorSST **Direct** API. Its `memory` slot holds a
`standardInterface` registered with `setMemoryMappedAddressRegion`, so the
NVDLA die is a target (MemNIC group 2) that any requester on the network can address.

| StandardMem | CSB |
|---|---|
| `Read(addr, 4)` | read; answered with `ReadResp` when `nvdla2csb_valid` rises, carrying `nvdla2csb_data` |
| non-posted `Write(addr, 4)` | write with `csb2nvdla_nposted=1`; answered with `WriteResp` on `nvdla2csb_wr_complete` |
| posted `Write(addr, 4)` | write with `csb2nvdla_nposted=0`; no response |

- Only 4-byte, aligned accesses are accepted, because CSB has no byte strobes.
- Requests are queued and issued one at a time, when `csb2nvdla_ready=1`.
- **Valid pulse:** the bridge drives `csb2nvdla_valid=1` and queues `valid=0` three Verilator
  ticks ahead, so exactly one rising edge sees the request. This is the same scheme as
  `OCA-RTL/picobridge` (see the header comment in `nvdlabridge/NvdlaCsbBridge.cc`).
- **Reset:** `rstn` starts high, is asserted at cycle 16 and released at cycle 48.
  NVDLA's asynchronous resets need that negedge. Requests that arrive during reset wait in the queue.
- **Watchdog:** a CSB response that takes longer than `max_wait` cycles (default 10000) is fatal.
- **Not primary:** the bridge is a passive device and never holds the simulation open.

Statistics: `csb_reads`, `csb_writes`, `csb_latency` (cycles from issue to response,
18 for every access in this test), `queue_wait`, `intr_edges`.

## Boot handshake and test

The mailbox layout (32-bit words) is in `fw/smu-nvdla-boot/mailbox.h`.

1. REV0 writes `REV_READY`.
2. The SMC activates the AoU and polls until it sees `REV_READY`.
3. The SMC writes the boot argument `N=64`, then `OCA_GO`.
4. REV0 stores `i*i` for `i < N` into MEM1, reads the values back and sums them.
5. REV0 tests the NVDLA registers over the CSB window. It:
   1. reads GLB `HW_VERSION` (byte offset `0x1000`), expecting `0x00303031`;
   2. reads GLB `INTR_MASK` (`0x1004`), expecting 0 after reset;
   3. writes `0x002A0015`, then `0x0015002A`, to `INTR_MASK` and reads each back.
6. REV0 writes the sum, the HW version and a status bitmask (`NVDLA_ST_*`), then `REV_DONE`.
7. The SMC checks all three and prints `PASS: SMU NVDLA chiplet test (SMC side)`.
   The SEP is idle and prints its own PASS.

## Prerequisites

- SST 16.1.0, with the `revcpu`, `oca`, `mordred` and `prydwen` element libraries registered.
- VerilatorSST built with `-DENABLE_NVDLA_TEST=ON` and installed, so that
  `verilatorsstNVDLADirect` is registered. Check with `sst-info verilatorsstNVDLADirect`.
- The sst-oca dependency tree: `source ../../../SST-DEV/oca-deps/oca-env.sh` sets
  `OCAH_SRC` and puts the RISC-V toolchain on `PATH`.
- `RISCV` set to the RISC-V toolchain prefix. `nm` and `gcc` are taken from there.
- `sst-oca/tests/oca_common.py` must be at `../../../SST-DEV/sst-oca/tests`, or at
  the path given by `SST_OCA_TESTS`.

## Build

```sh
source ../../../SST-DEV/oca-deps/oca-env.sh
make -C fw/smu-nvdla-boot OCAH_SRC=$OCAH_SRC     # smu_nvdla_boot_smc / _sep
make -C rev                                       # rev/chiplet_nvdla.exe
make -C nvdlabridge install                       # libnvdlabridge.so + sst-register
```

`nvdlabridge/Makefile` looks for the VerilatorSST sources at `../../../verilator-sst`.
Override this with `VERILATOR_SST_SRC=<path>`. It needs only `verilatorSSTAPI.h`,
because the model library is resolved at load time.

The Rev program is built for `rv64imafdc`, as in `../OCA2`. With a Rev that lacks
the `DecodeCSInst` fix, build with `make -C rev ARCH=rv64imafd` and run with
`-- --rev-machine=RV64G`.

## Run

Run from a scratch directory, because the harness writes `och_sep_ss_*.log`
and stats CSVs into the current directory:

```sh
mkdir -p run && cd run
sst ../chiplets.py                          # one rank
mpirun -np 5 sst ../chiplets.py             # one die per rank (rtr_1_1 shares OCA's rank)
sst ../chiplets.py -- --phys=ucie           # D2D over UCIe (also ucie_f2, ucie_narrow, ucie_x2, generic)
sst ../chiplets.py -- --no-oca              # REV0 + MEMs + NVDLA; REV0 runs "standalone"
sst ../chiplets.py -- --nvdla-clock=500MHz  # NVDLA model and bridge clock, default 1GHz
sst ../chiplets.py -- --nvdla-verbose=1     # CSB transaction trace (2: + reset detail)
sst ../chiplets.py -- --vpi                 # VerilatorSST VPI port access instead of direct
sst ../chiplets.py -- --rev-verbose=5       # Rev verbosity; 5 = instruction tracer
sst ../chiplets.py -- --rev-prog=<elf>      # another host program
```

A passing run prints, interleaved with harness output:

```
[oca] rev0: REV_READY seen after 4 polls
[oca] rev0: boot descriptor sent: N=64
[rev0] OCA_GO received, polls=0x00000007
[rev0] result (via MEM1)=0x00014d60
[rev0] nvdla HW_VERSION=0x00303031
[rev0] nvdla INTR_MASK after reset=0x00000000
[rev0] nvdla INTR_MASK readback=0x002a0015
[rev0] nvdla INTR_MASK readback=0x0015002a
[rev0] nvdla register test status=0x0000000f
[rev0] chiplet-nvdla: done (PASS)
[oca] rev0: result 0x00014d60 (85344) verified
[oca] nvdla: HW_VERSION 0x00303031, register test status 0x0000000f verified
[oca] PASS: SMU NVDLA chiplet test (SMC side)
NvdlaCsbBridge nvdla: csb_reads=4 csb_writes=2 intr_edges=0 pending=0 cycles=66000
OCAHarness ocah: result=PASS systemc_time=66 us
Simulation is complete, simulated time: 66 us
```

Stats go to `stats.chiplets_nvdla[_noOCA][_<phys>].csv`.

## Notes

- **Speed:** the whole NVDLA design is clocked on every cycle of the run, whether
  or not CSB traffic is in flight. That dominates wall time: a run takes about 50 s
  for 66 us of simulated time at 1 GHz. Lowering `--nvdla-clock` lowers this
  proportionally. It also lengthens each CSB access in nanoseconds.
- **Extending the NVDLA:** to run real NVDLA layers (convolution, SDP, PDP), the
  wrapper must expose NVDLA's AXI DBB port. The bridge would then also need an
  AXI-to-StandardMem master, so that NVDLA DMA reaches MEM1. That requires a new
  `NVDLA.sv` wrapper and a new VerilatorSST build.
- **MPI partitioning:** with 5 or more ranks, `chiplets.py` selects the `sst.self`
  partitioner, as in `../OCA2`.
- **One harness per rank:** only one `OCAHarness` may run per MPI rank,
  because SystemC is process-global.
- **Rev must not call `rev_exit`:** the program returns from `main`, because
  `rev_exit` calls host `exit()` and would end the whole SST process.
