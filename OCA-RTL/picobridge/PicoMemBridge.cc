//
// Copyright (C) 2026 Tactical Computing Laboratories, LLC
// All Rights Reserved
// contact@tactcomplabs.com
//
// See LICENSE.txt in the top level directory for licensing details
//
// PicoMemBridge.cc
//
// Bus protocol (picorv32 native memory interface):
//   picorv32 raises mem_valid with mem_addr/mem_wstrb/mem_wdata stable and
//   holds them until it samples mem_ready=1 on a rising clk edge; it then
//   drops mem_valid on that same edge.
//
// The Direct model clocks itself: each of its clock calls is one RTL cycle
// of two Verilator ticks (clk low, eval, clk high, apply queued writes,
// eval), so between calls the model tick is even, and a write queued with
// writePortAtTick(..., 3) lands just before the *second* following rising
// edge.  On a response the bridge therefore
//   - writes mem_rdata and mem_ready=1 now (seen by the next rising edge),
//   - queues mem_ready=0 three ticks out (cleared before the edge after),
// which makes mem_ready high for exactly one rising edge regardless of
// whether the bridge's or the model's clock handler runs first at a given
// timestamp.  The bridge then ignores mem_valid until the model has passed
// that edge (rearmTick), so a request is never issued twice.
//

#include "PicoMemBridge.h"

#include <cinttypes>
#include <cstring>
#include <fstream>

using namespace SST;
using namespace SST::Interfaces;
using namespace SST::PicoBridge;

namespace {

// minimal ELF32 little-endian definitions (no <elf.h> dependency)
struct Elf32Ehdr {
  uint8_t ident[16];
  uint16_t type, machine;
  uint32_t version, entry, phoff, shoff, flags;
  uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};
struct Elf32Phdr {
  uint32_t type, offset, vaddr, paddr, filesz, memsz, flags, align;
};
constexpr uint32_t PT_LOAD = 1;
constexpr uint16_t EM_RISCV = 243;
constexpr unsigned INIT_CHUNK = 64;   // bytes per untimed write

} // namespace

PicoMemBridge::PicoMemBridge(ComponentId_t id, const Params &params)
    : Component(id) {
  out.init("PicoMemBridge[" + getName() + ":@p:@t]: ",
           params.find<uint32_t>("verbose", 0), 0, Output::STDOUT);

  program = params.find<std::string>("program", "");
  resetCycles = params.find<uint64_t>("reset_cycles", 8);
  mmioBase = params.find<uint32_t>("mmio_base", 0x10000000);
  standalone = params.find<uint32_t>("standalone", 0);
  maxCycles = params.find<uint64_t>("max_cycles", 0);
  prefix = params.find<std::string>("console_prefix", "[pico] ");
  if (program.empty())
    out.fatal(CALL_INFO, -1, "parameter \"program\" is required\n");
  if (mmioBase & 0xfff)
    out.fatal(CALL_INFO, -1, "mmio_base 0x%08x is not 4 KiB aligned\n", mmioBase);

  model = loadUserSubComponent<VerilatorSST::VerilatorSSTBase>("model");
  if (!model)
    out.fatal(CALL_INFO, -1, "no picorv32 model in slot \"model\"\n");
  for (const char *p : {"clk", "resetn", "mem_valid", "mem_instr", "mem_ready",
                        "mem_addr", "mem_wdata", "mem_wstrb", "mem_rdata", "trap"})
    if (!model->isNamedPort(p))
      out.fatal(CALL_INFO, -1, "model has no port \"%s\": is it picorv32?\n", p);

  TimeConverter tc = registerClock(
      params.find<std::string>("clock", "1GHz"),
      new Clock::Handler<PicoMemBridge, &PicoMemBridge::clock>(this));

  iface = loadUserSubComponent<StandardMem>(
      "memory", ComponentInfo::SHARE_NONE, tc,
      new StandardMem::Handler<PicoMemBridge, &PicoMemBridge::handleMem>(this));
  if (!iface)
    out.fatal(CALL_INFO, -1, "no StandardMem interface in slot \"memory\"\n");

  statFetch = registerStatistic<uint64_t>("fetches");
  statLoad = registerStatistic<uint64_t>("loads");
  statStore = registerStatistic<uint64_t>("stores");
  statMMIO = registerStatistic<uint64_t>("mmio");
  statStall = registerStatistic<uint64_t>("stall_cycles");
  statLat = registerStatistic<uint64_t>("mem_latency");

  registerAsPrimaryComponent();
  primaryComponentDoNotEndSim();
}

// ---------------------------------------------------------------------------
// init / setup / finish
// ---------------------------------------------------------------------------
void PicoMemBridge::init(unsigned int phase) {
  // SST does not call init() on subcomponents loaded by a component
  model->init(phase);
  iface->init(phase);
  if (phase == 0)
    loadElf();   // queued by standardInterface until the network is up
}

