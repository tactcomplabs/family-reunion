#
# Copyright (C) 2026 Tactical Computing Laboratories, LLC
# All Rights Reserved
# contact@tactcomplabs.com
#
# See LICENSE.txt in the top level directory for licensing details
#
# chiplets.py
#
# Five-chiplet SST model with an NVDLA accelerator die:
#
#   REV0       : revcpu.RevCPU (1x RV64GC, enableMemH, no L1), the host CPU
#   NVDLA      : nvdlabridge.NvdlaCsbBridge hosting the Verilator NVDLA
#                nv_small (verilatorsstNVDLADirect); its CSB register bus
#                is a memory-mapped target on the network
#   MEM0, MEM1 : memHierarchy.MemController (malloc backing); MEM0 is
#                Rev0's memory, MEM1 the NVDLA die's
#   OCA        : oca.OCAHarness (SMC + SEP) with oca.StdMemEndpoint
#
# Each die is one Mordred router plus its endpoint; the dies form a 3x2
# Mordred mesh.  Router 4 is a pass-through router with no endpoint.  Every
# endpoint reaches the network through a memHierarchy.MemNIC whose
# linkcontrol is mordred.mordredNIC.
#
#   y=1:  rtr3 (MEM0) ==D2D== rtr4 (----) ==D2D== rtr5 (MEM1)
#            ||                  ||                  ||
#   y=0:  rtr0 (REV0) ==D2D== rtr1 (OCA)  ==D2D== rtr2 (NVDLA)
#
# Global address map (memHierarchy address routing,
# fw/smu-nvdla-boot/mailbox.h):
#
#   MEM0  : [0,              REV_SPAN)          Rev0 program, mailbox, stack
#   MEM1  : [REV_SPAN,       2*REV_SPAN)        buffer Rev0 shares with NVDLA
#   NVDLA : [NVDLA_CSB_BASE, + NVDLA_CSB_SIZE)  CSB registers
#
# The OCA SMC boots Rev0 through the mailbox "oca_mbox" in Rev0's memory;
# Rev0 then probes and programs the NVDLA's registers over the network and
# reports the results to OCA through the same mailbox.
#
# Usage:
#   sst chiplets.py                          # one rank
#   mpirun -np 5 sst chiplets.py             # one die per rank
#   sst chiplets.py -- --phys=ucie           # D2D links over a Prydwen UCIe channel
#   sst chiplets.py -- --no-oca              # REV + MEM + NVDLA dies only (bring-up)
#   sst chiplets.py -- --rev-prog=<elf>      # another Rev program
#   sst chiplets.py -- --rev-machine=RV64G   # Rev machine string (default RV64GC)
#   sst chiplets.py -- --nvdla-clock=500MHz  # NVDLA (model and bridge) clock
#   sst chiplets.py -- --nvdla-verbose=1     # CSB transaction trace
#   sst chiplets.py -- --vpi                 # VerilatorSST VPI port access
#
# Requires OCAH_SRC (source oca-env.sh) and RISCV (for nm), firmware built
# with "make -C fw/smu-nvdla-boot", the Rev program with "make -C rev" and
# the bridge with "make -C nvdlabridge install".
#

import os
import re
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
FW_TEST = "smu-nvdla-boot"

# fw/smu-nvdla-boot/mailbox.h (checked against the header below)
OCA_MBOX_BASE = 0xA0001000
REV_SPAN = 0x1000000            # 16 MiB per memory chiplet
NVDLA_CSB_BASE = 0x2000000      # NVDLA CSB register window
NVDLA_CSB_SIZE = 0x40000
MBOX_SYMBOL = "oca_mbox"

NVDLA_MODEL = "verilatorsstNVDLADirect.VerilatorSSTNVDLADirect"

NOC_CLOCK = "1GHz"
FLIT_SIZE = "64b"
NIC_PARAMS = {"verbose": 0, "input_buf_size": "1kiB", "output_buf_size": "1kiB"}

# MemNIC groups: requesters (Rev, OCA) in 1, targets (memory dies, NVDLA) in 2
GROUP_CPU = 1
GROUP_MEM = 2

# Mesh placement: (x, y) of each die; rtr_id = y * MESH_X + x
MESH_X, MESH_Y = 3, 2
DIES = {
    (0, 0): ("rev", 0),
    (1, 0): ("oca", 0),
    (2, 0): ("nvdla", 0),
    (0, 1): ("mem", 0),
    (1, 1): None,               # pass-through router
    (2, 1): ("mem", 1),
}
# MPI rank of each die when running one die per rank
RANKS = {("rev", 0): 0, ("nvdla", 0): 1, ("mem", 0): 2, ("mem", 1): 3, ("oca", 0): 4}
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


