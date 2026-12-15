# OCA chiplet-boot: a three-die SST model

This directory holds an SST 16.1.0 model of three chiplets. They talk to each
other only over a die-to-die network:

| Die | Element | Role |
|---|---|---|
| REV | `revcpu.RevCPU`: 1 RV64GC core, `enableMemH`, no L1 | compute die. All of its memory, including program text, lives on MEM. |
| MEM | `memHierarchy.MemController`: `simpleMem`, 64 MiB, `malloc` backing | memory die |
| OCA | `oca.OCAHarness`: SMC + SEP, with `oca.StdMemEndpoint` | management die. It boots REV over the AoU link. |

```
 REV die                     MEM die                     OCA die
 RevCPU                      MemController               OCAHarness (SMC/SEP)
  RevBasicMemCtrl             MemNIC (group 2)            StdMemEndpoint (addr_offset)
   standardInterface           mordredNIC                  standardInterface
    MemNIC (group 1)              |                         MemNIC (group 1)
     mordredNIC                   |                          mordredNIC
        |                         |                              |
      rtr_0 ======== D2D ======= rtr_1 ======== D2D ========== rtr_2     Mordred 3x1 mesh
```

- **Dies:** each die is one Mordred router plus its endpoint.
- **D2D links:** with `--phys=<preset>`, the router-to-router (die-to-die) ports go through
  `mordred.rtrPortControlPC` and a Prydwen physical channel. The presets are listed in
  `oca_common.PHYS_PRESETS`. Local NIC links stay native.

## Boot handshake

The mailbox is the Rev ELF symbol `oca_mbox`, a 64B-aligned array of 32-bit
words defined in `fw/smu-chiplet-boot/mailbox.h`. The OCA SMC reaches it through
its AoU window at `0xA0001000`. `chiplets.py` reads the symbol's address with
`nm` and sets `StdMemEndpoint.addr_offset` so that the window lands on that
address in MEM.

1. Rev writes `REV_READY`.
2. The SMC activates the AoU and polls until it sees `REV_READY`.
3. The SMC writes the boot argument `N`, then `OCA_GO`.
4. Rev computes `sum(i*i, i < N)`, then writes the result and `REV_DONE`.
5. The SMC checks the result and prints `PASS: ... (SMC side)`. The SEP is idle and prints its own PASS.

## Prerequisites

- SST 16.1.0, with the `revcpu`, `oca`, `mordred` and `prydwen` element libraries registered.
- The sst-oca dependency tree. Load it with `source ../../../SST-DEV/oca-deps/oca-env.sh`, which sets
  `OCAH_SRC` and puts the RISC-V toolchain on `PATH`.
- `RISCV` set to the RISC-V toolchain prefix. `nm` and `gcc` are taken from there.
- `sst-oca/tests/oca_common.py` must be found at `../../../SST-DEV/sst-oca/tests`, or at the path given by
  `SST_OCA_TESTS`.

## Build

```sh
source ../../../SST-DEV/oca-deps/oca-env.sh
make -C fw/smu-chiplet-boot OCAH_SRC=$OCAH_SRC     # smu_chiplet_boot_smc / _sep
make -C rev                                         # rev/chiplet_boot.exe
```

The Rev program is freestanding: it is built with `-nostdlib`, starts at
`main`, and makes syscalls through the header-only
`GHRev-devel/common/syscalls/syscalls.h`.

It is built for `rv64imafdc` and needs a Rev that includes the
compressed-store decode fix in `RevCore::DecodeCSInst`. Older Revs decode
`c.sw x,8(y)` as a store to `y+16`. With such a Rev, build with
`make -C rev ARCH=rv64imafd` and run with `-- --rev-machine=RV64G`.

## Run

Run from a scratch directory, because the harness writes `och_sep_ss_*.log` and stats CSVs into
the current directory:

```sh
mkdir -p run && cd run
sst ../chiplets.py                        # one rank
mpirun -np 3 sst ../chiplets.py           # one die per rank
sst ../chiplets.py -- --phys=ucie         # D2D over UCIe (also ucie_f2, ucie_narrow, ucie_x2, generic)
sst ../chiplets.py -- --no-oca            # REV + MEM only; Rev runs "standalone"
sst ../chiplets.py -- --rev-verbose=5     # Rev verbosity; 5 = instruction tracer
```

A passing run prints:

```
[oca] REV_READY seen after N polls
[oca] boot descriptor sent: N=64
[rev] OCA_GO received, ...
[rev] result=0x00014d60
[oca] Rev result 0x00014d60 (85344) verified
[oca] PASS: SMU chiplet-boot test (SMC side)
OCAHarness ocah: result=PASS ...
Simulation is complete, ...
```

Stats go to `stats.chiplets[_noOCA][_<phys>].csv`.

## Notes

- **Why REV has no L1:** OCA accesses are `F_NONCACHEABLE` and go straight to MEM, so an L1 on REV would keep
  stale mailbox lines. A possible next step is an L1 with Zicbom `cbo.inval` on the mailbox line.
- **One harness per rank:** only one `OCAHarness` may run per MPI rank, because SystemC is process-global.
- **Rev must not call `rev_exit`:** the program returns from `main`, because `rev_exit` calls host `exit()` and
  would end the whole SST process.
