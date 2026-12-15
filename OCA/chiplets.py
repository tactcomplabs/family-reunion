#
# Copyright (C) 2026 Tactical Computing Laboratories, LLC
# All Rights Reserved
# contact@tactcomplabs.com
#
# See LICENSE.txt in the top level directory for licensing details
#
# chiplets.py
#
# Three-chiplet SST model:
#
#   REV die : revcpu.RevCPU (1x RV64GC, enableMemH, no L1)
#   MEM die : memHierarchy.MemController (malloc backing)
#   OCA die : oca.OCAHarness (SMC + SEP) with oca.StdMemEndpoint
#
# Each die is one Mordred router plus its endpoint; the dies form a 3x1
# Mordred mesh (REV - MEM - OCA).  Every endpoint reaches the network through
# a memHierarchy.MemNIC whose linkcontrol is mordred.mordredNIC.
#
#   rtr0 (REV) ==D2D== rtr1 (MEM) ==D2D== rtr2 (OCA)
#
# Rev runs entirely out of the memory die.  The OCA SMC boots it through a
# mailbox in Rev's address space (fw/smu-chiplet-boot/mailbox.h): the
# harness's AoU window 0xA000_1000 is mapped by StdMemEndpoint.addr_offset
# onto the Rev ELF symbol "oca_mbox".
#
# Usage:
#   sst chiplets.py                          # one rank
#   mpirun -np 3 sst chiplets.py             # one die per rank
#   sst chiplets.py -- --phys=ucie           # D2D links over a Prydwen UCIe channel
#   sst chiplets.py -- --no-oca              # REV + MEM only (bring-up)
#   sst chiplets.py -- --rev-prog=<elf>      # another Rev program
#   sst chiplets.py -- --rev-machine=RV64G   # Rev machine string (default RV64GC)
#
# Requires OCAH_SRC (source oca-env.sh) and RISCV (for nm), firmware built
# with "make -C fw/smu-chiplet-boot" and the Rev program with "make -C rev".
#

import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SST_OCA_TESTS = os.environ.get(
    "SST_OCA_TESTS", os.path.join(HERE, "..", "..", "..", "SST-DEV", "sst-oca", "tests"))
sys.path.insert(0, os.path.abspath(SST_OCA_TESTS))

import sst
from sst import UnitAlgebra
import oca_common

FW_DIR = os.path.join(HERE, "fw")
OCA_MBOX_BASE = 0xA0001000      # fw/smu-chiplet-boot/mailbox.h
MBOX_SYMBOL = "oca_mbox"

REV_MEM_SIZE = 32 * 1024 * 1024
MEM_SIZE = 64 * 1024 * 1024     # memory die covers Rev's [0, REV_MEM_SIZE)

NOC_CLOCK = "1GHz"
FLIT_SIZE = "64b"
NIC_PARAMS = {"verbose": 0, "input_buf_size": "1kiB", "output_buf_size": "1kiB"}

# MemNIC groups: requesters (Rev, OCA) in 1, the memory die in 2
GROUP_CPU = 1
GROUP_MEM = 2

# Die order along the mesh; router id == x == rank (when ranks >= 3)
REV, MEM, OCA = 0, 1, 2


def opt(name, default=None):
    """Value of "--name=value" (or True for a bare "--name") after the SDL's "--"."""
    for arg in sys.argv[1:]:
        if arg == "--" + name:
            return True
        if arg.startswith("--" + name + "="):
            return arg.split("=", 1)[1]
    return default


def symbol_addr(elf, symbol):
    """Address of symbol in elf, read with the RISC-V nm."""
    nm = os.environ.get("RVNM")
    if not nm:
        riscv = os.environ.get("RISCV", "")
        nm = os.path.join(riscv, "bin", "riscv64-unknown-elf-nm") if riscv else "riscv64-unknown-elf-nm"
    try:
        out = subprocess.check_output([nm, elf], universal_newlines=True)
    except (OSError, subprocess.CalledProcessError) as e:
        sys.exit("chiplets: cannot run %s on %s: %s (set RISCV or RVNM)" % (nm, elf, e))
    for line in out.splitlines():
        f = line.split()
        if len(f) == 3 and f[2] == symbol:
            return int(f[0], 16)
    sys.exit("chiplets: symbol %s not found in %s" % (symbol, elf))


def mem_nic(owner, slot, group):
    """Fills owner's slot with a MemNIC on Mordred; returns the mordredNIC."""
    nic = owner.setSubComponent(slot, "memHierarchy.MemNIC")
    nic.addParams({"group": group})
    lc = nic.setSubComponent("linkcontrol", "mordred.mordredNIC")
    lc.addParams(NIC_PARAMS)
    return lc