def check_mailbox_h():
    """The address map is defined in mailbox.h, rev/Makefile and here: check
    that mailbox.h agrees with this file."""
    path = os.path.join(FW_DIR, FW_TEST, "mailbox.h")
    with open(path) as f:
        defs = dict(re.findall(r"^#define\s+(\w+)\s+(0x[0-9A-Fa-f]+|\d+)", f.read(), re.M))
    want = {"OCA_MBOX_BASE0": OCA_MBOX_BASE, "REV_SPAN": REV_SPAN, "MEM1_BUF_BASE": REV_SPAN,
            "NVDLA_CSB_BASE": NVDLA_CSB_BASE, "NVDLA_CSB_SIZE": NVDLA_CSB_SIZE}
    for name, val in want.items():
        if name not in defs or int(defs[name], 0) != val:
            sys.exit("chiplets: %s in %s is %s, chiplets.py expects 0x%x"
                     % (name, path, defs.get(name, "missing"), val))


# ---------------------------------------------------------------------------
phys = oca_common.phys_arg()
no_oca = bool(opt("no-oca", False))
check_mailbox_h()

rev_prog = os.path.abspath(opt("rev-prog", os.path.join(HERE, "rev", "chiplet_nvdla.exe")))
if not os.path.isfile(rev_prog):
    sys.exit("chiplets: Rev program %s not built (make -C %s)" % (rev_prog, os.path.join(HERE, "rev")))
nvdla_clock = opt("nvdla-clock", "1GHz")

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
        # Rev memory is [0, memSize), so its stack sits at the top of MEM0.
        # With enableMemH Rev sends any address to the network, so Rev0
        # still reaches MEM1 and the NVDLA CSB window above memSize.
        "memSize": REV_SPAN,
        "machine": "[CORES:%s]" % opt("rev-machine", "RV64GC"),
        "startAddr": "[0:0x00000000]",     # 0 => start at symbol "main"
        "memCost": "[0:1:10]",
        "program": rev_prog,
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


def build_nvdla(_):
    bridge = sst.Component("nvdla", "nvdlabridge.NvdlaCsbBridge")
    bridge.addParams({
        "verbose": int(opt("nvdla-verbose", 0)),
        "clock": nvdla_clock,
        "csb_base": NVDLA_CSB_BASE,
        "csb_size": NVDLA_CSB_SIZE,
        "reset_assert": 16,
        "reset_release": 48,
    })
    place(bridge, ("nvdla", 0))
    # The Direct model clocks itself, one RTL cycle per clock call, so it
    # runs at the bridge's clock.  rstn starts high; the bridge asserts and
    # releases it (NVDLA's async resets need the negedge).
    model = bridge.setSubComponent("model", NVDLA_MODEL)
    model.addParams({
        "clockPort": "clk",
        "clockFreq": nvdla_clock,
        "useVPI": 1 if opt("vpi", False) else 0,
        "resetVals": ["rstn:1", "csb2nvdla_valid:0", "csb2nvdla_addr:0",
                      "csb2nvdla_wdat:0", "csb2nvdla_write:0", "csb2nvdla_nposted:0"],
    })
    iface = bridge.setSubComponent("memory", "memHierarchy.standardInterface")
    return mem_nic(iface, "lowlink", GROUP_MEM)


def build_oca(_):
    mbox = symbol_addr(rev_prog, MBOX_SYMBOL)
    if mbox % 64:
        sys.exit("chiplets: %s at 0x%x is not 64B aligned" % (MBOX_SYMBOL, mbox))
    if mbox >= REV_SPAN:
        sys.exit("chiplets: %s at 0x%x is not in MEM0" % (MBOX_SYMBOL, mbox))
    harness = sst.Component("ocah", "oca.OCAHarness")
    harness.addParams(oca_common.smu_test_params(FW_TEST, max_time="500ms", fw_dir=FW_DIR))
    harness.addParams({"verbose": 1, "clock": "1MHz", "console_prefix": "[oca] "})
    place(harness, ("oca", 0))
    ep = harness.setSubComponent("endpoint", "oca.StdMemEndpoint")
    ep.addParams({
        "verbose": 0,
        "addr_offset": mbox - OCA_MBOX_BASE,   # 0xA000_1000 -> &oca_mbox
        "max_request_bytes": 64,
    })
    print("chiplets: OCA mailbox 0x%x -> memory 0x%x (rev0 %s)" % (OCA_MBOX_BASE, mbox, MBOX_SYMBOL))
    iface = ep.setSubComponent("memory", "memHierarchy.standardInterface")
    return mem_nic(iface, "lowlink", GROUP_CPU)


builders = {"rev": build_rev, "mem": build_mem, "nvdla": build_nvdla,
            "oca": (None if no_oca else build_oca)}


def attach(x, y):
    die = DIES[(x, y)]
    if die is None:
        return None
    b = builders[die[0]]
    return b(die[1]) if b else None


mordred_mesh(MESH_X, MESH_Y, attach, rank_of=rank_of, phys=phys)

stats = "chiplets_nvdla" + ("_noOCA" if no_oca else "") + ("_" + phys if phys else "")
oca_common.enable_stats(stats)
