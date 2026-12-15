#
# Copyright (C) 2026 Tactical Computing Laboratories, LLC
# All Rights Reserved
# contact@tactcomplabs.com
#
# See LICENSE.txt in the top level directory for licensing details
#
# chiplets.py
#
# Five-chiplet SST model:
#
#   REV0, REV1 : revcpu.RevCPU (1x RV64GC each, enableMemH, no L1)
#   MEM0, MEM1 : memHierarchy.MemController (malloc backing); MEMi is REVi's
#                private memory die
#   OCA        : oca.OCAHarness (SMC + SEP) with oca.StdMemEndpoint
#
# Each die is one Mordred router plus its endpoint; the dies form a 3x2
# Mordred mesh.  Router 4 is a pass-through router with no endpoint.  Every
# endpoint reaches the network through a memHierarchy.MemNIC whose
# linkcontrol is mordred.mordredNIC.
#
#   y=1:  rtr3 (MEM0) ==D2D== rtr4 (----) ==D2D== rtr5 (MEM1)
#            ||                  ||                  ||
#   y=0:  rtr0 (REV0) ==D2D== rtr1 (OCA)  ==D2D== rtr2 (REV1)
#
# Global address map (memHierarchy address routing):
#
#   MEM0 : [0,        REV_SPAN)     REV0's program linked at 0
#   MEM1 : [REV_SPAN, 2*REV_SPAN)   REV1's program linked at REV_SPAN
#
# The OCA SMC boots both Revs through mailboxes in their address spaces
# (fw/smu-dual-boot/mailbox.h): the harness's AoU window 0xA000_1000 is
# mapped by StdMemEndpoint.addr_offset onto REV0's "oca_mbox"; REV1's
# mailbox sits REV_SPAN higher on both sides.
#
# Usage:
#   sst chiplets.py                          # one rank
#   mpirun -np 5 sst chiplets.py             # one die per rank
#   sst chiplets.py -- --phys=ucie           # D2D links over a Prydwen UCIe channel
#   sst chiplets.py -- --no-oca              # REV + MEM dies only (bring-up)
#   sst chiplets.py -- --rev0-prog=<elf>     # another Rev program (also --rev1-prog)
#   sst chiplets.py -- --rev-machine=RV64G   # Rev machine string (default RV64GC)
#
# Requires OCAH_SRC (source oca-env.sh) and RISCV (for nm), firmware built
# with "make -C fw/smu-dual-boot" and the Rev programs with "make -C rev".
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
FW_TEST = "smu-dual-boot"

# fw/smu-dual-boot/mailbox.h
OCA_MBOX_BASE = 0xA0001000
REV_SPAN = 0x1000000            # 16 MiB of memory per Rev chiplet
MBOX_SYMBOL = "oca_mbox"

NUM_REVS = 2

NOC_CLOCK = "1GHz"
FLIT_SIZE = "64b"
NIC_PARAMS = {"verbose": 0, "input_buf_size": "1kiB", "output_buf_size": "1kiB"}

# MemNIC groups: requesters (Revs, OCA) in 1, the memory dies in 2
GROUP_CPU = 1
GROUP_MEM = 2

# Mesh placement: (x, y) of each die; rtr_id = y * MESH_X + x
MESH_X, MESH_Y = 3, 2
DIES = {
    (0, 0): ("rev", 0),
    (1, 0): ("oca", 0),
    (2, 0): ("rev", 1),
    (0, 1): ("mem", 0),
    (1, 1): None,               # pass-through router
    (2, 1): ("mem", 1),
}
# MPI rank of each die when running one die per rank
RANKS = {("rev", 0): 0, ("rev", 1): 1, ("mem", 0): 2, ("mem", 1): 3, ("oca", 0): 4}
NUM_DIE_RANKS = len(RANKS)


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


def mordred_mesh(xdim, ydim, attach, rank_of=None, phys=None):
    """xdim x ydim Mordred mesh, one router per die position.

    attach(x, y) returns the mordredNIC for router (x, y)'s local port
    (port 4), or None.  rank_of(x, y) optionally places each router on an
    MPI rank.  Only the router-to-router (die-to-die) ports carry the phys
    preset (rtrPortControlPC + Prydwen channel); local NIC links stay native.

    MeshTopology ports: 0 = north (+y), 1 = east (+x), 2 = south (-y),
    3 = west (-x), 4 = local."""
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

    def rname(x, y):
        return "rtr_%d_%d" % (x, y)

    for y in range(ydim):
        for x in range(xdim):
            name = rname(x, y)
            rtr = sst.Component(name, "mordred.mordred_router")
            rtr.addParam("id", y * xdim + x)
            rtr.addParams(rtr_params)
            if rank_of:
                rtr.setRank(rank_of(x, y))
            topo = rtr.setSubComponent("topology", "mordred.MeshTopology")
            topo.addParams({"verbose": 0, "xDim": xdim, "yDim": ydim})
            if y != ydim - 1:
                d2d_port(rtr, oca_common.getLink(name, rname(x, y + 1)), 0)
            if x != xdim - 1:
                d2d_port(rtr, oca_common.getLink(name, rname(x + 1, y)), 1)
            if y != 0:
                d2d_port(rtr, oca_common.getLink(rname(x, y - 1), name), 2)
            if x != 0:
                d2d_port(rtr, oca_common.getLink(rname(x - 1, y), name), 3)
            lc = attach(x, y)
            if lc is not None:
                ep_link = oca_common.getLink(name, "ep")
                rtr.addLink(ep_link, "port4", link_latency)
                lc.addLink(ep_link, "port", link_latency)