void PicoMemBridge::loadElf() {
  std::ifstream f(program, std::ios::binary);
  if (!f)
    out.fatal(CALL_INFO, -1, "cannot open program %s\n", program.c_str());
  std::vector<uint8_t> img((std::istreambuf_iterator<char>(f)),
                           std::istreambuf_iterator<char>());

  Elf32Ehdr eh;
  if (img.size() < sizeof(eh))
    out.fatal(CALL_INFO, -1, "%s: too short for an ELF header\n", program.c_str());
  std::memcpy(&eh, img.data(), sizeof(eh));
  if (std::memcmp(eh.ident, "\177ELF", 4) || eh.ident[4] != 1 /*ELFCLASS32*/ ||
      eh.ident[5] != 1 /*LSB*/ || eh.machine != EM_RISCV)
    out.fatal(CALL_INFO, -1, "%s is not a little-endian RV32 ELF\n", program.c_str());

  uint64_t bytes = 0;
  for (unsigned i = 0; i < eh.phnum; i++) {
    Elf32Phdr ph;
    const size_t off = eh.phoff + size_t(i) * eh.phentsize;
    if (off + sizeof(ph) > img.size())
      out.fatal(CALL_INFO, -1, "%s: truncated program header\n", program.c_str());
    std::memcpy(&ph, img.data() + off, sizeof(ph));
    if (ph.type != PT_LOAD || ph.memsz == 0)
      continue;
    if (size_t(ph.offset) + ph.filesz > img.size())
      out.fatal(CALL_INFO, -1, "%s: truncated segment\n", program.c_str());

    // file bytes, then zero fill (bss) up to memsz
    std::vector<uint8_t> seg(ph.memsz, 0);
    std::memcpy(seg.data(), img.data() + ph.offset, ph.filesz);
    for (uint32_t o = 0; o < ph.memsz; o += INIT_CHUNK) {
      const uint32_t n = std::min<uint32_t>(INIT_CHUNK, ph.memsz - o);
      std::vector<uint8_t> d(seg.begin() + o, seg.begin() + o + n);
      iface->sendUntimedData(new StandardMem::Write(ph.paddr + o, n, d));
    }
    out.verbose(CALL_INFO, 1, 0, "load 0x%08x: %u bytes (%u from file)\n",
                ph.paddr, ph.memsz, ph.filesz);
    bytes += ph.memsz;
  }
  out.output("%sloaded %s: %" PRIu64 " bytes, entry 0x%08x\n", prefix.c_str(),
             program.c_str(), bytes, eh.entry);
  if (eh.entry != 0)
    out.output("%swarning: entry 0x%08x != PROGADDR_RESET (0)\n", prefix.c_str(),
               eh.entry);
}

void PicoMemBridge::setup() {
  model->setup();
  iface->setup();
  wr32("resetn", 0);
  wr32("mem_ready", 0);
}

void PicoMemBridge::finish() {
  model->finish();
  out.output("PicoMemBridge %s: result=%s exit=%d cycles=%" PRIu64 "\n",
             getName().c_str(), result.c_str(), exitCode, cycles);
}

// ---------------------------------------------------------------------------
// port helpers (payloads sized by port width, little-endian)
// ---------------------------------------------------------------------------
uint32_t PicoMemBridge::rd32(const char *port) {
  const std::vector<uint8_t> d = model->readPort(port);
  uint32_t v = 0;
  for (size_t i = 0; i < d.size() && i < 4; i++)
    v |= uint32_t(d[i]) << (8 * i);
  return v;
}

void PicoMemBridge::wr32(const char *port, uint32_t v) {
  unsigned width = 32;
  model->getPortWidth(port, width);
  std::vector<uint8_t> d((width + 7) / 8);
  for (size_t i = 0; i < d.size(); i++)
    d[i] = (v >> (8 * i)) & 0xff;
  model->writePort(port, d);
}

