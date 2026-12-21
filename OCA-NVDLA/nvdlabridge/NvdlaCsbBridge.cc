//
// Copyright (C) 2026 Tactical Computing Laboratories, LLC
// All Rights Reserved
// contact@tactcomplabs.com
//
// See LICENSE.txt in the top level directory for licensing details
//
// NvdlaCsbBridge.cc
//
// CSB protocol (NV_nvdla csb2nvdla / nvdla2csb):
//   a request is accepted on a rising clk edge with csb2nvdla_valid=1 and
//   csb2nvdla_ready=1.  Reads return nvdla2csb_valid=1 with nvdla2csb_data
//   for one cycle some cycles later; writes issued with
//   csb2nvdla_nposted=1 return nvdla2csb_wr_complete=1 for one cycle.
//   Posted writes (nposted=0) return nothing.
//
// The Direct model clocks itself: each of its clock calls is one RTL cycle
// of two Verilator ticks (clk low, eval, clk high, apply queued writes,
// eval), so between calls the model tick is even, and a write queued with
// writePortAtTick(..., 3) lands just before the *second* following rising
// edge.  To issue a request the bridge therefore
//   - writes the request fields and csb2nvdla_valid=1 now (seen by the
//     next rising edge),
//   - queues csb2nvdla_valid=0 three ticks out (cleared before the edge
//     after),
// so valid is high for exactly one rising edge regardless of whether the
// bridge's or the model's clock handler runs first at a given timestamp
// (see OCA-RTL/picobridge/PicoMemBridge.cc for the same scheme).  The
// bridge then ignores the model's outputs until that edge has passed
// (rearmTick), and does not issue again until the queued valid=0 has
// landed.
//
// NVDLA uses asynchronous resets on gated clocks: rstn must start high and
// then be asserted so that every flop sees a negedge (see the NVDLA notes in
// verilator-sst/test/test_elements/verilator-test-component.py).
//

#include "NvdlaCsbBridge.h"

#include <cinttypes>

using namespace SST;
using namespace SST::Interfaces;
using namespace SST::NvdlaBridge;

NvdlaCsbBridge::NvdlaCsbBridge(ComponentId_t id, const Params &params)
    : Component(id) {
  out.init("NvdlaCsbBridge[" + getName() + ":@p:@t]: ",
           params.find<uint32_t>("verbose", 0), 0, Output::STDOUT);

  csbBase = params.find<uint64_t>("csb_base", 0x2000000);
  csbSize = params.find<uint64_t>("csb_size", 0x40000);
  resetAssert = params.find<uint64_t>("reset_assert", 16);
  resetRelease = params.find<uint64_t>("reset_release", 48);
  maxWait = params.find<uint64_t>("max_wait", 10000);
  prefix = params.find<std::string>("console_prefix", "[nvdla] ");
  if ((csbBase & 3) || csbSize == 0 || (csbSize >> 2) > 0x10000)
    out.fatal(CALL_INFO, -1,
              "csb_base 0x%" PRIx64 " / csb_size 0x%" PRIx64
              ": base must be 4B aligned and the window at most 256 KiB "
              "(16-bit CSB word address)\n", csbBase, csbSize);
  if (resetRelease <= resetAssert)
    out.fatal(CALL_INFO, -1, "reset_release must be after reset_assert\n");

  model = loadUserSubComponent<VerilatorSST::VerilatorSSTBase>("model");
  if (!model)
    out.fatal(CALL_INFO, -1, "no NVDLA model in slot \"model\"\n");
  for (const char *p : {"clk", "rstn", "csb2nvdla_valid", "csb2nvdla_ready",
                        "csb2nvdla_addr", "csb2nvdla_wdat", "csb2nvdla_write",
                        "csb2nvdla_nposted", "nvdla2csb_valid", "nvdla2csb_data",
                        "nvdla2csb_wr_complete", "dla_intr"})
    if (!model->isNamedPort(p))
      out.fatal(CALL_INFO, -1, "model has no port \"%s\": is it NVDLA?\n", p);

  TimeConverter tc = registerClock(
      params.find<std::string>("clock", "1GHz"),
      new Clock::Handler<NvdlaCsbBridge, &NvdlaCsbBridge::clock>(this));

  iface = loadUserSubComponent<StandardMem>(
      "memory", ComponentInfo::SHARE_NONE, tc,
      new StandardMem::Handler<NvdlaCsbBridge, &NvdlaCsbBridge::handleMem>(this));
  if (!iface)
    out.fatal(CALL_INFO, -1, "no StandardMem interface in slot \"memory\"\n");
  iface->setMemoryMappedAddressRegion(csbBase, csbSize);

  statReads = registerStatistic<uint64_t>("csb_reads");
  statWrites = registerStatistic<uint64_t>("csb_writes");
  statLat = registerStatistic<uint64_t>("csb_latency");
  statQWait = registerStatistic<uint64_t>("queue_wait");
  statIntr = registerStatistic<uint64_t>("intr_edges");
  // A passive device: not a primary component, so it never holds the
  // simulation open.
}