# ---------------------------------------------------------------------------
phys = oca_common.phys_arg()
no_oca = bool(opt("no-oca", False))

rev_progs = []
for i in range(NUM_REVS):
    prog = os.path.abspath(opt("rev%d-prog" % i, os.path.join(HERE, "rev", "chiplet_boot_r%d.exe" % i)))
    if not os.path.isfile(prog):
        sys.exit("chiplets: Rev program %s not built (make -C %s)" % (prog, os.path.join(HERE, "rev")))
    rev_progs.append(prog)

multi_rank = sst.getMPIRankCount() >= NUM_DIE_RANKS
if multi_rank:
    # Honour the setRank() placement below.  The default (linear) partitioner
    # can split a Mordred NIC from its router across ranks, which breaks
    # Mordred's init handshake (the NIC reads foreign init events).
    sst.setProgramOption("partitioner", "sst.self")


def die_rank(die):
    # the pass-through router lives with the OCA die
    return RANKS[die if die else ("oca", 0)]


rank_of = (lambda x, y: die_rank(DIES[(x, y)])) if multi_rank else None


def place(comp, die):
    if multi_rank:
        comp.setRank(RANKS[die])


def build_rev(i):
    cpu = sst.Component("rev%d" % i, "revcpu.RevCPU")
    cpu.addParams({
        "verbose": int(opt("rev-verbose", 0)),
        "numCores": 1,
        "clock": "1GHz",
        # Rev memory is [0, memSize); REVi only touches its own
        # [i * REV_SPAN, (i + 1) * REV_SPAN), with its stack at the top
        "memSize": (i + 1) * REV_SPAN,
        "machine": "[CORES:%s]" % opt("rev-machine", "RV64GC"),
        "startAddr": "[0:0x00000000]",     # 0 => start at symbol "main"
        "memCost": "[0:1:10]",
        "program": rev_progs[i],
        "enableMemH": 1,
        "splash": 0,
    })
    if no_oca:
        cpu.addParam("args", "standalone")
    place(cpu, ("rev", i))
    lsq = cpu.setSubComponent("memory", "revcpu.RevBasicMemCtrl")
    lsq.addParams({
        "verbose": 0, "clock": "1GHz",
        "max_loads": 64, "max_stores": 64, "max_flush": 64, "max_llsc": 64,
        "max_readlock": 64, "max_writeunlock": 64, "max_custom": 64,
        "ops_per_cycle": 64,
    })
    iface = lsq.setSubComponent("memIface", "memHierarchy.standardInterface")
    return mem_nic(iface, "lowlink", GROUP_CPU)


def build_mem(i):
    memctrl = sst.Component("mem%d" % i, "memHierarchy.MemController")
    memctrl.addParams({
        "clock": "1GHz",
        "addr_range_start": i * REV_SPAN,
        "addr_range_end": (i + 1) * REV_SPAN - 1,
        "backing": "malloc",
    })
    place(memctrl, ("mem", i))
    backend = memctrl.setSubComponent("backend", "memHierarchy.simpleMem")
    backend.addParams({"mem_size": "%dB" % REV_SPAN, "access_time": "50ns"})
    return mem_nic(memctrl, "highlink", GROUP_MEM)


def build_oca(_):
    mboxes = [symbol_addr(p, MBOX_SYMBOL) for p in rev_progs]
    for i, mbox in enumerate(mboxes):
        if mbox % 64:
            sys.exit("chiplets: rev%d %s at 0x%x is not 64B aligned" % (i, MBOX_SYMBOL, mbox))
        if mbox - mboxes[0] != i * REV_SPAN:
            sys.exit("chiplets: rev%d %s at 0x%x, want 0x%x (rev0's + %d * REV_SPAN)"
                     % (i, MBOX_SYMBOL, mbox, mboxes[0] + i * REV_SPAN, i))
    harness = sst.Component("ocah", "oca.OCAHarness")
    harness.addParams(oca_common.smu_test_params(FW_TEST, max_time="500ms", fw_dir=FW_DIR))
    harness.addParams({"verbose": 1, "clock": "1MHz", "console_prefix": "[oca] "})
    place(harness, ("oca", 0))
    ep = harness.setSubComponent("endpoint", "oca.StdMemEndpoint")
    ep.addParams({
        "verbose": 0,
        "addr_offset": mboxes[0] - OCA_MBOX_BASE,   # 0xA000_1000 -> rev0's oca_mbox
        "max_request_bytes": 64,
    })
    for i, mbox in enumerate(mboxes):
        print("chiplets: OCA mailbox %d 0x%x -> memory 0x%x (rev%d %s)"
              % (i, OCA_MBOX_BASE + i * REV_SPAN, mbox, i, MBOX_SYMBOL))
    iface = ep.setSubComponent("memory", "memHierarchy.standardInterface")
    return mem_nic(iface, "lowlink", GROUP_CPU)


builders = {"rev": build_rev, "mem": build_mem, "oca": (None if no_oca else build_oca)}


def attach(x, y):
    die = DIES[(x, y)]
    if die is None:
        return None
    b = builders[die[0]]
    return b(die[1]) if b else None


mordred_mesh(MESH_X, MESH_Y, attach, rank_of=rank_of, phys=phys)

stats = "chiplets2" + ("_noOCA" if no_oca else "") + ("_" + phys if phys else "")
oca_common.enable_stats(stats)