// ---------------------------------------------------------------------------
// bus FSM
// ---------------------------------------------------------------------------
bool PicoMemBridge::clock(Cycle_t) {
  cycles++;
  if (maxCycles && cycles > maxCycles && state != State::Done) {
    out.output("%sFAIL: watchdog, %" PRIu64 " cycles (state=%d, addr=0x%08x)\n",
               prefix.c_str(), maxCycles, int(state), curAddr);
    finishRun("WATCHDOG", -1);
    return true;
  }

  switch (state) {
  case State::Reset:
    if (cycles >= resetCycles) {
      wr32("resetn", 1);
      rearmTick = model->getCurrentTick() + 2;
      state = State::Idle;
      out.verbose(CALL_INFO, 2, 0, "reset released at tick %" PRIu64 "\n",
                  model->getCurrentTick());
    }
    return false;

  case State::Wait:
    statStall->addData(1);
    return false;

  case State::Done:
    return true;   // unregister: nothing more to drive

  case State::Idle:
    break;
  }

  if (rd1("trap")) {
    out.output("%sFAIL: picorv32 trapped (last bus addr 0x%08x)\n", prefix.c_str(),
               curAddr);
    finishRun("TRAP", -1);
    return true;
  }
  if (model->getCurrentTick() < rearmTick || !rd1("mem_valid"))
    return false;

  curAddr = rd32("mem_addr");
  curWstrb = rd32("mem_wstrb") & 0xf;
  curInstr = rd1("mem_instr");
  const uint32_t wdata = rd32("mem_wdata");

  if ((curAddr & ~0xfffu) == mmioBase) {
    statMMIO->addData(1);
    doMMIO(curAddr, curWstrb, wdata);
    return state == State::Done;
  }

  StandardMem::Request *req;
  if (curWstrb == 0) {
    // reads are always full aligned words
    req = new StandardMem::Read(curAddr & ~3u, 4);
    (curInstr ? statFetch : statLoad)->addData(1);
  } else {
    // sb/sh/sw strobes are one contiguous run of bytes
    const unsigned lo = __builtin_ctz(curWstrb);
    const unsigned n = __builtin_popcount(curWstrb);
    if ((curWstrb >> lo) != ((1u << n) - 1))
      out.fatal(CALL_INFO, -1, "non-contiguous wstrb 0x%x at 0x%08x\n", curWstrb,
                curAddr);
    std::vector<uint8_t> d(n);
    for (unsigned i = 0; i < n; i++)
      d[i] = (wdata >> (8 * (lo + i))) & 0xff;
    req = new StandardMem::Write((curAddr & ~3u) + lo, n, d, false /*posted*/);
    statStore->addData(1);
  }
  curId = req->getID();
  issueCycle = cycles;
  state = State::Wait;
  out.verbose(CALL_INFO, 1, 0, "%s 0x%08x wstrb=0x%x wdata=0x%08x\n",
              curInstr ? "FETCH" : (curWstrb ? "STORE" : "LOAD "), curAddr,
              curWstrb, wdata);
  iface->send(req);
  return false;
}

void PicoMemBridge::complete(uint32_t rdata) {
  wr32("mem_rdata", rdata);
  wr32("mem_ready", 1);
  model->writePortAtTick("mem_ready", {0}, 3);
  rearmTick = model->getCurrentTick() + 2;
  if (state != State::Done)
    state = State::Idle;
}

void PicoMemBridge::handleMem(StandardMem::Request *req) {
  if (state != State::Wait || req->getID() != curId)
    out.fatal(CALL_INFO, -1, "unexpected memory response: %s\n",
              req->getString().c_str());

  uint32_t rdata = 0;
  if (auto *r = dynamic_cast<StandardMem::ReadResp *>(req)) {
    for (size_t i = 0; i < r->data.size() && i < 4; i++)
      rdata |= uint32_t(r->data[i]) << (8 * i);
    out.verbose(CALL_INFO, 2, 0, "  -> 0x%08x\n", rdata);
  } else if (!dynamic_cast<StandardMem::WriteResp *>(req)) {
    out.fatal(CALL_INFO, -1, "unexpected response type: %s\n",
              req->getString().c_str());
  }
  statLat->addData(cycles - issueCycle);
  delete req;
  complete(rdata);
}

void PicoMemBridge::doMMIO(uint32_t addr, uint32_t wstrb, uint32_t wdata) {
  const uint32_t off = addr & 0xffc;
  uint32_t rdata = 0;
  if (wstrb) {
    switch (off) {
    case 0x0: {   // putchar
      const char c = char(wdata >> (8 * __builtin_ctz(wstrb)));
      if (c == '\n') {
        out.output("%s%s\n", prefix.c_str(), line.c_str());
        line.clear();
      } else {
        line.push_back(c);
      }
      break;
    }
    case 0x4:     // exit
      exited = true;
      exitCode = int(wdata);
      complete(0);
      finishRun(exitCode == 0 ? "PASS" : "FAIL", exitCode);
      return;
    default:
      out.output("%swarning: MMIO write to unmapped 0x%08x\n", prefix.c_str(), addr);
    }
  } else {
    switch (off) {
    case 0x8:
      rdata = standalone & 1;
      break;
    default:
      out.output("%swarning: MMIO read of unmapped 0x%08x\n", prefix.c_str(), addr);
    }
  }
  complete(rdata);
}

void PicoMemBridge::finishRun(const char *why, int code) {
  if (!line.empty()) {
    out.output("%s%s\n", prefix.c_str(), line.c_str());
    line.clear();
  }
  result = why;
  exitCode = code;
  state = State::Done;
  out.output("%sprogram ended: %s (code %d) after %" PRIu64 " cycles\n",
             prefix.c_str(), why, code, cycles);
  primaryComponentOKToEndSim();
}
