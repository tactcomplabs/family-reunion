//
// Copyright (C) 2026 Tactical Computing Laboratories, LLC
// All Rights Reserved
// contact@tactcomplabs.com
//
// See LICENSE.txt in the top level directory for licensing details
//
// NvdlaCsbBridge.h
//
// Hosts the Verilator-generated NVDLA nv_small (the Direct VerilatorSST
// model built from verilator-sst/test/nvdla/NVDLA.sv, in slot "model") and
// exposes its CSB register interface as a memory-mapped StandardMem target
// (slot "memory").  In a chiplet model the NVDLA die is then reachable by
// any requester on the die-to-die network at [csb_base, csb_base+csb_size):
//
//   StandardMem Read  (4B, aligned)  -> CSB read,  ReadResp <- nvdla2csb_data
//   StandardMem Write (4B, aligned)  -> CSB write; non-posted writes use
//                                       csb2nvdla_nposted=1 and are answered
//                                       on nvdla2csb_wr_complete
//
// The CSB word address is (addr - csb_base) >> 2.
//

#ifndef _NVDLACSBBRIDGE_H_
#define _NVDLACSBBRIDGE_H_

#include "SST.h"
#include "verilatorSSTAPI.h"

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace SST::NvdlaBridge {
using SST::Statistics::Statistic;

class NvdlaCsbBridge : public SST::Component {
public:
  SST_ELI_REGISTER_COMPONENT(NvdlaCsbBridge, "nvdlabridge", "NvdlaCsbBridge",
                             SST_ELI_ELEMENT_VERSION(1, 0, 0),
                             "NVDLA (VerilatorSST Direct model) CSB to StandardMem target bridge",
                             COMPONENT_CATEGORY_PROCESSOR)

  SST_ELI_DOCUMENT_PARAMS(
    {"verbose",       "Output verbosity (1: CSB transactions, 2: + FSM detail)", "0"},
    {"clock",         "Bridge clock; use the model's clockFreq", "1GHz"},
    {"csb_base",      "Base address of the CSB window on the network", "0x2000000"},
    {"csb_size",      "Size in bytes of the CSB window", "0x40000"},
    {"reset_assert",  "Cycle at which rstn is driven low (it starts high)", "16"},
    {"reset_release", "Cycle at which rstn is driven high again", "48"},
    {"max_wait",      "Watchdog: fatal if a CSB response takes longer (cycles, 0 = off)", "10000"},
    {"console_prefix","Prefix for bridge console messages", "[nvdla] "},
  )

  SST_ELI_DOCUMENT_STATISTICS(
    {"csb_reads",    "CSB read transactions", "count", 1},
    {"csb_writes",   "CSB write transactions", "count", 1},
    {"csb_latency",  "Cycles from CSB issue to CSB response", "cycles", 1},
    {"queue_wait",   "Cycles a request waited in the bridge before issue", "cycles", 1},
    {"intr_edges",   "Rising edges of dla_intr", "count", 1},
  )

  SST_ELI_DOCUMENT_SUBCOMPONENT_SLOTS(
    {"model",  "Verilated NVDLA (Direct build)", "SST::VerilatorSST::VerilatorSSTBase"},
    {"memory", "Memory interface (memory-mapped target)", "SST::Interfaces::StandardMem"},
  )

  NvdlaCsbBridge(SST::ComponentId_t id, const SST::Params &params);
  ~NvdlaCsbBridge() override = default;

  void init(unsigned int phase) override;
  void setup() override;
  void finish() override;

private:
  enum class State { Reset, Idle, Wait };

  struct Pending {
    SST::Interfaces::StandardMem::Request *req;
    uint64_t addr;
    bool write;
    bool posted;
    uint32_t wdata;
    uint64_t arrival;
  };

  bool clock(SST::Cycle_t cycle);
  void handleMem(SST::Interfaces::StandardMem::Request *req);
  void issue(const Pending &p);
  void respond(uint32_t rdata);

  uint32_t rd32(const char *port);
  bool rd1(const char *port) { return rd32(port) & 1; }
  void wr32(const char *port, uint32_t v);

  SST::Output out;
  SST::VerilatorSST::VerilatorSSTBase *model = nullptr;
  SST::Interfaces::StandardMem *iface = nullptr;

  uint64_t csbBase, csbSize;
  uint64_t resetAssert, resetRelease;
  uint64_t maxWait;
  std::string prefix;

  State state = State::Reset;
  uint64_t cycles = 0;
  uint64_t issueCycle = 0;
  uint64_t issueTick = 0;     // model tick at which the current request was issued
  uint64_t rearmTick = 0;     // do not sample outputs before this model tick
  bool lastIntr = false;
  std::deque<Pending> queue;
  Pending cur{};

  uint64_t nReads = 0, nWrites = 0, nIntr = 0;

  Statistic<uint64_t> *statReads, *statWrites, *statLat, *statQWait, *statIntr;
};

} // namespace SST::NvdlaBridge

#endif
