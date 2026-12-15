//
// Copyright (C) 2026 Tactical Computing Laboratories, LLC
// All Rights Reserved
// contact@tactcomplabs.com
//
// See LICENSE.txt in the top level directory for licensing details
//
// PicoMemBridge.h
//
// Hosts a Verilator-generated picorv32 (the Direct VerilatorSST model, in
// slot "model") and bridges its native memory interface
// (mem_valid/mem_ready/mem_addr/mem_wdata/mem_wstrb/mem_rdata) onto an SST
// StandardMem interface (slot "memory").  Every instruction fetch, load and
// store that is not to the bridge's local MMIO page becomes a StandardMem
// request, so in a chiplet model it crosses the die-to-die network.
//
// MMIO page (mmio_base, local to the bridge, never sent to memory):
//   +0x0  W  putchar (low byte)
//   +0x4  W  exit(code): the bridge reports and lets the simulation end
//   +0x8  R  sysinfo: bit 0 = standalone
//

#ifndef _PICOMEMBRIDGE_H_
#define _PICOMEMBRIDGE_H_

#include "SST.h"
#include "verilatorSSTAPI.h"

#include <cstdint>
#include <string>
#include <vector>

namespace SST::PicoBridge {
using SST::Statistics::Statistic;

class PicoMemBridge : public SST::Component {
public:
  SST_ELI_REGISTER_COMPONENT(PicoMemBridge, "picobridge", "PicoMemBridge",
                             SST_ELI_ELEMENT_VERSION(1, 0, 0),
                             "picorv32 (VerilatorSST Direct model) to StandardMem bridge",
                             COMPONENT_CATEGORY_PROCESSOR)

  SST_ELI_DOCUMENT_PARAMS(
    {"verbose",      "Output verbosity (1: requests, 2: + bus FSM)", "0"},
    {"clock",        "Bridge clock; use the model's clockFreq", "1GHz"},
    {"program",      "RV32 ELF loaded into memory during init", ""},
    {"reset_cycles", "Cycles resetn is held low after time 0", "8"},
    {"mmio_base",    "Base of the bridge-local MMIO page (4 KiB)", "0x10000000"},
    {"standalone",   "Value of sysinfo bit 0 (no OCA die)", "0"},
    {"max_cycles",   "Watchdog: end with FAIL after this many cycles (0 = off)", "0"},
    {"console_prefix", "Prefix for each line the program prints", "[pico] "},
  )

  SST_ELI_DOCUMENT_STATISTICS(
    {"fetches",     "Instruction fetches sent to memory", "count", 1},
    {"loads",       "Data loads sent to memory", "count", 1},
    {"stores",      "Stores sent to memory", "count", 1},
    {"mmio",        "Accesses to the local MMIO page", "count", 1},
    {"stall_cycles","Cycles with a memory request outstanding", "cycles", 1},
    {"mem_latency", "Memory request round-trip latency", "cycles", 1},
  )

  SST_ELI_DOCUMENT_SUBCOMPONENT_SLOTS(
    {"model",  "Verilated picorv32 (Direct build)", "SST::VerilatorSST::VerilatorSSTBase"},
    {"memory", "Memory interface", "SST::Interfaces::StandardMem"},
  )

  PicoMemBridge(SST::ComponentId_t id, const SST::Params &params);
  ~PicoMemBridge() override = default;

  void init(unsigned int phase) override;
  void setup() override;
  void finish() override;

private:
  enum class State { Reset, Idle, Wait, Done };

  bool clock(SST::Cycle_t cycle);
  void handleMem(SST::Interfaces::StandardMem::Request *req);

  void loadElf();
  void complete(uint32_t rdata);
  void doMMIO(uint32_t addr, uint32_t wstrb, uint32_t wdata);
  void finishRun(const char *why, int code);

  uint32_t rd32(const char *port);
  bool rd1(const char *port) { return rd32(port) & 1; }
  void wr32(const char *port, uint32_t v);

  SST::Output out;
  SST::VerilatorSST::VerilatorSSTBase *model = nullptr;
  SST::Interfaces::StandardMem *iface = nullptr;

  std::string program;
  uint64_t resetCycles;
  uint32_t mmioBase;
  uint32_t standalone;
  uint64_t maxCycles;
  std::string prefix;

  State state = State::Reset;
  uint64_t cycles = 0;
  uint64_t issueCycle = 0;
  uint64_t rearmTick = 0;     // do not sample mem_valid before this model tick
  uint32_t curAddr = 0;
  uint32_t curWstrb = 0;
  bool curInstr = false;
  SST::Interfaces::StandardMem::Request::id_t curId = 0;

  std::string line;           // console line buffer
  bool exited = false;
  int exitCode = -1;
  std::string result = "RUNNING";

  Statistic<uint64_t> *statFetch, *statLoad, *statStore, *statMMIO,
      *statStall, *statLat;
};

} // namespace SST::PicoBridge

#endif