// ---------------------------------------------------------------------------
// init / setup / finish
// ---------------------------------------------------------------------------
void NvdlaCsbBridge::init(unsigned int phase) {
  // SST does not call init() on subcomponents loaded by a component
  model->init(phase);
  iface->init(phase);
}

void NvdlaCsbBridge::setup() {
  model->setup();
  iface->setup();
  for (const char *p : {"csb2nvdla_valid", "csb2nvdla_addr", "csb2nvdla_wdat",
                        "csb2nvdla_write", "csb2nvdla_nposted"})
    wr32(p, 0);
  wr32("rstn", 1);
  out.output("%sCSB window 0x%08" PRIx64 "-0x%08" PRIx64 "\n", prefix.c_str(),
             csbBase, csbBase + csbSize - 1);
}

void NvdlaCsbBridge::finish() {
  model->finish();
  out.output("NvdlaCsbBridge %s: csb_reads=%" PRIu64 " csb_writes=%" PRIu64
             " intr_edges=%" PRIu64 " pending=%zu cycles=%" PRIu64 "\n",
             getName().c_str(), nReads, nWrites, nIntr,
             queue.size() + (state == State::Wait ? 1 : 0), cycles);
}

// ---------------------------------------------------------------------------
// port helpers (payloads sized by port width, little-endian)
// ---------------------------------------------------------------------------
uint32_t NvdlaCsbBridge::rd32(const char *port) {
  const std::vector<uint8_t> d = model->readPort(port);
  uint32_t v = 0;
  for (size_t i = 0; i < d.size() && i < 4; i++)
    v |= uint32_t(d[i]) << (8 * i);
  return v;
}

void NvdlaCsbBridge::wr32(const char *port, uint32_t v) {
  unsigned width = 32;
  model->getPortWidth(port, width);
  std::vector<uint8_t> d((width + 7) / 8);
  for (size_t i = 0; i < d.size(); i++)
    d[i] = (v >> (8 * i)) & 0xff;
  model->writePort(port, d);
}

// ---------------------------------------------------------------------------
// network side: queue every request
// ---------------------------------------------------------------------------
void NvdlaCsbBridge::handleMem(StandardMem::Request *req) {
  Pending p{};
  p.req = req;
  p.arrival = cycles;
  if (auto *r = dynamic_cast<StandardMem::Read *>(req)) {
    p.addr = r->pAddr;
    p.write = false;
    if (r->size != 4)
      out.fatal(CALL_INFO, -1, "CSB read of %" PRIu64 " bytes at 0x%" PRIx64
                ": only 4-byte accesses are supported\n", r->size, r->pAddr);
  } else if (auto *w = dynamic_cast<StandardMem::Write *>(req)) {
    p.addr = w->pAddr;
    p.write = true;
    p.posted = w->posted;
    if (w->size != 4 || w->data.size() != 4)
      out.fatal(CALL_INFO, -1, "CSB write of %" PRIu64 " bytes at 0x%" PRIx64
                ": only 4-byte accesses are supported (CSB has no byte strobes)\n",
                w->size, w->pAddr);
    for (unsigned i = 0; i < 4; i++)
      p.wdata |= uint32_t(w->data[i]) << (8 * i);
  } else {
    out.fatal(CALL_INFO, -1, "unsupported request: %s\n", req->getString().c_str());
  }
  if ((p.addr & 3) || p.addr < csbBase || p.addr >= csbBase + csbSize)
    out.fatal(CALL_INFO, -1, "CSB access to 0x%" PRIx64
              " is unaligned or outside the window\n", p.addr);
  queue.push_back(p);
}