def mordred_line(n, attach, rank_of=None, phys=None):
    """n Mordred routers in an n x 1 mesh, one per die.

    attach(x) returns the mordredNIC for router x's local port (port 4).
    Only the router-to-router (die-to-die) ports carry the phys preset
    (rtrPortControlPC + Prydwen channel); local NIC links stay native."""
    clk = UnitAlgebra(NOC_CLOCK)
    link_latency = UnitAlgebra(0.8) * clk.invert()
    fs = UnitAlgebra(FLIT_SIZE)
    buf_params = {
        "flit_size": fs,
        "input_buf_size": UnitAlgebra(16) * fs,
        "output_buf_size": UnitAlgebra(1) * fs,
    }
    rtr_params = dict(buf_params, **{
        "verbose": 0,
        "clock": clk,
        "num_vcs": "1",
        "num_vns": "1",
        "num_ports": 5,
        "num_local_ports": 1,
    })

    def d2d_port(rtr, link, port):
        if phys:
            pc = rtr.setSubComponent("portcontrol", "mordred.rtrPortControlPC", port)
            pc.addParams(dict(buf_params, verbose=0))
            oca_common.set_phys(pc, "port%d" % port, phys)
        rtr.addLink(link, "port%d" % port, link_latency)

    for x in range(n):
        name = "rtr_%d" % x
        rtr = sst.Component(name, "mordred.mordred_router")
        rtr.addParam("id", x)
        rtr.addParams(rtr_params)
        if rank_of:
            rtr.setRank(rank_of(x))
        topo = rtr.setSubComponent("topology", "mordred.MeshTopology")
        topo.addParams({"verbose": 0, "xDim": n, "yDim": 1})
        if x != n - 1:
            d2d_port(rtr, oca_common.getLink(name, "rtr_%d" % (x + 1)), 1)
        if x != 0:
            d2d_port(rtr, oca_common.getLink("rtr_%d" % (x - 1), name), 3)
        lc = attach(x)
        if lc is not None:
            ep_link = oca_common.getLink(name, "ep")
            rtr.addLink(ep_link, "port4", link_latency)
            lc.addLink(ep_link, "port", link_latency)


# ---------------------------------------------------------------------------
phys = oca_common.phys_arg()
no_oca = bool(opt("no-oca", False))
rev_prog = os.path.abspath(opt("rev-prog", os.path.join(HERE, "rev", "chiplet_boot.exe")))
if not os.path.isfile(rev_prog):
    sys.exit("chiplets: Rev program %s not built (make -C %s)" % (rev_prog, os.path.join(HERE, "rev")))

multi_rank = sst.getMPIRankCount() >= 3
rank_of = (lambda x: x) if multi_rank else None


def place(comp, die):
    if multi_rank:
        comp.setRank(die)


def build_rev():
    cpu = sst.Component("rev", "revcpu.RevCPU")
    cpu.addParams({
        "verbose": int(opt("rev-verbose", 0)),
        "numCores": 1,
        "clock": "1GHz",
        "memSize": REV_MEM_SIZE,
        "machine": "[CORES:%s]" % opt("rev-machine", "RV64GC"),
        "startAddr": "[0:0x00000000]",     # 0 => start at symbol "main"
        "memCost": "[0:1:10]",
        "program": rev_prog,
        "enableMemH": 1,
        "splash": 0,
    })
    if no_oca:
        cpu.addParam("args", "standalone")
    place(cpu, REV)
    lsq = cpu.setSubComponent("memory", "revcpu.RevBasicMemCtrl")
    lsq.addParams({
        "verbose": 0, "clock": "1GHz",
        "max_loads": 64, "max_stores": 64, "max_flush": 64, "max_llsc": 64,
        "max_readlock": 64, "max_writeunlock": 64, "max_custom": 64,
        "ops_per_cycle": 64,
    })
    iface = lsq.setSubComponent("memIface", "memHierarchy.standardInterface")
    return mem_nic(iface, "lowlink", GROUP_CPU)


def build_mem():
    memctrl = sst.Component("mem", "memHierarchy.MemController")
    memctrl.addParams({
        "clock": "1GHz",
        "addr_range_start": 0,
        "addr_range_end": MEM_SIZE - 1,
        "backing": "malloc",
    })
    place(memctrl, MEM)
    backend = memctrl.setSubComponent("backend", "memHierarchy.simpleMem")
    backend.addParams({"mem_size": "%dB" % MEM_SIZE, "access_time": "50ns"})
    return mem_nic(memctrl, "highlink", GROUP_MEM)


def build_oca():
    mbox = symbol_addr(rev_prog, MBOX_SYMBOL)
    if mbox % 64:
        sys.exit("chiplets: %s at 0x%x is not 64B aligned" % (MBOX_SYMBOL, mbox))
    harness = sst.Component("ocah", "oca.OCAHarness")
    harness.addParams(oca_common.smu_test_params("smu-chiplet-boot", max_time="500ms", fw_dir=FW_DIR))
    harness.addParams({"verbose": 1, "clock": "1MHz", "console_prefix": "[oca] "})
    place(harness, OCA)
    ep = harness.setSubComponent("endpoint", "oca.StdMemEndpoint")
    ep.addParams({
        "verbose": 0,
        "addr_offset": mbox - OCA_MBOX_BASE,   # 0xA000_1000 -> &oca_mbox
        "max_request_bytes": 64,
    })
    print("chiplets: OCA mailbox 0x%x -> memory 0x%x (%s)" % (OCA_MBOX_BASE, mbox, MBOX_SYMBOL))
    iface = ep.setSubComponent("memory", "memHierarchy.standardInterface")
    return mem_nic(iface, "lowlink", GROUP_CPU)


builders = {REV: build_rev, MEM: build_mem, OCA: (None if no_oca else build_oca)}


def attach(x):
    b = builders[x]
    return b() if b else None


mordred_line(3, attach, rank_of=rank_of, phys=phys)

stats = "chiplets" + ("_noOCA" if no_oca else "") + ("_" + phys if phys else "")
oca_common.enable_stats(stats)
