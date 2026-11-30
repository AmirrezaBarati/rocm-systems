// Copyright (c) 2026 Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

// Dense integer WMMA factor layout and staged accumulation for packed SIMD dots.
#pragma once

#include "common/compiler.h"
#include "wmma/layout.h"

#include <cstring>
#include <stdint.h>

namespace rocjitsu::arith::RJ_ARITH_IMPL_NAMESPACE {

namespace detail {

// True when every register of one operand ends at or below the first register
// of the other, so no D store can reach a source register. The scalar early exits
// read each pointer once and never reload a pointer list as a vector.
template <int FirstRegs, int SecondRegs, int Lanes>
[[gnu::always_inline]] inline bool integer_registers_apart(uint32_t *const *first,
                                                           const uint32_t *const *second) {
  constexpr uintptr_t Span = Lanes * sizeof(uint32_t);
  const bool first_above =
      reinterpret_cast<uintptr_t>(first[0]) > reinterpret_cast<uintptr_t>(second[0]);
  const uintptr_t pivot = reinterpret_cast<uintptr_t>(first_above ? first[0] : second[0]);
  if (first_above) {
    for (int reg = 0; reg < FirstRegs; ++reg) {
      if (reinterpret_cast<uintptr_t>(first[reg]) < pivot) {
        return false;
      }
    }
    for (int reg = 0; reg < SecondRegs; ++reg) {
      if (reinterpret_cast<uintptr_t>(second[reg]) + Span > pivot) {
        return false;
      }
    }
  } else {
    for (int reg = 0; reg < SecondRegs; ++reg) {
      if (reinterpret_cast<uintptr_t>(second[reg]) < pivot) {
        return false;
      }
    }
    for (int reg = 0; reg < FirstRegs; ++reg) {
      if (reinterpret_cast<uintptr_t>(first[reg]) + Span > pivot) {
        return false;
      }
    }
  }
  return true;
}

// True when D registers are strictly ascending and pairwise disjoint, so writing
// one factor group's lane slice at a time produces the same final memory as
// ascending (reg, lane) writes.
template <int Registers, int Lanes>
[[gnu::always_inline]] inline bool integer_destinations_disjoint(uint32_t *const *d) {
  constexpr uintptr_t Span = Lanes * sizeof(uint32_t);
  uintptr_t prev = reinterpret_cast<uintptr_t>(d[0]);
  for (int reg = 1; reg < Registers; ++reg) {
    uintptr_t cur = reinterpret_cast<uintptr_t>(d[reg]);
    if (cur < prev || (cur - prev) < Span) {
      return false;
    }
    prev = cur;
  }
  return true;
}

// Return the accumulator registers to read once D may overlap C. D tied to C
// register by register, ascending and disjoint, lets each row replace only the
// lanes it has already read. Any other layout reads from a copy of C.
template <int Registers, int Lanes>
[[gnu::noinline, gnu::cold]] const uint32_t *const *
integer_accumulator_source(uint32_t *const *d, const uint32_t *const *c,
                           uint32_t (&copy)[Registers][Lanes], const uint32_t *(&rows)[Registers]) {
  constexpr uintptr_t Span = Lanes * sizeof(uint32_t);
  bool tied = true;
  for (int reg = 0; reg < Registers; ++reg) {
    tied &= d[reg] == c[reg] && (reg == 0 || reinterpret_cast<uintptr_t>(d[reg]) >=
                                                 reinterpret_cast<uintptr_t>(d[reg - 1]) + Span);
  }
  if (tied) {
    return c;
  }
  for (int reg = 0; reg < Registers; ++reg) {
    std::memcpy(copy[reg], c[reg], sizeof(copy[reg]));
    rows[reg] = copy[reg];
  }
  return rows;
}

// Cold fallback for early-store gfx11 calls where D overlaps A, B, or itself:
// pre-unpacks every factor group before the first store and visits rows in
// strictly ascending (reg, lane) destination order.
template <int Bits, int K, int Lanes, bool Rdna3, int RowsPerBlock, typename Dot>
[[gnu::noinline, gnu::cold]] void
integer_wmma_tile_aliased(const Dot &dot, uint32_t *const *d, const uint32_t *const *a,
                          const uint32_t *const *b, const uint32_t *const *acc_in) {
  using V = typename Dot::V;
  constexpr int Groups = wmma_groups<Lanes, Rdna3>();
  constexpr int LaneGroups = Lanes / 16;
  constexpr int EarlyBlock = RowsPerBlock < 16 ? RowsPerBlock : 16;
  constexpr int Chunks = 16 / Dot::width;
  constexpr int Stages = !Dot::staged_clamp ? 1 : Rdna3 ? K / (Bits == 8 ? 2 : 4) : 2;
  constexpr int Dots = K / (Stages * Dot::products);
  static_assert(16 % EarlyBlock == 0 && K % (Stages * Dot::products) == 0);

  alignas(64) uint32_t left[Groups][Stages][Dots][16];
  V right[Groups][Stages][Dots][Chunks], bias[Groups][Stages][Chunks];
  for (int group = 0; group < Groups; ++group) {
    for (int stage = 0; stage < Stages; ++stage) {
      if constexpr (Dot::biased) {
        for (V &value : bias[group][stage]) {
          value = V{};
        }
      }
      RJ_ARITH_UNROLL(8)
      for (int q = 0; q < Dots; ++q) {
        int step = q * Dot::products;
        int k = stage * (K / Stages) + step;
        int reg = k * Bits / 32;
        int lane = 16 * group;
        for (int chunk = 0; chunk < Chunks; ++chunk) {
          int col = chunk * Dot::width;
          V av = dot.unpack_a(dot.load(a[reg] + lane + col), k);
          V bv = dot.unpack_b(dot.load(b[reg] + lane + col), k);
          dot.store(left[group][stage][q] + col, av);
          right[group][stage][q][chunk] = bv;
          if constexpr (Dot::biased) {
            bias[group][stage][chunk] = dot.sum_b(bias[group][stage][chunk], bv);
          }
        }
      }
      if constexpr (Dot::biased) {
        for (V &value : bias[group][stage]) {
          value = dot.bias_correction(value);
        }
      }
    }
  }

  for (int first = 0; first < 16; first += EarlyBlock) {
    typename Dot::Accumulator acc[EarlyBlock][Chunks];
    int rows[EarlyBlock];
    for (int i = 0; i < EarlyBlock; ++i) {
      int row = first + i;
      int reg = row / LaneGroups;
      int lane = 16 * (row % LaneGroups);
      rows[i] = row;
      for (int chunk = 0; chunk < Chunks; ++chunk) {
        acc[i][chunk] = dot.accumulator(dot.load(acc_in[reg] + lane + chunk * Dot::width));
      }
    }
    for (int stage = 0; stage < Stages; ++stage) {
      V sums[EarlyBlock][Chunks];
      for (int i = 0; i < EarlyBlock; ++i) {
        int group = rows[i] % Groups;
        for (int chunk = 0; chunk < Chunks; ++chunk) {
          sums[i][chunk] = dot.start_stage(acc[i][chunk], bias[group][stage][chunk]);
        }
      }
      RJ_ARITH_UNROLL(8)
      for (int q = 0; q < Dots; ++q) {
        for (int i = 0; i < EarlyBlock; ++i) {
          int group = rows[i] % Groups;
          V av = dot.broadcast(left[group][stage][q][rows[i]]);
          for (int chunk = 0; chunk < Chunks; ++chunk) {
            sums[i][chunk] = dot.product(sums[i][chunk], av, right[group][stage][q][chunk]);
          }
        }
      }
      for (int i = 0; i < EarlyBlock; ++i) {
        for (int chunk = 0; chunk < Chunks; ++chunk) {
          dot.finish_stage(acc[i][chunk], sums[i][chunk]);
        }
      }
    }
    for (int i = 0; i < EarlyBlock; ++i) {
      int reg = rows[i] / LaneGroups;
      int lane = 16 * (rows[i] % LaneGroups);
      for (int chunk = 0; chunk < Chunks; ++chunk) {
        dot.store(d[reg] + lane + chunk * Dot::width, dot.result(acc[i][chunk]));
      }
    }
  }
}

} // namespace detail

// Evaluate a tile with validated flags. Each Dot handles the signedness and
// native product width of its packed operands. D may overlap any source VGPR:
// when D is disjoint from A/B and pairwise disjoint, each factor group unpacks
// and evaluates its own tile in registers; otherwise all groups are unpacked
// before the first store and D is written in ascending VGPR and lane order.
template <int Bits, int K, int Lanes, bool Rdna3, int RowsPerBlock, typename Dot>
void integer_wmma_tile(const Dot &dot, uint32_t *const *d, const uint32_t *const *a,
                       const uint32_t *const *b, const uint32_t *const *c) {
  using V = typename Dot::V;
  constexpr bool Early = Dot::early_store;
  constexpr int Registers = 256 / Lanes;
  constexpr int FactorRegs = K * Bits / 32;
  // Factor groups each evaluate their own tile; lane groups receive the output rows.
  constexpr int Groups = wmma_groups<Lanes, Rdna3>();
  constexpr int LaneGroups = Lanes / 16;
  constexpr int Rows = 16 / Groups;
  constexpr int Block = RowsPerBlock < Rows ? RowsPerBlock : Rows;
  constexpr int Chunks = 16 / Dot::width;
  constexpr int Stages = !Dot::staged_clamp ? 1 : Rdna3 ? K / (Bits == 8 ? 2 : 4) : 2;
  constexpr int Dots = K / (Stages * Dot::products);
  static_assert(Rows % Block == 0 && K % (Stages * Dot::products) == 0);
  static_assert(Early || Chunks == 1);

  // Copy C only when an early D store could change an accumulator still to be read.
  alignas(64) uint32_t c_copy[Early ? Registers : 1][Lanes];
  const uint32_t *c_rows[Registers];
  const uint32_t *const *acc_in = c;
  if constexpr (Early) {
    if (!detail::integer_registers_apart<Registers, Registers, Lanes>(d, c)) [[unlikely]] {
      acc_in = detail::integer_accumulator_source<Registers, Lanes>(d, c, c_copy, c_rows);
    }
    if constexpr (Groups > 1) {
      if (!detail::integer_destinations_disjoint<Registers, Lanes>(d) ||
          !detail::integer_registers_apart<Registers, FactorRegs, Lanes>(d, a) ||
          !detail::integer_registers_apart<Registers, FactorRegs, Lanes>(d, b)) [[unlikely]] {
        detail::integer_wmma_tile_aliased<Bits, K, Lanes, Rdna3, RowsPerBlock>(dot, d, a, b,
                                                                               acc_in);
        return;
      }
    }
  }

  // Unpack and evaluate one factor group at a time so decoded B stays in
  // registers rather than spilling a [Groups] stack array. Late stores defer
  // all D writes until every group finishes; early stores on gfx11 have
  // already verified D is pairwise disjoint and apart from A/B.
  V late[Early ? 1 : 16];
  for (int group = 0; group < Groups; ++group) {
    alignas(64) uint32_t left[Stages][Dots][16];
    V right[Stages][Dots][Chunks], bias[Stages][Chunks];
    for (int stage = 0; stage < Stages; ++stage) {
      if constexpr (Dot::biased) {
        for (V &value : bias[stage]) {
          value = V{};
        }
      }
      RJ_ARITH_UNROLL(8)
      for (int q = 0; q < Dots; ++q) {
        int step = q * Dot::products;
        int k = Rdna3               ? stage * (K / Stages) + step
                : Dot::staged_clamp ? wmma_gfx12_integer_stage_k(stage, step)
                                    : step;
        int local = Rdna3 ? k : wmma_gfx12_packed_local(k);
        int reg = local * Bits / 32;
        int lane = 16 * (Rdna3 ? group : (k / 8) % 2);
        for (int chunk = 0; chunk < Chunks; ++chunk) {
          int col = chunk * Dot::width;
          V av = dot.unpack_a(dot.load(a[reg] + lane + col), local);
          V bv = dot.unpack_b(dot.load(b[reg] + lane + col), local);
          dot.store(left[stage][q] + col, av);
          right[stage][q][chunk] = bv;
          if constexpr (Dot::biased) {
            bias[stage][chunk] = dot.sum_b(bias[stage][chunk], bv);
          }
        }
      }
      if constexpr (Dot::biased) {
        for (V &value : bias[stage]) {
          value = dot.bias_correction(value);
        }
      }
    }

    for (int first = 0; first < Rows; first += Block) {
      typename Dot::Accumulator acc[Block][Chunks];
      int rows[Block];
      for (int i = 0; i < Block; ++i) {
        int slot = first + i;
        int row =
            Rdna3 || !Early ? wmma_group_row<Lanes, Rdna3>(slot, group) : slot / 2 + 8 * (slot % 2);
        int reg = Rdna3 ? row / LaneGroups : row % 8;
        int lane = 16 * (Rdna3 ? row % LaneGroups : row / 8);
        rows[i] = row;
        for (int chunk = 0; chunk < Chunks; ++chunk) {
          acc[i][chunk] = dot.accumulator(dot.load(acc_in[reg] + lane + chunk * Dot::width));
        }
      }
      for (int stage = 0; stage < Stages; ++stage) {
        V sums[Block][Chunks];
        for (int i = 0; i < Block; ++i) {
          for (int chunk = 0; chunk < Chunks; ++chunk) {
            sums[i][chunk] = dot.start_stage(acc[i][chunk], bias[stage][chunk]);
          }
        }
        RJ_ARITH_UNROLL(8)
        for (int q = 0; q < Dots; ++q) {
          for (int i = 0; i < Block; ++i) {
            V av = dot.broadcast(left[stage][q][rows[i]]);
            for (int chunk = 0; chunk < Chunks; ++chunk) {
              sums[i][chunk] = dot.product(sums[i][chunk], av, right[stage][q][chunk]);
            }
          }
        }
        for (int i = 0; i < Block; ++i) {
          for (int chunk = 0; chunk < Chunks; ++chunk) {
            dot.finish_stage(acc[i][chunk], sums[i][chunk]);
          }
        }
      }
      for (int i = 0; i < Block; ++i) {
        if constexpr (Early) {
          int reg = Rdna3 ? rows[i] / LaneGroups : rows[i] % 8;
          int lane = 16 * (Rdna3 ? rows[i] % LaneGroups : rows[i] / 8);
          for (int chunk = 0; chunk < Chunks; ++chunk) {
            dot.store(d[reg] + lane + chunk * Dot::width, dot.result(acc[i][chunk]));
          }
        } else {
          late[rows[i]] = dot.result(acc[i][0]);
        }
      }
    }
  }
  if constexpr (!Early) {
    for (int reg = 0; reg < Registers; ++reg) {
      for (int group = 0; group < LaneGroups; ++group) {
        int row = Rdna3 ? reg * LaneGroups + group : reg + 8 * group;
        dot.store(d[reg] + 16 * group, late[row]);
      }
    }
  }
}

} // namespace rocjitsu::arith::RJ_ARITH_IMPL_NAMESPACE
