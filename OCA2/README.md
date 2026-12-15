# OCA dual chiplet-boot: a five-die SST model

This directory holds an SST 16.1.0 model of five chiplets. They talk to each other only over a die-to-die network. It extends the three-die model in `../OCA` to two compute dies, each with its own private memory die:

| Die | Element | Role |
|---|---|---|
| REV0, REV1 | `revcpu.RevCPU`: 1 RV64GC core each, `enableMemH`, no L1 | compute dies. All of REVi's memory, including program text, lives on MEMi. |
| MEM0, MEM1 | `memHierarchy.MemController`: `simpleMem`, 16 MiB each, `malloc` backing | memory dies. MEMi is REVi's private memory. |
| OCA | `oca.OCAHarness`: SMC + SEP, with `oca.StdMemEndpoint` | management die. It boots both Revs over the AoU link. |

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
 y=0   REV0 die                   OCA die                    REV1 die
       RevCPU                     OCAHarness (SMC/SEP)       RevCPU
        RevBasicMemCtrl            StdMemEndpoint             RevBasicMemCtrl
         standardInterface          standardInterface          standardInterface
          MemNIC (group 1)           MemNIC (group 1)           MemNIC (group 1)
           mordredNIC                 mordredNIC                 mordredNIC
```

- **Mesh:** each die is one Mordred router plus its endpoint, in a 3x2 `mordred.MeshTopology`.
  - Router `rtr_1_1` (id 4) has no endpoint.
  - Each Rev is one hop from its MEM and from OCA.
  - Mesh routing goes in X first, then Y. So OCA→MEM requests pass through a Rev die's router, and MEM→OCA responses pass through `rtr_1_1`.
- **D2D links:** with `--phys=<preset>`, the router-to-router (die-to-die) ports go through `mordred.rtrPortControlPC` and a Prydwen physical channel. The presets are listed in `oca_common.PHYS_PRESETS`. Local NIC links stay native.

## Address map

Rev has no base-address parameter: a Rev's memory is always `[0, memSize)`. Instead, each Rev program is linked into its own 16 MiB span of the global address space (`REV_SPAN`). The MemNICs then route every access by address to the right memory die.

| | Global range | Rev `memSize` | Program linked at | `oca_mbox` | OCA (AoU) address |
|---|---|---|---|---|---|
| REV0 / MEM0 | `0x0000000 - 0x0ffffff` | 16 MiB | `0x0000000` | `0x0100000` | `0xA0001000` |
| REV1 / MEM1 | `0x1000000 - 0x1ffffff` | 32 MiB | `0x1000000` | `0x1100000` | `0xA1001000` |

- Rev puts its stack at the top of `memSize`, so REV1's stack is inside MEM1. REV1 never touches the low 16 MiB.
- The mailbox, `oca_mbox`, is in its own section, `.oca_mbox`. `rev/Makefile` places it at `base + 0x100000`.
- **OCA side:** `chiplets.py` reads both symbols with `nm` and checks that they are 64B-aligned and exactly `REV_SPAN` apart. It sets `StdMemEndpoint.addr_offset` so that `0xA0001000` maps onto REV0's mailbox, which puts REV1's at `0xA0001000 + REV_SPAN`.
- `REV_SPAN` and the mailbox offsets are defined in three places that must agree: `fw/smu-dual-boot/mailbox.h`, `rev/Makefile` and `chiplets.py`.

## Boot handshake

The mailbox layout (32-bit words) is in `fw/smu-dual-boot/mailbox.h`.

1. Each Rev writes `REV_READY`.
2. The SMC activates the AoU and polls until both Revs show `REV_READY`.
3. The SMC writes each Rev its own boot argument, then `OCA_GO`:
   - REV0 gets `N=64`.
   - REV1 gets `N=100`.

   Different arguments catch a crossed mailbox.
4. The Revs run concurrently. Each computes `sum(i*i, i < N)`, then writes the result and `REV_DONE`.
5. The SMC waits for both `REV_DONE`s and checks both results. It then prints `PASS: ... (SMC side)`. The SEP is idle and prints its own PASS.

## Prerequisites

- SST 16.1.0, with the `revcpu`, `oca`, `mordred` and `prydwen` element libraries registered.
- The sst-oca dependency tree. Load it with `source ../../../SST-DEV/oca-deps/oca-env.sh`, which sets `OCAH_SRC` and puts the RISC-V toolchain on `PATH`.
- `RISCV` set to the RISC-V toolchain prefix. `nm` and `gcc` are taken from there.
- `sst-oca/tests/oca_common.py` must be found at `../../../SST-DEV/sst-oca/tests`, or at the path given by `SST_OCA_TESTS`.

## Build

```sh
source ../../../SST-DEV/oca-deps/oca-env.sh
make -C fw/smu-dual-boot OCAH_SRC=$OCAH_SRC     # smu_dual_boot_smc / _sep
make -C rev                                      # rev/chiplet_boot_r0.exe, chiplet_boot_r1.exe
```

Both Rev programs are built from `rev/chiplet_boot.c`, with `-DREV_ID=0` and `-DREV_ID=1`. They are freestanding, built with `-nostdlib`, and start at `main`.

Build notes from `../OCA` still apply. The programs are built for `rv64imafdc` and need a Rev that includes the `DecodeCSInst` compressed-store fix. Otherwise, build with `make -C rev ARCH=rv64imafd` and run with `-- --rev-machine=RV64G`.

## Run

Run from a scratch directory, because the harness writes `och_sep_ss_*.log` and stats CSVs into the current directory:

```sh
mkdir -p run && cd run
sst ../chiplets.py                        # one rank
mpirun -np 5 sst ../chiplets.py           # one die per rank (rtr_1_1 shares OCA's rank)
sst ../chiplets.py -- --phys=ucie         # D2D over UCIe (also ucie_f2, ucie_narrow, ucie_x2, generic)
sst ../chiplets.py -- --no-oca            # REV + MEM dies only; both Revs run "standalone"
sst ../chiplets.py -- --rev-verbose=5     # Rev verbosity; 5 = instruction tracer
sst ../chiplets.py -- --rev1-prog=<elf>   # another program for one Rev (also --rev0-prog)
```

A passing run prints, interleaved:

```
[oca] rev0: REV_READY seen after N polls
[oca] rev1: REV_READY seen after N polls
[oca] rev0: boot descriptor sent: N=64
[oca] rev1: boot descriptor sent: N=100
[rev0] result=0x00014d60
[rev1] result=0x0005029e
[oca] rev0: result 0x00014d60 (85344) verified
[oca] rev1: result 0x0005029e (328350) verified
[oca] PASS: SMU dual-chiplet-boot test (SMC side)
OCAHarness ocah: result=PASS ...
Simulation is complete, ...
```

Stats go to `stats.chiplets2[_noOCA][_<phys>].csv`.

## Notes

- **MPI partitioning:** with 5 or more ranks, `chiplets.py` selects the `sst.self` partitioner. The default linear partitioner can put a Mordred NIC on a different rank from its router, and Mordred's init handshake then fails with a divide-by-zero in `MordredNicBase::resizeVectors`.
- **Why the Revs have no L1:** OCA accesses are `F_NONCACHEABLE` and go straight to MEM, so an L1 would keep stale mailbox lines. This is the same as in `../OCA`.
- **One harness per rank:** only one `OCAHarness` may run per MPI rank, because SystemC is process-global.
- **Rev must not call `rev_exit`:** the programs return from `main`, because `rev_exit` calls host `exit()` and would end the whole SST process, including the other Rev.
