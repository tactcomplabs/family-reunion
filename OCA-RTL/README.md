# OCA-RTL chiplet-boot: a three-die SST model with an RTL compute die

This directory holds the [`../OCA`](../OCA) model with the Rev compute die
replaced by the **picorv32 RTL**, simulated cycle by cycle with
[VerilatorSST](https://github.com/tactcomplabs/verilator-sst). The memory die,
the OCA management die, the SMC/SEP firmware, the mailbox protocol and the
Mordred/Prydwen network are the same as in OCA.

| Die | Element | Role |
|---|---|---|
| PICO | `picobridge.PicoMemBridge` hosting `verilatorsstPicoRVDirect.VerilatorSSTPicoRVDirect` | compute die: picorv32 (RV32I, no caches). All of its memory, including program text, lives on MEM. |
| MEM | `memHierarchy.MemController`: `simpleMem`, 64 MiB, `malloc` backing | memory die |
| OCA | `oca.OCAHarness`: SMC + SEP, with `oca.StdMemEndpoint` | management die. It boots PICO over the AoU link. |

```
 PICO die                     MEM die                     OCA die
 PicoMemBridge                MemController               OCAHarness (SMC/SEP)
  model: picorv32 (Verilator)  MemNIC (group 2)            StdMemEndpoint (addr_offset)
  memory: standardInterface    mordredNIC                   standardInterface
   MemNIC (group 1)               |                          MemNIC (group 1)
    mordredNIC                    |                           mordredNIC
        |                         |                               |
      rtr_0 ======== D2D ======= rtr_1 ======== D2D ========== rtr_2     Mordred 3x1 mesh
```

- **Dies:** each die is one Mordred router plus its endpoint.
- **D2D links:** with `--phys=<preset>`, the router-to-router ports go through
  `mordred.rtrPortControlPC` and a Prydwen physical channel (`oca_common.PHYS_PRESETS`).

## The bridge: `picobridge.PicoMemBridge`

picorv32 has a simple native memory bus: `mem_valid`, `mem_instr`, `mem_addr`,
`mem_wdata`, `mem_wstrb` out, and `mem_ready`, `mem_rdata` in. The bridge owns
the Verilator model in its `model` slot through the VerilatorSST **Direct** API
(`writePort`, `readPort`, `writePortAtTick`). It turns each bus transaction into
a `StandardMem` request on its `memory` slot:

| picorv32 | StandardMem |
|---|---|
| `mem_wstrb == 0` (fetch or load) | `Read(addr & ~3, 4)` |
| `mem_wstrb != 0` (sb/sh/sw) | non-posted `Write(addr + ctz(wstrb), popcount(wstrb))` |

When the response comes back, the bridge drives `mem_rdata` and holds
`mem_ready` high for exactly one rising edge of the RTL clock. The Direct
model runs one RTL cycle per clock call (two Verilator ticks), so the bridge
sets `mem_ready=1` immediately and queues `mem_ready=0` three ticks ahead. The
pulse length therefore does not depend on whether the bridge's or the model's
clock handler runs first. The bridge also ignores `mem_valid` until the model
has passed that edge, so no request is issued twice. See the header comment
in `picobridge/PicoMemBridge.cc`.

**Program load:** during init the bridge parses the RV32 ELF and writes its
`PT_LOAD` segments, with `.bss` zero-filled, into the memory die as untimed
`StandardMem` writes. picorv32 then comes out of reset at `PROGADDR_RESET = 0`
and fetches everything over the network.

**Local MMIO page** (`mmio_base = 0x10000000`, `pico/pico_mmio.h`). These
accesses are answered on the compute die and never reach the network:

| Offset | Access | Meaning |
|---|---|---|
| `+0x0` | W | putchar. Lines are printed with the `[pico] ` prefix. |
| `+0x4` | W | exit(code): the bridge reports `PASS`/`FAIL` and allows the simulation to end |
| `+0x8` | R | sysinfo: bit 0 = standalone (`--no-oca`) |

The bridge also fails the run if picorv32 raises `trap`, or if the
`max_cycles` watchdog expires (50M cycles by default, `--pico-max-cycles`).

Statistics: `fetches`, `loads`, `stores`, `mmio`, `stall_cycles`, and
`mem_latency` (round trip in core cycles).

## Boot handshake

This is the same protocol as OCA. The mailbox is the ELF symbol `oca_mbox`, a
64B-aligned array of 32-bit words (`fw/smu-chiplet-boot/mailbox.h`). The OCA SMC
reaches it through its AoU window at `0xA0001000`. `chiplets.py` reads the
symbol's address with `nm` and sets `StdMemEndpoint.addr_offset` to match.

1. picorv32 writes `REV_READY`.
2. The SMC activates the AoU and polls until it sees `REV_READY`.
3. The SMC writes the boot argument `N`, then `OCA_GO`.
4. picorv32 computes `sum(i*i, i < N)` (in software: RV32I has no `mul`, so
   libgcc's `__mulsi3` does it), then writes the result and `REV_DONE`.
5. The SMC checks the result and prints `PASS: ... (SMC side)`. picorv32
   prints its result and exits through MMIO with code 0.

## Prerequisites

- SST 16.1.0, with the `oca`, `mordred` and `prydwen` element libraries registered.
- VerilatorSST, built and installed (`make install`) so that
  `verilatorsstPicoRVDirect` is registered. It is generated from
  `verilator-sst/test/pico/picorv32.v` with picorv32's default parameters.
  Check with `sst-info verilatorsstPicoRVDirect`.
- The sst-oca dependency tree: `source ../../../SST-DEV/oca-deps/oca-env.sh` sets
  `OCAH_SRC` and puts the RISC-V toolchain on `PATH`.
- `RISCV` set to the RISC-V toolchain prefix, with the `rv32i/ilp32` multilib.
- `sst-oca/tests/oca_common.py` must be at `../../../SST-DEV/sst-oca/tests`, or at
  the path given by `SST_OCA_TESTS`.

## Build

```sh
source ../../../SST-DEV/oca-deps/oca-env.sh
make -C fw/smu-chiplet-boot OCAH_SRC=$OCAH_SRC     # smu_chiplet_boot_smc / _sep
make -C pico                                        # pico/chiplet_boot.elf (RV32I)
make -C picobridge install                          # libpicobridge.so + sst-register
```

`picobridge/Makefile` looks for the VerilatorSST sources at `../../../verilator-sst`.
Override this with `VERILATOR_SST_SRC=<path>`. It needs only
`verilatorSSTAPI.h`, because the model library is resolved at load time.

## Run

Run from a scratch directory, because the harness writes `och_sep_ss_*.log`
and stats CSVs into the current directory:

```sh
mkdir -p run && cd run
sst ../chiplets.py                        # one rank
mpirun -np 3 sst ../chiplets.py           # one die per rank
sst ../chiplets.py -- --phys=ucie         # D2D over UCIe (also ucie_f2, ucie_narrow, ucie_x2, generic)
sst ../chiplets.py -- --no-oca            # PICO + MEM only; picorv32 runs "standalone"
sst ../chiplets.py -- --pico-clock=500MHz # core (and bridge) clock, default 1GHz
sst ../chiplets.py -- --pico-verbose=1    # bus trace: every fetch/load/store (2: + read data)
sst ../chiplets.py -- --vpi               # VerilatorSST VPI port access instead of direct
```

A passing run prints:

```
[oca] REV_READY seen after N polls
[oca] boot descriptor sent: N=64
[pico] OCA_GO received, polls=0x00000001
[oca] Rev result 0x00014d60 (85344) verified
[oca] PASS: SMU chiplet-boot test (SMC side)
[pico] result=0x00014d60
[pico] program ended: PASS (code 0) after 313285 cycles
OCAHarness ocah: result=PASS ...
PicoMemBridge pico: result=PASS exit=0 cycles=313285
Simulation is complete, simulated time: 313.285 us
```

Stats go to `stats.chiplets_rtl[_noOCA][_<phys>].csv`.

## Notes

- **Speed:** picorv32 is a multi-cycle core with no caches, and every fetch
  makes a full network round trip to MEM. With native links this is about
  74 cycles, most of it the 50 ns `simpleMem` access. The boot therefore takes
  about 313 us of simulated time, against about 27 us for Rev in `../OCA`.
- **Changing the core:** to use other picorv32 parameters (for example
  `ENABLE_MUL`, `COMPRESSED_ISA`), generate a separate Direct model with
  VerilatorSST (`VERILATOR_OPTIONS=-GENABLE_MUL=1`), point `PICO_MODEL` in
  `chiplets.py` at it, and change `ARCH` in `pico/Makefile` to match.
- **One harness per rank:** only one `OCAHarness` may run per MPI rank,
  because SystemC is process-global.
