
#ifndef CPU_H
#define CPU_H

#include <iostream>
#include <algorithm>
#include <unordered_map>
#include <set>

#include <stdint.h>
#include <stdbool.h>

#include "statehandler.h"

typedef uint8_t (*CpuReadHandler)(void* mem, uint32_t adr);
typedef void (*CpuWriteHandler)(void* mem, uint32_t adr, uint8_t val);
typedef void (*CpuIdleHandler)(void* mem, bool waiting);
typedef uint32_t (*RomMappingHandler)(uint32_t pc);

typedef struct Cpu Cpu;
typedef struct CodeBlock CodeBlock;

struct Cpu {
  // tracer
  std::set<CodeBlock> WRAM_code; // idk I didn't want to check all the `code` related-code
  std::unordered_map<uint32_t, CodeBlock> code;
  std::unordered_map<uint32_t, CodeBlock> addrlist;
  RomMappingHandler map;
  uint32_t abs;
  // reference to memory handler, pointers to read/write/idle handlers
  void* mem;
  CpuReadHandler read;
  CpuWriteHandler write;
  CpuIdleHandler idle;
  // registers
  uint16_t a;
  uint16_t x;
  uint16_t y;
  uint16_t sp;
  uint16_t pc;
  uint16_t dp; // direct page (D)
  uint8_t k; // program bank (PB)
  uint8_t db; // data bank (B)
  // flags
  bool c;
  bool z;
  bool v;
  bool n;
  bool i;
  bool d;
  bool xf;
  bool mf;
  bool e;
  // power state (WAI/STP)
  bool waiting;
  bool stopped;
  // interrupts
  bool irqWanted;
  bool nmiWanted;
  bool intWanted;
  bool resetWanted;
};

typedef struct CodeBlock {
  bool m;
  bool x;
  uint8_t k;
  int type;
  uint32_t pc;
  uint32_t ins;
  bool operator<(const CodeBlock& other) const {
    if (pc != other.pc) return pc < other.pc;
    if (ins != other.ins) return ins < other.ins;
    if (m != other.m) return m < other.m;
    if (x != other.x) return x < other.x;
    return type < other.type;
  }
} CodeBlock;

Cpu* cpu_init(void* mem, CpuReadHandler read, CpuWriteHandler write, CpuIdleHandler idle);
uint8_t cpu_read(Cpu* cpu, uint32_t adr); // please I swear making it global wont crash it :(
void cpu_free(Cpu* cpu);
void cpu_reset(Cpu* cpu, bool hard);
void cpu_handleState(Cpu* cpu, StateHandler* sh);
void cpu_runOpcode(Cpu* cpu);
void cpu_nmi(Cpu* cpu);
void cpu_setIrq(Cpu* cpu, bool state);

#endif