// ---------------------------------------------------------------------------
// CSB FSM
// ---------------------------------------------------------------------------
void NvdlaCsbBridge::issue(const Pending &p) {
  const uint32_t word = uint32_t((p.addr - csbBase) >> 2);
  wr32("csb2nvdla_addr", word);
  wr32("csb2nvdla_wdat", p.write ? p.wdata : 0);
  wr32("csb2nvdla_write", p.write ? 1 : 0);
  wr32("csb2nvdla_nposted", (p.write && !p.posted) ? 1 : 0);
  wr32("csb2nvdla_valid", 1);
  model->writePortAtTick("csb2nvdla_valid", {0}, 3);

  cur = p;
  issueCycle = cycles;
  issueTick = model->getCurrentTick();
  statQWait->addData(cycles - p.arrival);
  if (p.write) {
    nWrites++;
    statWrites->addData(1);
  } else {
    nReads++;
    statReads->addData(1);
  }
  out.verbose(CALL_INFO, 1, 0, "%s csb[0x%04x] (0x%08" PRIx64 ")%s wdat=0x%08x\n",
              p.write ? "WRITE" : "READ ", word, p.addr,
              p.write ? (p.posted ? " posted" : " nposted") : "", p.wdata);

  if (p.write && p.posted) {
    // nothing comes back: next issue only once the queued valid=0 has landed
    delete p.req;
    rearmTick = model->getCurrentTick() + 4;
    state = State::Idle;
  } else {
    rearmTick = model->getCurrentTick() + 2;
    state = State::Wait;
  }
}

void NvdlaCsbBridge::respond(uint32_t rdata) {
  StandardMem::Request *resp = cur.req->makeResponse();
  if (auto *r = dynamic_cast<StandardMem::ReadResp *>(resp)) {
    r->data.resize(4);
    for (unsigned i = 0; i < 4; i++)
      r->data[i] = (rdata >> (8 * i)) & 0xff;
  }
  statLat->addData(cycles - issueCycle);
  out.verbose(CALL_INFO, 1, 0, "  -> %s 0x%08x after %" PRIu64 " cycles\n",
              cur.write ? "wr_complete" : "data", rdata, cycles - issueCycle);
  delete cur.req;
  cur.req = nullptr;
  iface->send(resp);
  // never issue again before the queued valid=0 has landed
  rearmTick = issueTick + 4;
  state = State::Idle;
}

bool NvdlaCsbBridge::clock(Cycle_t) {
  cycles++;
  const uint64_t tick = model->getCurrentTick();

  if (state == State::Reset) {
    if (cycles == resetAssert) {
      wr32("rstn", 0);
      out.verbose(CALL_INFO, 2, 0, "rstn asserted at tick %" PRIu64 "\n", tick);
    } else if (cycles >= resetRelease) {
      wr32("rstn", 1);
      rearmTick = tick + 2;
      state = State::Idle;
      out.verbose(CALL_INFO, 2, 0, "rstn released at tick %" PRIu64 "\n", tick);
    }
    return false;
  }

  const bool intr = rd1("dla_intr");
  if (intr && !lastIntr) {
    nIntr++;
    statIntr->addData(1);
    out.output("%sdla_intr asserted at cycle %" PRIu64 "\n", prefix.c_str(), cycles);
  }
  lastIntr = intr;

  if (tick < rearmTick)
    return false;

  if (state == State::Wait) {
    if (cur.write ? rd1("nvdla2csb_wr_complete") : rd1("nvdla2csb_valid")) {
      respond(cur.write ? 0 : rd32("nvdla2csb_data"));
    } else if (maxWait && cycles - issueCycle > maxWait) {
      out.fatal(CALL_INFO, -1, "no CSB %s for 0x%08" PRIx64 " after %" PRIu64
                " cycles\n", cur.write ? "write completion" : "read data",
                cur.addr, maxWait);
    }
    return false;
  }

  // Idle
  if (!queue.empty() && rd1("csb2nvdla_ready")) {
    Pending p = queue.front();
    queue.pop_front();
    issue(p);
  }
  return false;
}
