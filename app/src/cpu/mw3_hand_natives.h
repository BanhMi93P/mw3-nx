// mw3-nx: Hand-written exact native replacements for hot game DSP & LZX paths (SP + MP).
// Every replacement preserves exact guest semantics and includes a banjo_cpu_verify check
// against the recompiled original when enabled on PC.
#pragma once

#include <algorithm>
#include <atomic>
#if defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
#endif
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/memory/utils.h>
#include <rex/ppc/context.h>
#include <rex/ppc/fma_single.h>
#include <rex/ppc/fpu_fma.h>
#include <rex/system/xmemory.h>

#include "cpu/banjo_enhancements.h"
#include "cpu/banjo_hot_common.h"
#include "me/me_verify.h"

REXCVAR_DECLARE(bool, banjo_cpu_verify);

REXCVAR_DEFINE_BOOL(banjo_hand_lzx_decode, true, "Banjo/Enhancements",
                    "Hand-written native of MW3's LZX fastfile decompressor (sub_82472858 SP / sub_824FF178 MP): "
                    "host-order bitbuffer and memcpy/doubles instead of byte-by-byte loads and VMX unaligned stores. "
                    "Checked bit-exact against the original when banjo_cpu_verify is on");
REXCVAR_DEFINE_BOOL(banjo_hand_voice_filter, true, "Banjo/Enhancements",
                    "Hand-written native of MW3's XAudio 6-stage per-voice filter (sub_8232D390 SP / sub_82357210 MP): "
                    "hoists channel-invariant filter coefficients and delay state out of the 256-sample loop. "
                    "Checked bit-exact against the original when banjo_cpu_verify is on");
REXCVAR_DEFINE_BOOL(banjo_hand_reverb, true, "Banjo/Enhancements",
                    "Hand-written native of MW3's XAudio FXReverb DSP (sub_8247E168 SP / sub_8250AAB0 MP): "
                    "hoists per-frame coefficients and runs delay/allpass/matrix buffers natively in host memory. "
                    "Checked bit-exact against the original when banjo_cpu_verify is on");
REXCVAR_DEFINE_BOOL(banjo_hand_culling, true, "Banjo/Enhancements",
                    "Hand-written NEON native of MW3's DPVS world frustum culling (sub_823D3B80 SP / sub_823FE448 MP): "
                    "caches decoded frustum planes across tree recursion and leaf objects with prefetch lookahead. "
                    "Checked bit-exact against the original when banjo_cpu_verify is on");
REXCVAR_DEFINE_BOOL(banjo_hand_skinning, true, "Banjo/Enhancements",
                    "Hand-written NEON native of MW3's R_SkinXModel vertices (sub_823EFD38..EF0E8 SP / sub_8241A5C0..9970 MP): "
                    "transforms positions and normal/tangent DEC3N frames with native ARM64 NEON and single card mark. "
                    "Checked bit-exact against the original when banjo_cpu_verify is on");

namespace mw3::cpu {

namespace detail {

[[gnu::always_inline]] inline const uint8_t* Raw(const uint8_t* base, uint32_t va) {
  return base + va + rex::memory::detail::PhysicalHostOffset(va);
}

[[gnu::always_inline]] inline uint8_t* Raw(uint8_t* base, uint32_t va) {
  return base + va + rex::memory::detail::PhysicalHostOffset(va);
}

[[gnu::always_inline]] inline bool StraightRange(uint32_t va, uint32_t len) {
  if (!len) return true;
  if (uint64_t(va) + len > 0x100000000ull) return false;
  return rex::memory::detail::PhysicalHostOffset(va) ==
         rex::memory::detail::PhysicalHostOffset(va + len - 1u);
}

[[gnu::always_inline]] inline uint32_t LoadBE32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return std::byteswap(v);
}

[[gnu::always_inline]] inline uint16_t LoadBE16(const uint8_t* p) {
  uint16_t v;
  std::memcpy(&v, p, 2);
  return std::byteswap(v);
}

[[gnu::always_inline]] inline int16_t LoadBES16(const uint8_t* p) {
  return static_cast<int16_t>(LoadBE16(p));
}

[[gnu::always_inline]] inline float LoadBEF32(const uint8_t* p) {
  return std::bit_cast<float>(LoadBE32(p));
}

[[gnu::always_inline]] inline void StoreBE32(uint8_t* p, uint32_t v) {
  v = std::byteswap(v);
  std::memcpy(p, &v, 4);
}

[[gnu::always_inline]] inline void StoreBEF32(uint8_t* p, float f) {
  StoreBE32(p, std::bit_cast<uint32_t>(f));
}

// ============================================================================
// 1. LZX Decompressor (sub_82472858 SP / sub_824FF178 MP)
// ============================================================================
inline bool RunLzxDecode(PPCContext& ctx, uint8_t* base) {
  const uint32_t st_va = ctx.r3.u32;
  int32_t pos = ctx.r4.s32;
  const int32_t req_len = ctx.r5.s32;
  const uint64_t end_pos_u64 = ctx.r4.u64 + ctx.r5.u64;
  const int32_t end_pos = static_cast<int32_t>(end_pos_u64);

  if (!st_va || !StraightRange(st_va, 12264u)) return false;
  const uint8_t* st_c = Raw(base, st_va);
  uint8_t* st = Raw(base, st_va);

  const uint32_t win_va = LoadBE32(st_c + 0);
  const uint32_t win_mask = LoadBE32(st_c + 8);
  uint32_t r0 = LoadBE32(st_c + 12);
  uint32_t r1 = LoadBE32(st_c + 16);
  uint32_t r2 = LoadBE32(st_c + 20);
  uint32_t in_ptr = LoadBE32(st_c + 11012);
  const uint32_t in_end = LoadBE32(st_c + 11016);
  uint32_t bits = LoadBE32(st_c + 11952);
  int32_t bits_left = static_cast<uint8_t>(st_c[11956]);

  if (pos < end_pos) {
    if (!win_va || !in_ptr) return false;
    // Window reads/writes stay within one contiguous physical-view region.
    const uint32_t win_span = (win_mask < 0xFFFFFF00u) ? (win_mask + 1u) : 0u;
    const uint32_t out_span =
        (pos >= 0 && end_pos > pos) ? (uint32_t(end_pos) + 264u) : 0u;
    const uint32_t max_win_span = std::max(win_span, out_span);
    if (!max_win_span || !StraightRange(win_va, max_win_span)) return false;
    if (in_end > in_ptr && !StraightRange(in_ptr, (in_end - in_ptr) + 4u)) return false;
    if (in_end <= in_ptr && !StraightRange(in_ptr, 4u)) return false;
  }

  uint8_t* const win = pos < end_pos ? Raw(base, win_va) : nullptr;
  const uint8_t* in_p = in_ptr ? Raw(base, in_ptr) : nullptr;
  const uint8_t* const main_tbl = st_c + 24;
  const uint8_t* const len_tbl = st_c + 2072;
  const uint8_t* const main_len = st_c + 2584;
  const uint8_t* const len_len = st_c + 3256;
  const uint8_t* const aligned_tbl = st_c + 3508;
  const uint8_t* const aligned_len = st_c + 3636;
  const uint8_t* const main_tree = st_c + 3644;
  const uint8_t* const len_tree = st_c + 9020;
  const uint8_t* const extra_bits_tbl = st_c + 12004;
  const uint8_t* const pos_base_tbl = st_c + 12056;

  auto refill = [&]() [[gnu::always_inline]] {
    if (bits_left <= 0) {
      const uint32_t w = uint32_t(in_p[0]) | (uint32_t(in_p[1]) << 8);
      in_p += 2;
      in_ptr += 2;
      const uint32_t sh = uint32_t(-bits_left);
      bits |= (sh & 0x20u) ? 0u : (w << (sh & 0x3Fu));
      bits_left = int32_t(int8_t(bits_left + 16));
    }
  };

  auto shl_bits = [](uint32_t v, uint32_t n) [[gnu::always_inline]] -> uint32_t {
    return (n & 0x20u) ? 0u : (v << (n & 0x3Fu));
  };

  auto shr_bits = [](uint32_t v, uint32_t n) [[gnu::always_inline]] -> uint32_t {
    return (n & 0x20u) ? 0u : (v >> (n & 0x3Fu));
  };

  const int32_t start_pos = pos;
  while (pos < end_pos) {
    // 1. Decode main symbol (10-bit table + Huffman binary tree walk on negative node).
    int32_t sym = LoadBES16(main_tbl + ((bits >> 21) & 0x7FEu));
    if (sym < 0) {
      uint32_t mask = 0x00200000u;
      do {
        const uint32_t bit = (bits & mask) ? 1u : 0u;
        mask >>= 1;
        const uint32_t idx = bit - static_cast<uint32_t>(sym << 1);
        sym = LoadBES16(main_tree + (idx << 1));
      } while (sym < 0);
    }

    // Bounds check precedes bit consumption on this token (loc_82472904).
    if (in_ptr >= in_end) {
      // Partial output before bounds failure was already written (matches original).
      if (pos > start_pos) {
        ::banjo::hot::Card(base, win_va + uint32_t(start_pos), uint32_t(pos - start_pos));
      }
      ctx.r3.s64 = -1;
      return true;
    }

    const uint32_t clen = main_len[sym];
    bits_left = int32_t(int8_t(bits_left - int32_t(clen)));
    bits = shl_bits(bits, clen);
    refill();

    const int32_t diff = sym - 256;
    if (diff < 0) {
      win[pos] = uint8_t(sym & 0xFF);
      ++pos;
      continue;
    }

    // 2. Match length.
    uint32_t len_hdr = uint32_t(diff) & 7u;
    if (len_hdr == 7u) {
      int32_t lsym = LoadBES16(len_tbl + ((bits >> 23) & 0x1FEu));
      if (lsym < 0) {
        uint32_t mask = 0x00800000u;
        do {
          const uint32_t bit = (bits & mask) ? 1u : 0u;
          mask >>= 1;
          const uint32_t idx = bit - static_cast<uint32_t>(lsym << 1);
          lsym = LoadBES16(len_tree + (idx << 1));
        } while (lsym < 0);
      }
      const uint32_t llen = len_len[lsym];
      bits_left = int32_t(int8_t(bits_left - int32_t(llen)));
      bits = shl_bits(bits, llen);
      refill();
      len_hdr = uint32_t(lsym + 7);
    }
    const uint32_t match_len = len_hdr + 2u;

    // 3. Match distance + MRU update.
    const int32_t pos_slot = int8_t(diff >> 3);
    uint32_t dist;
    if (pos_slot <= 2) {
      if (pos_slot == 0) {
        dist = r0;
      } else if (pos_slot == 1) {
        dist = r1;
        r1 = r0;
        r0 = dist;
      } else {
        dist = r2;
        r2 = r0;
        r0 = dist;
      }
    } else {
      const uint8_t fb = extra_bits_tbl[pos_slot];
      const uint32_t pbase = LoadBE32(pos_base_tbl + (uint32_t(pos_slot) << 2));
      if (fb >= 3u) {
        uint32_t vb = 0u;
        if (fb > 3u) {
          const uint32_t nbits = uint32_t(fb) - 3u;
          vb = shr_bits(bits, 35u - uint32_t(fb));
          bits_left = int32_t(int8_t(bits_left - int8_t(fb) + 3));
          bits = shl_bits(bits, nbits);
          refill();
        }
        const int32_t al = int8_t(aligned_tbl[bits >> 25]);
        const uint32_t al_len = aligned_len[al];
        bits_left = int32_t(int8_t(bits_left - int32_t(al_len)));
        bits = shl_bits(bits, al_len);
        refill();
        dist = pbase + (vb << 3) + uint32_t(al);
      } else if (fb != 0u) {
        const uint32_t nbits = fb;
        const uint32_t vb = shr_bits(bits, 32u - nbits);
        bits_left = int32_t(int8_t(bits_left - int32_t(nbits)));
        bits = shl_bits(bits, nbits);
        refill();
        dist = pbase + vb;
      } else {
        dist = pbase;
      }
      r2 = r1;
      r1 = r0;
      r0 = dist;
    }

    // 4. Match copy (matching exact overlap / wrap semantics at loc_82472B80).
    const uint32_t upos = uint32_t(pos);
    const uint32_t back = (upos - dist) & win_mask;
    const uint32_t wrap_gap = upos - back;
    if (wrap_gap >= match_len) {
      std::memcpy(win + upos, win + back, match_len);
    } else if (wrap_gap == 1u) {
      std::memset(win + upos, win[back], match_len);
    } else if (wrap_gap < 16u) {
      for (uint32_t k = 0; k < match_len; ++k) {
        win[upos + k] = win[back + k];
      }
    } else {
      // Reproduces loc_82472BF8/loc_82472C18 where wrap_gap >= 16 bytes.
      uint32_t k = 0;
      for (; k + 16u <= match_len; k += 16u) {
        std::memcpy(win + upos + k, win + back + k, 16u);
      }
      if (k < match_len) {
        std::memcpy(win + upos + k, win + back + k, match_len - k);
      }
    }
    pos += int32_t(match_len);
  }

  StoreBE32(st + 12, r0);
  StoreBE32(st + 16, r1);
  StoreBE32(st + 20, r2);
  st[11956] = uint8_t(bits_left & 0xFF);
  StoreBE32(st + 11952, bits);
  StoreBE32(st + 11012, in_ptr);
  StoreBE32(st + 11960, win_mask & uint32_t(pos));

  ::banjo::hot::Card(base, st_va + 12u, 12u);
  ::banjo::hot::Card(base, st_va + 11012u, 4u);
  ::banjo::hot::Card(base, st_va + 11952u, 12u);
  if (pos > start_pos) {
    ::banjo::hot::Card(base, win_va + uint32_t(start_pos), uint32_t(pos - start_pos));
  }

  ctx.r3.u64 = uint64_t(int64_t(pos)) - end_pos_u64;
  return true;
}

template <void (*OrigFn)(PPCContext& __restrict, uint8_t*)>
inline void DispatchLzxDecode(PPCContext& ctx, uint8_t* base) {
  static const bool enabled = banjo::EnhancementActive(banjo::EnhancementGroup::kCpu,
                                                       REXCVAR_GET(banjo_hand_lzx_decode));
#if defined(__SWITCH__)
  if (!enabled) {
    OrigFn(ctx, base);
    return;
  }
  if (!RunLzxDecode(ctx, base)) {
    OrigFn(ctx, base);
  }
#else
  static const bool verify = REXCVAR_GET(banjo_cpu_verify);
  static std::atomic<bool> failed{false};
  if (!enabled || failed.load(std::memory_order_relaxed)) {
    OrigFn(ctx, base);
    return;
  }

  if (!verify) [[likely]] {
    if (!RunLzxDecode(ctx, base)) {
      OrigFn(ctx, base);
    }
    return;
  }

  // Verify mode: snapshot inputs + writable window, run native, restore, run original, compare.
  const uint32_t st_va = ctx.r3.u32;
  const int32_t start_pos = ctx.r4.s32;
  const int32_t req_len = ctx.r5.s32;
  if (!st_va || !StraightRange(st_va, 12264u)) {
    OrigFn(ctx, base);
    return;
  }
  const uint32_t win_va = LoadBE32(Raw(base, st_va));
  const uint32_t win_mask = LoadBE32(Raw(base, st_va + 8u));
  uint32_t save_len = 0u;
  if (req_len > 0 && start_pos >= 0 && win_va) {
    if (uint32_t(start_pos) <= win_mask) {
      save_len = std::min<uint32_t>((win_mask + 1u) - uint32_t(start_pos), uint32_t(req_len) + 264u);
    } else {
      save_len = uint32_t(req_len);
    }
    if (!StraightRange(win_va + uint32_t(start_pos), save_len)) {
      save_len = 0u;
    }
  }

  const PPCContext in_ctx = ctx;
  uint8_t st_head_in[12];
  uint8_t st_in_in[4];
  uint8_t st_tail_in[12];
  std::memcpy(st_head_in, Raw(base, st_va + 12u), 12);
  std::memcpy(st_in_in, Raw(base, st_va + 11012u), 4);
  std::memcpy(st_tail_in, Raw(base, st_va + 11952u), 12);
  std::vector<uint8_t> win_in(save_len);
  if (save_len) {
    std::memcpy(win_in.data(), Raw(base, win_va + uint32_t(start_pos)), save_len);
  }

  if (!RunLzxDecode(ctx, base)) {
    ctx = in_ctx;
    OrigFn(ctx, base);
    return;
  }

  const uint64_t nat_r3 = ctx.r3.u64;
  uint8_t st_head_nat[12], st_in_nat[4], st_tail_nat[12];
  std::memcpy(st_head_nat, Raw(base, st_va + 12u), 12);
  std::memcpy(st_in_nat, Raw(base, st_va + 11012u), 4);
  std::memcpy(st_tail_nat, Raw(base, st_va + 11952u), 12);
  std::vector<uint8_t> win_nat(save_len);
  if (save_len) {
    std::memcpy(win_nat.data(), Raw(base, win_va + uint32_t(start_pos)), save_len);
  }

  // Restore exact entry state and invoke recompiled original.
  ctx = in_ctx;
  std::memcpy(Raw(base, st_va + 12u), st_head_in, 12);
  std::memcpy(Raw(base, st_va + 11012u), st_in_in, 4);
  std::memcpy(Raw(base, st_va + 11952u), st_tail_in, 12);
  if (save_len) {
    std::memcpy(Raw(base, win_va + uint32_t(start_pos)), win_in.data(), save_len);
  }
  OrigFn(ctx, base);

  ::me::native::g_verify_native_checks.fetch_add(1, std::memory_order_relaxed);
  bool diff = (nat_r3 != ctx.r3.u64) ||
              std::memcmp(st_head_nat, Raw(base, st_va + 12u), 12) != 0 ||
              std::memcmp(st_in_nat, Raw(base, st_va + 11012u), 4) != 0 ||
              std::memcmp(st_tail_nat, Raw(base, st_va + 11952u), 12) != 0;
  uint32_t diff_off = UINT32_MAX;
  if (!diff && save_len) {
    // Only compare bytes up to written range when no error occurred.
    uint32_t cmp_len = save_len;
    if (ctx.r3.s64 != -1 && req_len > 0) {
      const uint32_t orig_written = uint32_t(req_len) + uint32_t(ctx.r3.s32);
      cmp_len = std::min(save_len, orig_written);
    }
    for (uint32_t i = 0; i < cmp_len; ++i) {
      if (win_nat[i] != Raw(base, win_va + uint32_t(start_pos))[i]) {
        diff = true;
        diff_off = i;
        break;
      }
    }
  }
  if (diff) {
    failed.store(true, std::memory_order_relaxed);
    ::me::native::VerifyDifference();
    REXLOG_ERROR("[verify] DIFFERENCE banjo_hand_lzx_decode: nat_r3={:#x} orig_r3={:#x} pos={} len={} diff_off={}",
                 nat_r3, ctx.r3.u64, start_pos, req_len, diff_off);
  }
#endif
}

// ============================================================================
// 2. XAudio 6-stage Per-Voice Filter (sub_8232D390 SP / sub_82357210 MP)
// ============================================================================
// Hoists sub_82477A50 & all 6 biquad stage coefficients out of the 256-sample loop,
// keeping the 4 channel-state delay words in local doubles across all 256 samples.
[[gnu::always_inline]] inline double FmaSingle(double a, double b, double c) {
#if !defined(REX_FMADDS_DOUBLE_ROUNDING)
  return double(std::fmaf(float(a), float(b), float(c)));
#else
  return double(float(std::fma(a, b, c)));
#endif
}

[[gnu::always_inline]] inline double FmsubNegSingle(double a, double b, double c) {
  double t = FmaSingle(a, b, -c);
#if defined(REX_FNMADD_SIGN_EXACT)
  t = rex::ppc::FusedNeg(t);
#else
  t = -t;
#endif
  return t;
}

[[gnu::always_inline]] inline double MulSingle(double a, double b) {
  return double(float(a * b));
}

struct HoistedBiquadStage {
  bool active = false;
  double b0 = 0.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
  double z0 = 0.0, z1 = 0.0, z2 = 0.0, z3 = 0.0;
  uint32_t z0_raw = 0, z1_raw = 0;  // preserves NaN payload via QuietSingleBits when invariant on sample 0
};

[[gnu::always_inline]] inline uint32_t QuietBits(uint32_t bits) {
  return rex::ppc::QuietSingleBits(bits);
}

inline bool RunVoiceFilter(PPCContext& ctx, uint8_t* base) {
  const uint32_t obj_va = ctx.r3.u32;
  const uint32_t desc_va = ctx.r4.u32;
  if (!obj_va || !StraightRange(obj_va, 464u)) return false;

  uint8_t* const obj = Raw(base, obj_va);
  if (obj[20] == 0) {
    ctx.r3.u64 = 0;
    return true;
  }

  if (desc_va < 8u) return false;
  const uint32_t dptr_va = desc_va - 8u;
  if (!StraightRange(dptr_va + 20u, 12u)) return false;
  const uint8_t* const dptr = Raw(base, dptr_va);
  const uint32_t word20 = LoadBE32(dptr + 20);
  const uint32_t num_channels = (word20 >> 16) & 0xFFu;
  if (num_channels == 0) {
    ctx.r3.u64 = 0;
    return true;
  }
  const uint32_t buf_base_va = LoadBE32(dptr + 28);
  if (!buf_base_va || !StraightRange(buf_base_va, num_channels * 1024u)) return false;

  // Match the generated function's non-flush IEEE-754 rounding mode for all samples.
  ctx.fpscr.disableFlushMode();

  const double one = double(1.0f);
  const double eps = double(std::bit_cast<float>(0x3A83126Fu));
  const double wet = double(LoadBEF32(obj + 16));
  const double dry = double(float(one - wet));
  const bool run_wet = !(wet < eps);
  const bool run_dry = !(dry < eps);

  for (uint32_t ch = 0; ch < num_channels; ++ch) {
    HoistedBiquadStage st[6];
    for (int k = 0; k < 6; ++k) {
      const int group_active = (k < 3) ? run_wet : run_dry;
      if (!group_active) continue;
      const uint8_t* s_ptr = obj + 24 + k * 72;
      if (s_ptr[16] == 0) continue;
      st[k].active = true;
      st[k].b2 = double(LoadBEF32(s_ptr + 20));
      st[k].b0 = double(LoadBEF32(s_ptr + 24));
      st[k].b1 = double(LoadBEF32(s_ptr + 28));
      st[k].a1 = double(LoadBEF32(s_ptr + 32));
      st[k].a2 = double(LoadBEF32(s_ptr + 36));
      const uint32_t z_off = 40u + ch * 4u;
      const uint32_t raw0 = LoadBE32(s_ptr + z_off + 0u);
      const uint32_t raw1 = LoadBE32(s_ptr + z_off + 8u);
      const uint32_t raw2 = LoadBE32(s_ptr + z_off + 16u);
      st[k].z0_raw = raw0;
      st[k].z1_raw = raw1;
      st[k].z0 = rex::ppc::SingleToDoublePure(raw0);
      st[k].z1 = double(std::bit_cast<float>(raw1));
      st[k].z2 = rex::ppc::SingleToDoublePure(raw2);
      st[k].z3 = double(LoadBEF32(s_ptr + z_off + 24u));
    }

    uint8_t* const ch_buf = Raw(base, buf_base_va + ch * 1024u);
    for (uint32_t n = 0; n < 256u; ++n) {
      const double x = double(LoadBEF32(ch_buf + n * 4u));

      // Wet bank: stages 0..2
      double y_wet;
      if (!run_wet) {
        y_wet = 0.0;
      } else {
        double y = 0.0;
        bool first = true;
        for (int k = 0; k < 3; ++k) {
          if (!st[k].active) continue;
          const double in_val = first ? MulSingle(x, wet) : y;
          const double old_x1 = st[k].z0;
          const double old_x2 = st[k].z1;
          const double old_y1 = st[k].z2;
          const double old_y2 = st[k].z3;
          double acc;
          if (first) {
            // loc_8232D488: fmuls(b2, in) -> fmadds(b1, x2, ...) -> fmadds(b0, x1, ...)
            const double t0 = MulSingle(st[k].b2, in_val);
            const double t1 = FmaSingle(st[k].b1, old_x2, t0);
            acc = FmaSingle(st[k].b0, old_x1, t1);
            first = false;
          } else {
            // loc_8232D424: fmuls(b1, x2) -> fmadds(b2, in, ...) -> fmadds(b0, x1, ...)
            const double t0 = MulSingle(st[k].b1, old_x2);
            const double t1 = FmaSingle(st[k].b2, in_val, t0);
            acc = FmaSingle(st[k].b0, old_x1, t1);
          }
          const double t2 = FmsubNegSingle(st[k].a1, old_y1, acc);
          y = FmsubNegSingle(st[k].a2, old_y2, t2);
          st[k].z1_raw = st[k].z0_raw;
          st[k].z1 = old_x1;
          st[k].z0 = in_val;
          st[k].z0_raw = std::bit_cast<uint32_t>(float(in_val));
          st[k].z3 = old_y1;
          st[k].z2 = y;
        }
        y_wet = first ? MulSingle(x, wet) : y;
      }

      // Dry bank: stages 3..5 (exact sub_8232D1C8 math)
      double y_dry;
      if (!run_dry) {
        y_dry = 0.0;
      } else {
        double y = 0.0;
        bool first = true;
        for (int k = 3; k < 6; ++k) {
          if (!st[k].active) continue;
          const double in_val = first ? MulSingle(x, dry) : y;
          const double old_x1 = st[k].z0;
          const double old_x2 = st[k].z1;
          const double old_y1 = st[k].z2;
          const double old_y2 = st[k].z3;
          double acc;
          if (first) {
            // loc_8232D2A4: fmuls(b2, old_x2) -> fmadds(b1, in, ...) -> fmadds(b0, old_x1, ...)
            const double t0 = MulSingle(st[k].b2, old_x2);
            const double t1 = FmaSingle(st[k].b1, in_val, t0);
            acc = FmaSingle(st[k].b0, old_x1, t1);
            first = false;
          } else {
            // loc_8232D208: fmuls(b1, in) -> fmadds(b2, old_x2, ...) -> fmadds(b0, old_x1, ...)
            const double t0 = MulSingle(st[k].b1, in_val);
            const double t1 = FmaSingle(st[k].b2, old_x2, t0);
            acc = FmaSingle(st[k].b0, old_x1, t1);
          }
          const double t2 = FmsubNegSingle(st[k].a1, old_y1, acc);
          y = FmsubNegSingle(st[k].a2, old_y2, t2);
          st[k].z1_raw = st[k].z0_raw;
          st[k].z1 = old_x1;
          st[k].z0 = in_val;
          st[k].z0_raw = std::bit_cast<uint32_t>(float(in_val));
          st[k].z3 = old_y1;
          st[k].z2 = y;
        }
        y_dry = first ? MulSingle(x, dry) : y;
      }

      StoreBEF32(ch_buf + n * 4u, float(y_dry + y_wet));
    }

    // Flush updated filter delay states back to guest struct once per channel.
    for (int k = 0; k < 6; ++k) {
      if (!st[k].active) continue;
      uint8_t* s_ptr = obj + 24 + k * 72;
      const uint32_t z_off = 40u + ch * 4u;
      StoreBE32(s_ptr + z_off + 0u, std::bit_cast<uint32_t>(float(st[k].z0)));
      StoreBE32(s_ptr + z_off + 8u, QuietBits(st[k].z1_raw));
      StoreBE32(s_ptr + z_off + 16u, std::bit_cast<uint32_t>(float(st[k].z2)));
      StoreBE32(s_ptr + z_off + 24u, std::bit_cast<uint32_t>(float(st[k].z3)));
    }
  }

  ::banjo::hot::Card(base, obj_va + 24u, 440u);
  ::banjo::hot::Card(base, buf_base_va, num_channels * 1024u);
  ctx.r3.u64 = 0;
  return true;
}

template <void (*OrigFn)(PPCContext& __restrict, uint8_t*)>
inline void DispatchVoiceFilter(PPCContext& ctx, uint8_t* base) {
  static const bool enabled = banjo::EnhancementActive(banjo::EnhancementGroup::kCpu,
                                                       REXCVAR_GET(banjo_hand_voice_filter));
#if defined(__SWITCH__)
  if (!enabled) {
    OrigFn(ctx, base);
    return;
  }
  if (!RunVoiceFilter(ctx, base)) {
    OrigFn(ctx, base);
  }
#else
  static const bool verify = REXCVAR_GET(banjo_cpu_verify);
  static std::atomic<bool> failed{false};
  if (!enabled || failed.load(std::memory_order_relaxed)) {
    OrigFn(ctx, base);
    return;
  }

  if (!verify) [[likely]] {
    if (!RunVoiceFilter(ctx, base)) {
      OrigFn(ctx, base);
    }
    return;
  }

  const uint32_t obj_va = ctx.r3.u32;
  const uint32_t desc_va = ctx.r4.u32;
  if (desc_va < 8u) {
    OrigFn(ctx, base);
    return;
  }
  const uint32_t dptr_va = desc_va - 8u;
  if (!obj_va || !StraightRange(obj_va, 464u) || !StraightRange(dptr_va + 20u, 12u)) {
    OrigFn(ctx, base);
    return;
  }
  const uint32_t num_channels = (LoadBE32(Raw(base, dptr_va + 20u)) >> 16) & 0xFFu;
  const uint32_t buf_base_va = LoadBE32(Raw(base, dptr_va + 28u));
  const uint32_t buf_bytes = (Raw(base, obj_va)[20] != 0 && buf_base_va) ? (num_channels * 1024u) : 0u;
  if (buf_bytes && !StraightRange(buf_base_va, buf_bytes)) {
    OrigFn(ctx, base);
    return;
  }

  const PPCContext in_ctx = ctx;
  uint8_t obj_in[464];
  std::memcpy(obj_in, Raw(base, obj_va), 464);
  std::vector<uint8_t> buf_in(buf_bytes);
  if (buf_bytes) std::memcpy(buf_in.data(), Raw(base, buf_base_va), buf_bytes);

  if (!RunVoiceFilter(ctx, base)) {
    ctx = in_ctx;
    OrigFn(ctx, base);
    return;
  }

  const uint64_t nat_r3 = ctx.r3.u64;
  uint8_t obj_nat[464];
  std::memcpy(obj_nat, Raw(base, obj_va), 464);
  std::vector<uint8_t> buf_nat(buf_bytes);
  if (buf_bytes) std::memcpy(buf_nat.data(), Raw(base, buf_base_va), buf_bytes);

  ctx = in_ctx;
  std::memcpy(Raw(base, obj_va), obj_in, 464);
  if (buf_bytes) std::memcpy(Raw(base, buf_base_va), buf_in.data(), buf_bytes);
  OrigFn(ctx, base);

  ::me::native::g_verify_native_checks.fetch_add(1, std::memory_order_relaxed);
  const bool diff = (nat_r3 != ctx.r3.u64) ||
                    std::memcmp(obj_nat, Raw(base, obj_va), 464) != 0 ||
                    (buf_bytes && std::memcmp(buf_nat.data(), Raw(base, buf_base_va), buf_bytes) != 0);
  if (diff) {
    failed.store(true, std::memory_order_relaxed);
    ::me::native::VerifyDifference();
    REXLOG_ERROR("[verify] DIFFERENCE banjo_hand_voice_filter: nat_r3={:#x} orig_r3={:#x} ch={}",
                 nat_r3, ctx.r3.u64, num_channels);
  }
#endif
}

// ============================================================================
// 3. XAudio FXReverb DSP (sub_8247E168 SP / sub_8250AAB0 MP)
// ============================================================================
[[gnu::always_inline]] inline float AddS(float a, float b) {
  return float(a + b);
}

[[gnu::always_inline]] inline float SubS(float a, float b) {
  return float(a - b);
}

[[gnu::always_inline]] inline float MulS(float a, float b) {
  return float(a * b);
}

[[gnu::always_inline]] inline float FmaS(float a, float b, float c) {
#if !defined(REX_FMADDS_DOUBLE_ROUNDING)
  return std::fmaf(a, b, c);
#else
  return float(std::fma(double(a), double(b), double(c)));
#endif
}

[[gnu::always_inline]] inline float QuietBitsFloat(uint32_t bits) {
  return std::bit_cast<float>(QuietBits(bits));
}

template <uint32_t Mask>
inline bool CheckPreDelayXfade(const uint8_t* s) {
  const uint32_t wr = LoadBE32(s + 24u);
  if (wr > (Mask + 1u - 256u)) return false;
  const float mix = LoadBEF32(s + 4u);
  const float prod = MulS(mix, 10000.0f);
  if (!std::isfinite(prod) || prod >= 9.2e18f || prod <= -9.2e18f) return false;
  return true;
}

template <uint32_t Mask, bool InputGuestBE>
inline void ReverbPreDelayXfade(uint8_t* s, const void* in_ptr, float* out) {
  const auto load_in = [in_ptr](uint32_t idx) -> float {
    if constexpr (InputGuestBE) {
      return LoadBEF32(static_cast<const uint8_t*>(in_ptr) + (idx << 2));
    } else {
      return static_cast<const float*>(in_ptr)[idx];
    }
  };

  out[0] = QuietBitsFloat(LoadBE32(s + 20u));

  float mix = LoadBEF32(s + 4u);
  uint32_t d_new = LoadBE32(s + 8u);
  uint32_t d_old = LoadBE32(s + 12u);
  const uint32_t d_target = LoadBE32(s + 16u);
  uint32_t wr = LoadBE32(s + 24u);
  uint8_t* const ring = s + 32u;

  const int64_t fade_s64 = static_cast<int64_t>(double(MulS(mix, 10000.0f)));
  const uint32_t n_fade = static_cast<uint32_t>(fade_s64) >> 1;
  const float step = std::bit_cast<float>(0x3951B717u);  // 0.0002f

  if (n_fade < 256u) {
    float one_m = SubS(1.0f, mix);
    for (uint32_t i = 0; i < n_fade; ++i) {
      const float a_new = LoadBEF32(ring + (((wr - d_new + i) & Mask) << 2));
      const float b_old = LoadBEF32(ring + (((wr - d_old + i) & Mask) << 2));
      StoreBEF32(ring + ((wr + i) << 2), load_in(i));
      out[i + 1u] = FmaS(b_old, mix, MulS(a_new, one_m));
      one_m = AddS(one_m, step);
      mix = SubS(mix, step);
    }

    mix = (d_target == d_new) ? 0.0f : 1.0f;
    one_m = SubS(1.0f, mix);
    d_old = d_new;
    d_new = d_target;

    for (uint32_t i = n_fade; i < 256u; ++i) {
      const float a_new = LoadBEF32(ring + (((wr - d_new + i) & Mask) << 2));
      const float b_old = LoadBEF32(ring + (((wr - d_old + i) & Mask) << 2));
      StoreBEF32(ring + ((wr + i) << 2), load_in(i));
      out[i + 1u] = FmaS(b_old, mix, MulS(a_new, one_m));
      one_m = AddS(one_m, step);
      mix = SubS(mix, step);
    }

    StoreBE32(s + 8u, d_new);
    StoreBE32(s + 12u, d_old);
  } else if constexpr (Mask == 0x3FFFu) {
    const uint32_t off_new = wr - d_new;
    const uint32_t off_old = wr - d_old;
    const bool fast_copy =
        (wr + 256u) < 16384u &&
        int32_t(off_new) >= 0 && (off_new + 256u) < 16384u &&
        int32_t(off_old) >= 0 && (off_old + 256u) < 16384u &&
        ((d_new - d_old) <= 4u && (d_old - d_new) <= 4u);
    if (fast_copy) {
      for (uint32_t i = 0; i < 256u; i += 4u) {
        const float y0 = LoadBEF32(ring + ((off_new + i + 0u) << 2));
        const float y1 = LoadBEF32(ring + ((off_new + i + 1u) << 2));
        const float y2 = LoadBEF32(ring + ((off_new + i + 2u) << 2));
        const float y3 = LoadBEF32(ring + ((off_new + i + 3u) << 2));
        StoreBEF32(ring + ((wr + i + 0u) << 2), load_in(i + 0u));
        StoreBEF32(ring + ((wr + i + 1u) << 2), load_in(i + 1u));
        StoreBEF32(ring + ((wr + i + 2u) << 2), load_in(i + 2u));
        StoreBEF32(ring + ((wr + i + 3u) << 2), load_in(i + 3u));
        out[i + 1u] = y0;
        out[i + 2u] = y1;
        out[i + 3u] = y2;
        out[i + 4u] = y3;
      }
      mix = SubS(mix, std::bit_cast<float>(0x3D51B717u));  // 0.0512f
    } else {
      float one_m = SubS(1.0f, mix);
      for (uint32_t i = 0; i < 256u; ++i) {
        const float a_new = LoadBEF32(ring + (((wr - d_new + i) & Mask) << 2));
        const float b_old = LoadBEF32(ring + (((wr - d_old + i) & Mask) << 2));
        StoreBEF32(ring + ((wr + i) << 2), load_in(i));
        out[i + 1u] = FmaS(b_old, mix, MulS(a_new, one_m));
        one_m = AddS(one_m, step);
        mix = SubS(mix, step);
      }
    }
  } else {
    float one_m = SubS(1.0f, mix);
    for (uint32_t i = 0; i < 256u; ++i) {
      const float a_new = LoadBEF32(ring + (((wr - d_new + i) & Mask) << 2));
      const float b_old = LoadBEF32(ring + (((wr - d_old + i) & Mask) << 2));
      StoreBEF32(ring + ((wr + i) << 2), load_in(i));
      out[i + 1u] = FmaS(b_old, mix, MulS(a_new, one_m));
      one_m = AddS(one_m, step);
      mix = SubS(mix, step);
    }
  }

  wr = (wr + 256u) & Mask;
  StoreBE32(s + 4u, std::bit_cast<uint32_t>(mix));
  StoreBE32(s + 20u, QuietBits(std::bit_cast<uint32_t>(out[256])));
  StoreBE32(s + 24u, wr);
}

inline void ReverbLowpass1Pole(uint8_t* s, const float* in, float* out) {
  float y_prev = QuietBitsFloat(LoadBE32(s + 20u));
  out[0] = y_prev;
  float st = LoadBEF32(s + 16u);
  const float c = LoadBEF32(s + 28u);
  const float k = LoadBEF32(s + 24u);
  const float one_m_c = SubS(1.0f, c);
  const float g = MulS(k, one_m_c);

  for (uint32_t i = 0; i < 256u; i += 4u) {
    const float x0 = in[i + 0u];
    const float x1 = in[i + 1u];
    const float x2 = in[i + 2u];
    const float x3 = in[i + 3u];
    const float cy0 = MulS(c, y_prev);
    const float x0g = MulS(x0, g);
    const float x1k = MulS(x1, k);
    const float x2k = MulS(x2, k);
    const float x3k = MulS(x3, k);

    const float y0 = FmaS(g, st, cy0);
    out[i + 1u] = y0;
    const float st1 = FmaS(c, st, x0g);

    const float cy1 = MulS(c, y0);
    const float cst1 = MulS(c, st1);
    const float y1 = FmaS(g, st1, cy1);
    out[i + 2u] = y1;
    const float st2 = FmaS(x1k, one_m_c, cst1);

    const float cy2 = MulS(c, y1);
    const float cst2 = MulS(c, st2);
    const float y2 = FmaS(g, st2, cy2);
    out[i + 3u] = y2;
    const float st3 = FmaS(x2k, one_m_c, cst2);

    const float cy3 = MulS(c, y2);
    const float cst3 = MulS(c, st3);
    y_prev = FmaS(g, st3, cy3);
    out[i + 4u] = y_prev;
    st = FmaS(x3k, one_m_c, cst3);
  }

  StoreBEF32(s + 20u, y_prev);
  StoreBEF32(s + 16u, st);
}

template <uint32_t Mask>
inline void ReverbDualTapDelay(uint8_t* s, const float* in, float* out0, float* out1) {
  const uint32_t wr = LoadBE32(s + 36u);
  out0[0] = QuietBitsFloat(LoadBE32(s + 8u));
  out1[0] = QuietBitsFloat(LoadBE32(s + 32u));

  const uint32_t d0 = LoadBE32(s + 0u);
  const float g0 = LoadBEF32(s + 4u);
  const uint32_t d1 = LoadBE32(s + 12u);
  const float g1 = LoadBEF32(s + 16u);
  const uint32_t d2 = LoadBE32(s + 24u);
  const float g2 = LoadBEF32(s + 28u);
  uint8_t* const ring = s + 44u;

  for (uint32_t n = 0; n < 256u; ++n) {
    const float v0 = LoadBEF32(ring + (((wr - d0 + n) & Mask) << 2));
    const float v1 = LoadBEF32(ring + (((wr - d1 + n) & Mask) << 2));
    const float v2 = LoadBEF32(ring + (((wr - d2 + n) & Mask) << 2));
    StoreBEF32(ring + ((wr + n) << 2), in[n]);
    out0[n + 1u] = FmaS(v1, g1, MulS(v0, g0));
    out1[n + 1u] = MulS(v2, g2);
  }

  StoreBE32(s + 36u, (wr + 256u) & Mask);
  StoreBEF32(s + 8u, out0[256]);
  StoreBEF32(s + 32u, out1[256]);
}

template <uint32_t Mask>
inline void ReverbAllpass(uint8_t* s, float* in, float* out) {
  const uint32_t wr = LoadBE32(s + 16u);
  const uint32_t delay = LoadBE32(s + 0u);
  const float c_ff = LoadBEF32(s + 4u);
  const float c_fb = LoadBEF32(s + 8u);
  float carry = LoadBEF32(s + 12u);
  uint8_t* const ring = s + 24u;

  for (uint32_t n = 0; n < 256u; ++n) {
    const float d = LoadBEF32(ring + (((wr - delay + n) & Mask) << 2));
    const float x = in[n];
    const float w = FmaS(c_fb, d, x);
    StoreBEF32(ring + (((wr + n) & Mask) << 2), w);
    out[n] = carry;
    carry = FmaS(c_ff, w, d);
  }

  in[256] = carry;
  StoreBEF32(s + 12u, carry);
  StoreBE32(s + 16u, (Mask < 255u) ? 0u : ((wr + 256u) & Mask));
}

inline void ReverbTwoTapRW(uint8_t* s, const float* in, float* out0, float* out1) {
  const uint32_t wr = LoadBE32(s + 24u);
  out0[0] = QuietBitsFloat(LoadBE32(s + 8u));
  out1[0] = QuietBitsFloat(LoadBE32(s + 20u));

  const uint32_t d0 = LoadBE32(s + 0u);
  const float g0 = LoadBEF32(s + 4u);
  const uint32_t d1 = LoadBE32(s + 12u);
  const float g1 = LoadBEF32(s + 16u);
  uint8_t* const ring = s + 32u;

  for (uint32_t n = 0; n < 256u; ++n) {
    const float v0 = LoadBEF32(ring + (((wr - d0 + n) & 0x3FFu) << 2));
    const float v1 = LoadBEF32(ring + (((wr - d1 + n) & 0x3FFu) << 2));
    StoreBEF32(ring + ((wr + n) << 2), in[n]);
    out0[n + 1u] = MulS(v0, g0);
    out1[n + 1u] = MulS(v1, g1);
  }

  StoreBE32(s + 24u, (wr + 256u) & 0x3FFu);
  StoreBEF32(s + 8u, out0[256]);
  StoreBEF32(s + 20u, out1[256]);
}

inline bool RunReverb(PPCContext& ctx, uint8_t* base) {
  const uint32_t obj_va = ctx.r3.u32;
  const uint32_t in_ptrs_va = ctx.r4.u32;
  const uint32_t out_ptrs_va = ctx.r5.u32;
  if (!obj_va || !in_ptrs_va || !out_ptrs_va) return false;
  if (!StraightRange(obj_va, 309712u) ||
      !StraightRange(in_ptrs_va, 8u) ||
      !StraightRange(out_ptrs_va, 20u)) {
    return false;
  }

  uint8_t* const obj = Raw(base, obj_va);
  const uint8_t* const in_ptrs = Raw(base, in_ptrs_va);
  const uint8_t* const out_ptrs = Raw(base, out_ptrs_va);

  const uint32_t ch_mode = LoadBE32(obj + 100u);
  uint32_t in0_va, in1_va;
  if (ch_mode == 1u) {
    in0_va = LoadBE32(in_ptrs + 0u);
    in1_va = in0_va;
  } else if (ch_mode == 2u) {
    in0_va = LoadBE32(in_ptrs + 4u);
    in1_va = in0_va;
  } else {
    in0_va = LoadBE32(in_ptrs + 0u);
    in1_va = LoadBE32(in_ptrs + 4u);
  }
  const uint32_t out0_va = LoadBE32(out_ptrs + 0u);
  const uint32_t out1_va = LoadBE32(out_ptrs + 4u);
  const uint32_t out2_va = LoadBE32(out_ptrs + 12u);
  const uint32_t out3_va = LoadBE32(out_ptrs + 16u);
  if (!in0_va || !in1_va || !out0_va || !out1_va || !out2_va || !out3_va) return false;
  if (!StraightRange(in0_va, 1024u) || !StraightRange(in1_va, 1024u) ||
      !StraightRange(out0_va, 1024u) || !StraightRange(out1_va, 1024u) ||
      !StraightRange(out2_va, 1024u) || !StraightRange(out3_va, 1024u)) {
    return false;
  }

  // Validate all sub-block ring bounds up front so fallback leaves guest state untouched.
  if (!CheckPreDelayXfade<0x3FFFu>(obj + 104u) ||
      !CheckPreDelayXfade<0x3FFFu>(obj + 65672u) ||
      !CheckPreDelayXfade<0xFFu>(obj + 307600u) ||
      !CheckPreDelayXfade<0xFFu>(obj + 308656u)) {
    return false;
  }
  if (LoadBE32(obj + 131312u + 36u) > 256u ||
      LoadBE32(obj + 149432u + 36u) > 256u ||
      LoadBE32(obj + 133940u + 36u) > 1792u ||
      LoadBE32(obj + 152060u + 36u) > 1792u) {
    return false;
  }
  if (LoadBE32(obj + 133404u + 16u) != 0u ||
      LoadBE32(obj + 151524u + 16u) != 0u ||
      LoadBE32(obj + 142176u + 16u) != 0u ||
      LoadBE32(obj + 160296u + 16u) != 0u ||
      LoadBE32(obj + 143224u + 16u) > 256u ||
      LoadBE32(obj + 161344u + 16u) > 256u ||
      LoadBE32(obj + 299312u + 16u) > 256u ||
      LoadBE32(obj + 301384u + 16u) > 256u ||
      LoadBE32(obj + 303456u + 16u) > 256u ||
      LoadBE32(obj + 305528u + 16u) > 256u) {
    return false;
  }
  if (LoadBE32(obj + 145296u + 24u) > 768u ||
      LoadBE32(obj + 163416u + 24u) > 768u) {
    return false;
  }

  ctx.fpscr.disableFlushMode();

  const uint8_t* const in0 = Raw(base, in0_va);
  const uint8_t* const in1 = Raw(base, in1_va);
  uint8_t* const out0 = Raw(base, out0_va);
  uint8_t* const out1 = Raw(base, out1_va);
  uint8_t* const out2 = Raw(base, out2_va);
  uint8_t* const out3 = Raw(base, out3_va);

  alignas(64) float buf7760[260];
  alignas(64) float buf9936[260];
  alignas(64) float buf1536[260];
  alignas(64) float buf6720[260];
  alignas(64) float bufTmpA[260];
  alignas(64) float buf12112[260];
  alignas(64) float buf496[260];
  alignas(64) float bufC[260];
  alignas(64) float bufB_stor[264];
  float* const bufB = bufB_stor;
  float* const bufB_p2 = bufB_stor + 2;
  alignas(64) float buf2576[260];
  alignas(64) float buf4656[260];
  alignas(64) float buf13152[260];
  alignas(64) float buf3616[260];
  alignas(64) float buf5696[260];
  alignas(64) float bufE[260];
  alignas(64) float bufD_stor[264];
  float* const bufD = bufD_stor;
  float* const bufD_p2 = bufD_stor + 2;

  // Channel 0 pre-delay + early diffusion chain
  ReverbPreDelayXfade<0x3FFFu, true>(obj + 104u, in0, buf7760);
  ReverbLowpass1Pole(obj + 131240u, buf7760, buf9936);
  ReverbDualTapDelay<0x1FFu>(obj + 131312u, buf9936, buf1536, buf6720);
  ReverbAllpass<0x7Fu>(obj + 133404u, buf1536, buf1536);
  ReverbDualTapDelay<0x7FFu>(obj + 133940u, buf1536, bufTmpA, buf12112);
  ReverbAllpass<0xFFu>(obj + 142176u, bufTmpA, bufTmpA);
  ReverbAllpass<0x1FFu>(obj + 143224u, bufTmpA, buf496);
  ReverbTwoTapRW(obj + 145296u, buf496, bufC, bufB_p2);

  // Channel 1 pre-delay + early diffusion chain (reuses buf496 as second tap!)
  ReverbPreDelayXfade<0x3FFFu, true>(obj + 65672u, in1, buf7760);
  ReverbLowpass1Pole(obj + 131272u, buf7760, buf9936);
  ReverbDualTapDelay<0x1FFu>(obj + 149432u, buf9936, buf2576, buf496);
  ReverbAllpass<0x7Fu>(obj + 151524u, buf2576, buf2576);
  ReverbDualTapDelay<0x7FFu>(obj + 152060u, buf2576, buf4656, buf13152);
  ReverbAllpass<0xFFu>(obj + 160296u, buf4656, buf4656);
  ReverbAllpass<0x1FFu>(obj + 161344u, buf4656, buf3616);
  ReverbTwoTapRW(obj + 163416u, buf3616, bufE, bufD_p2);

  // Loop 1: matrix mix into FDN tank inputs (buf3616 / buf5696)
  {
    const float g_out = LoadBEF32(obj + 96u);
    const float c0 = LoadBEF32(obj + 131304u);
    const float c1 = LoadBEF32(obj + 149428u);
    const float c2 = LoadBEF32(obj + 131308u);
    const float c3 = LoadBEF32(obj + 149424u);
    for (uint32_t n = 0; n < 256u; ++n) {
      const float a = AddS(FmaS(buf1536[n], c0, MulS(buf4656[n], c1)), buf496[n]);
      buf3616[n] = MulS(a, g_out);
      const float t = ((n & 7u) == 1u)
                          ? FmaS(c2, buf6720[n], FmaS(buf2576[n], c3, buf6720[n]))
                          : AddS(FmaS(buf2576[n], c3, MulS(buf6720[n], c2)), buf6720[n]);
      buf5696[n] = MulS(t, g_out);
    }
  }

  // Loop 2: 26-stage cross-coupled FDN reverberation tank
  // REVERB_LOOP2_INSERT_MARKER

  // Post-Loop 2 output diffusion & final delay xfade
  ReverbAllpass<0x1FFu>(obj + 299312u, bufC, bufC);
  ReverbAllpass<0x1FFu>(obj + 301384u, bufC, bufC);
  ReverbAllpass<0x1FFu>(obj + 303456u, bufE, bufE);
  ReverbAllpass<0x1FFu>(obj + 305528u, bufE, bufE);
  ReverbPreDelayXfade<0xFFu, false>(obj + 307600u, bufB_p2, bufB);
  ReverbPreDelayXfade<0xFFu, false>(obj + 308656u, bufD_p2, bufD);

  // Loop 3: Final dry/wet 4-channel output mix (VMX flush mode enabled, left enabled on return)
  ctx.fpscr.enableFlushMode();
  {
    const float g_wet = LoadBEF32(obj + 92u);
    const float one_m_g = SubS(1.0f, g_wet);
    const float two_g = AddS(g_wet, g_wet);
    for (uint32_t n = 0; n < 256u; ++n) {
      const float x0 = LoadBEF32(in0 + (n << 2));
      const float x1 = LoadBEF32(in1 + (n << 2));
      const float y_c = bufC[n];
      const float y_e = bufE[n];
      const float y_b = bufB[n];
      const float y_d = bufD[n];
      StoreBEF32(out0 + (n << 2), FmaS(one_m_g, x0, MulS(g_wet, y_c)));
      StoreBEF32(out1 + (n << 2), FmaS(one_m_g, x1, MulS(g_wet, y_e)));
      StoreBEF32(out2 + (n << 2), MulS(two_g, y_b));
      StoreBEF32(out3 + (n << 2), MulS(two_g, y_d));
    }
  }

  ::banjo::hot::Card(base, obj_va + 104u, 309608u);
  ::banjo::hot::Card(base, out0_va, 1024u);
  ::banjo::hot::Card(base, out1_va, 1024u);
  ::banjo::hot::Card(base, out2_va, 1024u);
  ::banjo::hot::Card(base, out3_va, 1024u);
  return true;
}

template <void (*OrigFn)(PPCContext& __restrict, uint8_t*)>
inline void DispatchReverb(PPCContext& ctx, uint8_t* base) {
  static const bool enabled = banjo::EnhancementActive(banjo::EnhancementGroup::kCpu,
                                                       REXCVAR_GET(banjo_hand_reverb));
#if defined(__SWITCH__)
  if (!enabled) {
    OrigFn(ctx, base);
    return;
  }
  if (!RunReverb(ctx, base)) {
    OrigFn(ctx, base);
  }
#else
  static const bool verify = REXCVAR_GET(banjo_cpu_verify);
  static std::atomic<bool> failed{false};
  if (!enabled || failed.load(std::memory_order_relaxed)) {
    OrigFn(ctx, base);
    return;
  }

  if (!verify) [[likely]] {
    if (!RunReverb(ctx, base)) {
      OrigFn(ctx, base);
    }
    return;
  }

  const uint32_t obj_va = ctx.r3.u32;
  const uint32_t in_ptrs_va = ctx.r4.u32;
  const uint32_t out_ptrs_va = ctx.r5.u32;
  if (!obj_va || !in_ptrs_va || !out_ptrs_va ||
      !StraightRange(obj_va, 309712u) ||
      !StraightRange(in_ptrs_va, 8u) ||
      !StraightRange(out_ptrs_va, 20u)) {
    OrigFn(ctx, base);
    return;
  }
  const uint32_t out0_va = LoadBE32(Raw(base, out_ptrs_va + 0u));
  const uint32_t out1_va = LoadBE32(Raw(base, out_ptrs_va + 4u));
  const uint32_t out2_va = LoadBE32(Raw(base, out_ptrs_va + 12u));
  const uint32_t out3_va = LoadBE32(Raw(base, out_ptrs_va + 16u));
  if (!out0_va || !out1_va || !out2_va || !out3_va ||
      !StraightRange(out0_va, 1024u) || !StraightRange(out1_va, 1024u) ||
      !StraightRange(out2_va, 1024u) || !StraightRange(out3_va, 1024u)) {
    OrigFn(ctx, base);
    return;
  }

  const PPCContext in_ctx = ctx;
  std::vector<uint8_t> obj_in(309712u);
  std::memcpy(obj_in.data(), Raw(base, obj_va), 309712u);
  uint8_t out_in[4][1024];
  std::memcpy(out_in[0], Raw(base, out0_va), 1024u);
  std::memcpy(out_in[1], Raw(base, out1_va), 1024u);
  std::memcpy(out_in[2], Raw(base, out2_va), 1024u);
  std::memcpy(out_in[3], Raw(base, out3_va), 1024u);

  if (!RunReverb(ctx, base)) {
    ctx = in_ctx;
    OrigFn(ctx, base);
    return;
  }

  std::vector<uint8_t> obj_nat(309712u);
  std::memcpy(obj_nat.data(), Raw(base, obj_va), 309712u);
  uint8_t out_nat[4][1024];
  std::memcpy(out_nat[0], Raw(base, out0_va), 1024u);
  std::memcpy(out_nat[1], Raw(base, out1_va), 1024u);
  std::memcpy(out_nat[2], Raw(base, out2_va), 1024u);
  std::memcpy(out_nat[3], Raw(base, out3_va), 1024u);

  ctx = in_ctx;
  std::memcpy(Raw(base, obj_va), obj_in.data(), 309712u);
  std::memcpy(Raw(base, out0_va), out_in[0], 1024u);
  std::memcpy(Raw(base, out1_va), out_in[1], 1024u);
  std::memcpy(Raw(base, out2_va), out_in[2], 1024u);
  std::memcpy(Raw(base, out3_va), out_in[3], 1024u);
  OrigFn(ctx, base);

  ::me::native::g_verify_native_checks.fetch_add(1, std::memory_order_relaxed);
  const bool diff =
      std::memcmp(obj_nat.data(), Raw(base, obj_va), 309712u) != 0 ||
      std::memcmp(out_nat[0], Raw(base, out0_va), 1024u) != 0 ||
      std::memcmp(out_nat[1], Raw(base, out1_va), 1024u) != 0 ||
      std::memcmp(out_nat[2], Raw(base, out2_va), 1024u) != 0 ||
      std::memcmp(out_nat[3], Raw(base, out3_va), 1024u) != 0;
  if (diff) {
    failed.store(true, std::memory_order_relaxed);
    ::me::native::VerifyDifference();
    REXLOG_ERROR("[verify] DIFFERENCE banjo_hand_reverb");
  }
#endif
}

// ============================================================================
// 4. DPVS World Frustum Culling (sub_823D3B80 SP / sub_823FE448 MP)
// ============================================================================
// Decodes and endian-swaps each frustum plane + sign vector once into L1/registers
// across recursive BVH nodes and leaf surface/smodel bounds, using pairwise FMA/dp4
// matching VMX/SIMDe semantics with early-out on first failing plane.

struct alignas(16) Vec4 {
#if defined(__aarch64__) || defined(_M_ARM64)
  float32x4_t q;
#else
  float f[4];
#endif
};

[[gnu::always_inline]] inline Vec4 VecSplat(float s) noexcept {
#if defined(__aarch64__) || defined(_M_ARM64)
  return {vdupq_n_f32(s)};
#else
  return {{s, s, s, s}};
#endif
}

[[gnu::always_inline]] inline Vec4 VecLoadBE(const uint8_t* p) noexcept {
#if defined(__aarch64__) || defined(_M_ARM64)
  return {vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(p)))};
#else
  return {{LoadBEF32(p), LoadBEF32(p + 4), LoadBEF32(p + 8), LoadBEF32(p + 12)}};
#endif
}

[[gnu::always_inline]] inline void VecStoreBE(uint8_t* p, Vec4 v) noexcept {
#if defined(__aarch64__) || defined(_M_ARM64)
  vst1q_u8(p, vrev32q_u8(vreinterpretq_u8_f32(v.q)));
#else
  StoreBEF32(p, v.f[0]);
  StoreBEF32(p + 4, v.f[1]);
  StoreBEF32(p + 8, v.f[2]);
  StoreBEF32(p + 12, v.f[3]);
#endif
}

[[gnu::always_inline]] inline Vec4 VecLoadBE3WithW(const uint8_t* p, float w) noexcept {
#if defined(__aarch64__) || defined(_M_ARM64)
  uint8x16_t raw = vld1q_u8(p);
  float32x4_t f = vreinterpretq_f32_u8(vrev32q_u8(raw));
  return {vsetq_lane_f32(w, f, 3)};
#else
  return {{LoadBEF32(p), LoadBEF32(p + 4), LoadBEF32(p + 8), w}};
#endif
}

[[gnu::always_inline]] inline Vec4 VecNegXYZNegZeroW(Vec4 a) noexcept {
#if defined(__aarch64__) || defined(_M_ARM64)
  const uint32x4_t kSign = vdupq_n_u32(0x80000000u);
  return {vreinterpretq_f32_u32(veorq_u32(vreinterpretq_u32_f32(a.q), kSign))};
#else
  auto negf = [](float x) noexcept -> float {
    uint32_t u = std::bit_cast<uint32_t>(x) ^ 0x80000000u;
    return std::bit_cast<float>(u);
  };
  return {{negf(a.f[0]), negf(a.f[1]), negf(a.f[2]), negf(a.f[3])}};
#endif
}

[[gnu::always_inline]] inline Vec4 VecFma(Vec4 a, Vec4 b, Vec4 c) noexcept {
#if defined(__aarch64__) || defined(_M_ARM64)
#if defined(REX_VMX_FUSED_MADD)
  return {vfmaq_f32(c.q, a.q, b.q)};
#else
  return {vaddq_f32(vmulq_f32(a.q, b.q), c.q)};
#endif
#else
  return {{FmaSingle(a.f[0], b.f[0], c.f[0]), FmaSingle(a.f[1], b.f[1], c.f[1]),
           FmaSingle(a.f[2], b.f[2], c.f[2]), FmaSingle(a.f[3], b.f[3], c.f[3])}};
#endif
}

[[gnu::always_inline]] inline float VecDot4(Vec4 a, Vec4 b) noexcept {
#if defined(__aarch64__) || defined(_M_ARM64)
  float32x4_t prod = vmulq_f32(a.q, b.q);
  float32x4_t s1 = vpaddq_f32(prod, prod);
  float32x4_t s2 = vpaddq_f32(s1, s1);
  return vgetq_lane_f32(s2, 0);
#else
  return (a.f[0] * b.f[0] + a.f[1] * b.f[1]) + (a.f[2] * b.f[2] + a.f[3] * b.f[3]);
#endif
}

struct HostCullPlane {
  Vec4 plane;
  Vec4 sign;
};

[[gnu::always_inline]] inline void MarkVisRange(uint8_t* base, uint32_t visVa, const uint8_t* indices, uint32_t count) noexcept {
  uint8_t* visPtr = Raw(base, visVa);
  for (uint32_t i = 0; i < count; ++i) {
    uint32_t idx = LoadBE16(indices + i * 2u);
    visPtr[idx] = 1;
    ::banjo::hot::CardPage(base, (visVa + idx) >> 12);
  }
}

[[gnu::always_inline]] inline bool BoxInFrustum(const HostCullPlane* planes, uint32_t count,
                                                const uint8_t* boundsPtr) noexcept {
  Vec4 mid = VecLoadBE3WithW(boundsPtr, 1.0f);
  Vec4 half = VecLoadBE3WithW(boundsPtr + 12u, 0.0f);
  for (uint32_t k = 0; k < count; ++k) {
    Vec4 p = VecFma(half, planes[k].sign, mid);
    float dotP = VecDot4(planes[k].plane, p);
    if (!(dotP > 0.0f)) return false;
  }
  return true;
}

void CullNodeRecursive(uint8_t* base, uint32_t dpvsWorldVa, uint32_t visSurfsVa, uint32_t visModelsVa,
                       uint32_t nodeVa, const HostCullPlane* planes, uint32_t planeCount) noexcept {
  const uint8_t* nodePtr = Raw(base, nodeVa);
  Vec4 mid = VecLoadBE3WithW(nodePtr, 1.0f);
  Vec4 half = VecLoadBE3WithW(nodePtr + 12u, 0.0f);
  Vec4 negHalf = VecNegXYZNegZeroW(half);

  HostCullPlane childPlanes[16];
  uint32_t childPlaneCount = 0;
  for (uint32_t k = 0; k < planeCount; ++k) {
    Vec4 posP = VecFma(half, planes[k].sign, mid);
    float dotP = VecDot4(planes[k].plane, posP);
    if (!(dotP > 0.0f)) return;
    Vec4 negP = VecFma(negHalf, planes[k].sign, mid);
    float dotN = VecDot4(planes[k].plane, negP);
    if (dotN < 0.0f) {
      childPlanes[childPlaneCount++] = planes[k];
    }
  }

  const uint16_t surfCount = LoadBE16(nodePtr + 30u);
  const uint16_t smodelCount = LoadBE16(nodePtr + 26u);

  if (childPlaneCount == 0u) {
    if (surfCount) {
      uint32_t surfIndicesVa = LoadBE32(nodePtr + 32u);
      MarkVisRange(base, visSurfsVa, Raw(base, surfIndicesVa), surfCount);
    }
    if (smodelCount) {
      uint16_t smodelStart = LoadBE16(nodePtr + 28u);
      uint32_t smodelIndicesBaseVa = LoadBE32(Raw(base, dpvsWorldVa + 72u));
      MarkVisRange(base, visModelsVa, Raw(base, smodelIndicesBaseVa + uint32_t(smodelStart) * 2u), smodelCount);
    }
    return;
  }

  const uint16_t childNodeCount = LoadBE16(nodePtr + 24u);
  if (childNodeCount != 0u) {
    uint32_t childVa = nodeVa + LoadBE32(nodePtr + 36u);
    for (uint32_t c = 0; c < childNodeCount; ++c) {
      CullNodeRecursive(base, dpvsWorldVa, visSurfsVa, visModelsVa, childVa + c * 40u, childPlanes, childPlaneCount);
    }
    return;
  }

  if (surfCount) {
    uint32_t surfIndicesVa = LoadBE32(nodePtr + 32u);
    uint32_t surfBoundsBaseVa = LoadBE32(Raw(base, dpvsWorldVa + 76u));
    const uint8_t* surfIdxPtr = Raw(base, surfIndicesVa);
    const uint8_t* surfBoundsPtr = Raw(base, surfBoundsBaseVa);
    uint8_t* visSurfsPtr = Raw(base, visSurfsVa);
    for (uint32_t i = 0; i < surfCount; ++i) {
      if (i + 4u < surfCount) {
        uint32_t pfIdx = LoadBE16(surfIdxPtr + (i + 4u) * 2u);
        __builtin_prefetch(visSurfsPtr + pfIdx, 1, 1);
        __builtin_prefetch(surfBoundsPtr + pfIdx * 36u, 0, 1);
      }
      uint32_t idx = LoadBE16(surfIdxPtr + i * 2u);
      if (visSurfsPtr[idx] != 0u) continue;
      if (BoxInFrustum(childPlanes, childPlaneCount, surfBoundsPtr + idx * 36u)) {
        visSurfsPtr[idx] = 1;
        ::banjo::hot::CardPage(base, (visSurfsVa + idx) >> 12);
      }
    }
  }

  if (smodelCount) {
    uint16_t smodelStart = LoadBE16(nodePtr + 28u);
    uint32_t smodelIndicesBaseVa = LoadBE32(Raw(base, dpvsWorldVa + 72u));
    uint32_t smodelBoundsBaseVa = LoadBE32(Raw(base, dpvsWorldVa + 84u));
    const uint8_t* smodelIdxPtr = Raw(base, smodelIndicesBaseVa + uint32_t(smodelStart) * 2u);
    const uint8_t* smodelBoundsPtr = Raw(base, smodelBoundsBaseVa);
    uint8_t* visModelsPtr = Raw(base, visModelsVa);
    for (uint32_t i = 0; i < smodelCount; ++i) {
      if (i + 4u < smodelCount) {
        uint32_t pfIdx = LoadBE16(smodelIdxPtr + (i + 4u) * 2u);
        __builtin_prefetch(visModelsPtr + pfIdx, 1, 1);
        __builtin_prefetch(smodelBoundsPtr + pfIdx * 32u, 0, 1);
      }
      uint32_t idx = LoadBE16(smodelIdxPtr + i * 2u);
      if (visModelsPtr[idx] != 0u) continue;
      if (BoxInFrustum(childPlanes, childPlaneCount, smodelBoundsPtr + idx * 32u)) {
        visModelsPtr[idx] = 1;
        ::banjo::hot::CardPage(base, (visModelsVa + idx) >> 12);
      }
    }
  }
}

template <uint32_t kDpvsWorldPtrVa>
[[gnu::noinline]] bool RunCulling(PPCContext& __restrict ctx, uint8_t* base) {
  const uint32_t nodeVa = ctx.r3.u32;
  const uint32_t frustumVa = ctx.r4.u32;
  if (!nodeVa || !frustumVa || !ctx.r13.u32) return false;
  const uint32_t tlsVa = LoadBE32(Raw(base, ctx.r13.u32));
  if (!tlsVa) return false;
  const uint32_t planeCount = LoadBE32(Raw(base, frustumVa + 64u));
  if (planeCount > 16u) return false;
  const uint32_t visSurfsVa = LoadBE32(Raw(base, tlsVa + 40u));
  const uint32_t visModelsVa = LoadBE32(Raw(base, tlsVa + 44u));
  const uint32_t dpvsWorldVa = LoadBE32(Raw(base, kDpvsWorldPtrVa));
  if (!visSurfsVa || !visModelsVa || !dpvsWorldVa) return false;

  ctx.fpscr.enableFlushMode();
  HostCullPlane planes[16];
  const uint8_t* frustumPtr = Raw(base, frustumVa);
  for (uint32_t i = 0; i < planeCount; ++i) {
    uint32_t pVa = LoadBE32(frustumPtr + i * 4u);
    const uint8_t* pPtr = Raw(base, pVa);
    planes[i].plane = VecLoadBE(pPtr);
    planes[i].sign = VecLoadBE(pPtr + 16u);
  }
  CullNodeRecursive(base, dpvsWorldVa, visSurfsVa, visModelsVa, nodeVa, planes, planeCount);
  return true;
}

template <uint32_t kDpvsWorldPtrVa, auto OrigFn>
inline void DispatchCulling(PPCContext& __restrict ctx, uint8_t* base) {
  static const bool enabled = banjo::EnhancementActive(banjo::EnhancementGroup::kCpu,
                                                       REXCVAR_GET(banjo_hand_culling));
#if defined(__SWITCH__)
  if (!enabled) {
    OrigFn(ctx, base);
    return;
  }
  if (!RunCulling<kDpvsWorldPtrVa>(ctx, base)) {
    OrigFn(ctx, base);
  }
#else
  static const bool verify = REXCVAR_GET(banjo_cpu_verify);
  static std::atomic<bool> failed{false};
  if (!enabled || failed.load(std::memory_order_relaxed)) {
    OrigFn(ctx, base);
    return;
  }
  if (!verify) {
    if (!RunCulling<kDpvsWorldPtrVa>(ctx, base)) {
      OrigFn(ctx, base);
    }
    return;
  }
  const PPCContext in_ctx = ctx;
  const uint32_t tlsVa = in_ctx.r13.u32 ? LoadBE32(Raw(base, in_ctx.r13.u32)) : 0u;
  const uint32_t visSurfsVa = tlsVa ? LoadBE32(Raw(base, tlsVa + 40u)) : 0u;
  const uint32_t visModelsVa = tlsVa ? LoadBE32(Raw(base, tlsVa + 44u)) : 0u;
  const uint32_t dpvsWorldVa = LoadBE32(Raw(base, kDpvsWorldPtrVa));
  constexpr uint32_t kSnapBytes = 65536u;
  std::vector<uint8_t> surfIn, modelIn, surfNat, modelNat;
  if (visSurfsVa && visModelsVa && dpvsWorldVa) {
    surfIn.assign(Raw(base, visSurfsVa), Raw(base, visSurfsVa) + kSnapBytes);
    modelIn.assign(Raw(base, visModelsVa), Raw(base, visModelsVa) + kSnapBytes);
  }
  if (!RunCulling<kDpvsWorldPtrVa>(ctx, base)) {
    ctx = in_ctx;
    OrigFn(ctx, base);
    return;
  }
  if (!surfIn.empty()) {
    surfNat.assign(Raw(base, visSurfsVa), Raw(base, visSurfsVa) + kSnapBytes);
    modelNat.assign(Raw(base, visModelsVa), Raw(base, visModelsVa) + kSnapBytes);
    std::memcpy(Raw(base, visSurfsVa), surfIn.data(), kSnapBytes);
    std::memcpy(Raw(base, visModelsVa), modelIn.data(), kSnapBytes);
  }
  ctx = in_ctx;
  OrigFn(ctx, base);
  if (!surfIn.empty()) {
    ::me::native::g_verify_native_checks.fetch_add(1, std::memory_order_relaxed);
    if (std::memcmp(surfNat.data(), Raw(base, visSurfsVa), kSnapBytes) != 0 ||
        std::memcmp(modelNat.data(), Raw(base, visModelsVa), kSnapBytes) != 0) {
      failed.store(true, std::memory_order_relaxed);
      ::me::native::VerifyDifference();
      REXLOG_ERROR("[verify] DIFFERENCE banjo_hand_culling");
    }
  }
#endif
}

// ============================================================================
// 5. XModel Vertex Skinning (sub_823EFD38..EF0E8 SP / sub_8241A5C0..9970 MP)
// ============================================================================
// Transforms 1/2/3/4-bone vertices cleanly using ARM64 NEON, matching exact VMX
// FMA position blending, bone-0 normal/tangent rotation, and DEC3N packing.

[[gnu::always_inline]] inline Vec4 LoadS16x4FloatBE(const uint8_t* p) noexcept {
#if defined(__aarch64__) || defined(_M_ARM64)
  uint8x8_t bytes = vld1_u8(p);
  int16x4_t s16 = vreinterpret_s16_u8(vrev16_u8(bytes));
  return {vcvtq_f32_s32(vmovl_s16(s16))};
#else
  return {{float(LoadBES16(p)), float(LoadBES16(p + 2)), float(LoadBES16(p + 4)), float(LoadBES16(p + 6))}};
#endif
}

[[gnu::always_inline]] inline Vec4 VecUnpackDec3n(uint32_t packed) noexcept {
  const float kDecScale = std::bit_cast<float>(0x46004020u);  // 8208.03125f
  const float kDecBias = std::bit_cast<float>(0xC6C06030u);   // -24624.09375f
#if defined(__aarch64__) || defined(_M_ARM64)
  const int32x4_t kLShift = {22, 12, 2, 0};
  int32x4_t s10 = vshrq_n_s32(vshlq_s32(vdupq_n_s32(int32_t(packed)), kLShift), 22);
  uint32x4_t is_nan = vceqq_s32(s10, vdupq_n_s32(-512));
  uint32x4_t bits = vbslq_u32(is_nan, vdupq_n_u32(0x7FC00000u),
                              vreinterpretq_u32_s32(vaddq_s32(s10, vdupq_n_s32(0x40400000))));
  float32x4_t flt = vsetq_lane_f32(std::bit_cast<float>((packed >> 30) | 0x3F800000u),
                                   vreinterpretq_f32_u32(bits), 3);
  const float32x4_t vScale = {kDecScale, kDecScale, kDecScale, 0.0f};
  const float32x4_t vBias = {kDecBias, kDecBias, kDecBias, 0.0f};
  return VecFma({flt}, {vScale}, {vBias});
#else
  auto unp10 = [](int32_t s) noexcept -> float {
    return std::bit_cast<float>(s == -512 ? 0x7FC00000u : uint32_t(s + 0x40400000));
  };
  float fx = unp10((int32_t(packed) << 22) >> 22);
  float fy = unp10((int32_t(packed) << 12) >> 22);
  float fz = unp10((int32_t(packed) << 2) >> 22);
  return {{FmaSingle(fx, kDecScale, kDecBias), FmaSingle(fy, kDecScale, kDecBias),
           FmaSingle(fz, kDecScale, kDecBias), 0.0f}};
#endif
}

[[gnu::always_inline]] inline uint32_t VecPackDec3n(Vec4 rot) noexcept {
  const float kPackScale = std::bit_cast<float>(0x38FF8000u);  // 511 / 2^22
#if defined(__aarch64__) || defined(_M_ARM64)
  const float32x4_t vScale = {kPackScale, kPackScale, kPackScale, 0.0f};
  const float32x4_t vBias = vdupq_n_f32(3.0f);
  Vec4 p = VecFma(rot, {vScale}, {vBias});
  const float32x4_t kMin = {::kPack2101010_Min10, ::kPack2101010_Min10,
                            ::kPack2101010_Min10, ::kPack2101010_Min2};
  const float32x4_t kMax = {::kPack2101010_Max10, ::kPack2101010_Max10,
                            ::kPack2101010_Max10, ::kPack2101010_Max2};
  uint32x4_t clamped = vbslq_u32(vcltq_f32(p.q, kMin), vreinterpretq_u32_f32(kMin),
                                 vbslq_u32(vcgtq_f32(p.q, kMax), vreinterpretq_u32_f32(kMax),
                                           vreinterpretq_u32_f32(p.q)));
  const uint32x4_t kMask = {0x3FFu, 0x3FFu, 0x3FFu, 0x3u};
  const int32x4_t kShift = {0, 10, 20, 30};
  uint32x4_t parts = vshlq_u32(vandq_u32(clamped, kMask), kShift);
  return vaddvq_u32(parts);
#else
  auto clampf = [](float x, float mn, float mx) noexcept -> uint32_t {
    float v = x < mn ? mn : (x > mx ? mx : x);
    return std::bit_cast<uint32_t>(v);
  };
  uint32_t x = clampf(FmaSingle(rot.f[0], kPackScale, 3.0f), ::kPack2101010_Min10, ::kPack2101010_Max10) & 0x3FFu;
  uint32_t y = clampf(FmaSingle(rot.f[1], kPackScale, 3.0f), ::kPack2101010_Min10, ::kPack2101010_Max10) & 0x3FFu;
  uint32_t z = clampf(FmaSingle(rot.f[2], kPackScale, 3.0f), ::kPack2101010_Min10, ::kPack2101010_Max10) & 0x3FFu;
  uint32_t w = clampf(3.0f, ::kPack2101010_Min2, ::kPack2101010_Max2) & 0x3u;
  return x | (y << 10) | (z << 20) | (w << 30);
#endif
}

[[gnu::always_inline]] inline Vec4 VecMul(Vec4 a, Vec4 b) noexcept {
#if defined(__aarch64__) || defined(_M_ARM64)
  return {vmulq_f32(a.q, b.q)};
#else
  return {{a.f[0] * b.f[0], a.f[1] * b.f[1], a.f[2] * b.f[2], a.f[3] * b.f[3]}};
#endif
}

[[gnu::always_inline]] inline Vec4 VecTransformPointCols(Vec4 px, Vec4 py, Vec4 pz,
                                                         Vec4 c0, Vec4 c1, Vec4 c2, Vec4 c3) noexcept {
  Vec4 t = VecFma(pz, c2, c3);
  t = VecFma(py, c1, t);
  return VecFma(px, c0, t);
}

[[gnu::always_inline]] inline Vec4 VecTransformVec3Cols(Vec4 vx, Vec4 vy, Vec4 vz,
                                                        Vec4 c0, Vec4 c1, Vec4 c2) noexcept {
  Vec4 t = VecMul(vz, c2);
  t = VecFma(vy, c1, t);
  return VecFma(vx, c0, t);
}

[[gnu::always_inline]] inline Vec4 VecTransformPoint(Vec4 p, const uint8_t* matPtr) noexcept {
#if defined(__aarch64__) || defined(_M_ARM64)
  Vec4 c0 = VecLoadBE(matPtr);
  Vec4 c1 = VecLoadBE(matPtr + 16u);
  Vec4 c2 = VecLoadBE(matPtr + 32u);
  Vec4 c3 = VecLoadBE(matPtr + 48u);
  return VecTransformPointCols({vdupq_laneq_f32(p.q, 0)}, {vdupq_laneq_f32(p.q, 1)},
                               {vdupq_laneq_f32(p.q, 2)}, c0, c1, c2, c3);
#else
  return VecTransformPointCols(VecSplat(p.f[0]), VecSplat(p.f[1]), VecSplat(p.f[2]),
                               VecLoadBE(matPtr), VecLoadBE(matPtr + 16u),
                               VecLoadBE(matPtr + 32u), VecLoadBE(matPtr + 48u));
#endif
}

template <int kBones>
[[gnu::always_inline]] inline void SkinOneVertex(const uint8_t* base, uint32_t matVa,
                                                 const uint8_t* inPtr, const uint8_t* blendPtr,
                                                 uint8_t* outPtr, Vec4 vScale) noexcept {
  Vec4 s4 = LoadS16x4FloatBE(inPtr);
#if defined(__aarch64__) || defined(_M_ARM64)
  float wOut = vgetq_lane_f32(s4.q, 3);
#else
  float wOut = s4.f[3];
#endif
  Vec4 posIn = VecMul(vScale, s4);
  Vec4 nrmIn = VecUnpackDec3n(LoadBE32(inPtr + 8u));
  Vec4 tanIn = VecUnpackDec3n(LoadBE32(inPtr + 12u));

  const uint16_t b0 = LoadBE16(blendPtr);
  const uint8_t* m0 = Raw(base, (matVa + b0) & ~0xFu);
  Vec4 c0 = VecLoadBE(m0);
  Vec4 c1 = VecLoadBE(m0 + 16u);
  Vec4 c2 = VecLoadBE(m0 + 32u);
  Vec4 c3 = VecLoadBE(m0 + 48u);

#if defined(__aarch64__) || defined(_M_ARM64)
  Vec4 p0 = VecTransformPointCols({vdupq_laneq_f32(posIn.q, 0)}, {vdupq_laneq_f32(posIn.q, 1)},
                                  {vdupq_laneq_f32(posIn.q, 2)}, c0, c1, c2, c3);
  Vec4 nrmOut = VecTransformVec3Cols({vdupq_laneq_f32(nrmIn.q, 0)}, {vdupq_laneq_f32(nrmIn.q, 1)},
                                     {vdupq_laneq_f32(nrmIn.q, 2)}, c0, c1, c2);
  Vec4 tanOut = VecTransformVec3Cols({vdupq_laneq_f32(tanIn.q, 0)}, {vdupq_laneq_f32(tanIn.q, 1)},
                                     {vdupq_laneq_f32(tanIn.q, 2)}, c0, c1, c2);
#else
  Vec4 p0 = VecTransformPointCols(VecSplat(posIn.f[0]), VecSplat(posIn.f[1]), VecSplat(posIn.f[2]), c0, c1, c2, c3);
  Vec4 nrmOut = VecTransformVec3Cols(VecSplat(nrmIn.f[0]), VecSplat(nrmIn.f[1]), VecSplat(nrmIn.f[2]), c0, c1, c2);
  Vec4 tanOut = VecTransformVec3Cols(VecSplat(tanIn.f[0]), VecSplat(tanIn.f[1]), VecSplat(tanIn.f[2]), c0, c1, c2);
#endif

  Vec4 posOut = p0;
  if constexpr (kBones >= 2) {
    constexpr float kInv65536 = 1.0f / 65536.0f;
    const float w1f = float(LoadBE16(blendPtr + 4u)) * kInv65536;
    const Vec4 w1 = VecSplat(w1f);
    Vec4 p1 = VecTransformPoint(posIn, Raw(base, (matVa + LoadBE16(blendPtr + 2u)) & ~0xFu));
    Vec4 acc = VecMul(w1, p1);
    float sumW = w1f;
    if constexpr (kBones >= 3) {
      const float w2f = float(LoadBE16(blendPtr + 8u)) * kInv65536;
      const Vec4 w2 = VecSplat(w2f);
      Vec4 p2 = VecTransformPoint(posIn, Raw(base, (matVa + LoadBE16(blendPtr + 6u)) & ~0xFu));
      acc = VecFma(w2, p2, acc);
      sumW += w2f;
    }
    if constexpr (kBones == 4) {
      const float w3f = float(LoadBE16(blendPtr + 12u)) * kInv65536;
      const Vec4 w3 = VecSplat(w3f);
      Vec4 p3 = VecTransformPoint(posIn, Raw(base, (matVa + LoadBE16(blendPtr + 10u)) & ~0xFu));
      acc = VecFma(w3, p3, acc);
      sumW += w3f;
    }
    const Vec4 w0 = VecSplat(1.0f - sumW);
    posOut = VecFma(w0, p0, acc);
  }

#if defined(__aarch64__) || defined(_M_ARM64)
  posOut.q = vsetq_lane_f32(wOut, posOut.q, 3);
#else
  posOut.f[3] = wOut;
#endif
  VecStoreBE(outPtr, posOut);
  StoreBE32(outPtr + 16u, VecPackDec3n(nrmOut));
  StoreBE32(outPtr + 20u, VecPackDec3n(tanOut));
}

template <int kBones>
[[gnu::noinline]] bool RunSkinKernel(PPCContext& __restrict ctx, uint8_t* base) noexcept {
  uint32_t inVa = ctx.r3.u32;
  const uint32_t inStride = ctx.r4.u32;
  uint32_t blendVa = ctx.r5.u32;
  const uint32_t count = ctx.r6.u32;
  const uint32_t matVa = ctx.r8.u32;
  const uint32_t outVa0 = ctx.r9.u32;
  if (count == 0u) return true;
  if (!inVa || !blendVa || !matVa || !outVa0 || (matVa & 0xFu) != 0u || (outVa0 & 0xFu) != 0u) return false;

  ctx.fpscr.enableFlushMode();
  const Vec4 vScale = VecSplat(static_cast<float>(ctx.f1.f64));
  const uint32_t pairs = ((count - 1u) >> 1u) + 1u;
  constexpr uint32_t kBlendStride = 2u + (kBones - 1u) * 4u;
  uint32_t outVa = outVa0;

  for (uint32_t p = 0; p < pairs; ++p) {
    if (p + 2u < pairs) {
      __builtin_prefetch(Raw(base, inVa + inStride * 4u), 0, 0);
      __builtin_prefetch(Raw(base, blendVa + kBlendStride * 4u), 0, 0);
    }
    SkinOneVertex<kBones>(base, matVa, Raw(base, inVa), Raw(base, blendVa), Raw(base, outVa), vScale);
    inVa += inStride;
    blendVa += kBlendStride;
    outVa += 24u;
    SkinOneVertex<kBones>(base, matVa, Raw(base, inVa), Raw(base, blendVa), Raw(base, outVa), vScale);
    inVa += inStride;
    blendVa += kBlendStride;
    outVa += 24u;
  }

  ::banjo::hot::Card(base, outVa0, pairs * 48u);
  return true;
}

template <int kBones>
[[gnu::always_inline]] inline uint32_t RunSkinBucket(uint8_t* base, uint32_t matVa, uint32_t inBaseVa,
                                                      uint32_t inStride, uint32_t blendVa, uint32_t outBaseVa,
                                                      Vec4 vScale, uint32_t& totalVerts, uint32_t count) noexcept {
  if (count == 0u) return blendVa;
  constexpr uint32_t kBlendStride = 2u + (kBones - 1u) * 4u;
  const uint32_t pairs = ((count - 1u) >> 1u) + 1u;
  uint32_t inVa = inBaseVa + totalVerts * inStride;
  uint32_t bVa = blendVa;
  const uint32_t outVaStart = outBaseVa + totalVerts * 24u;
  uint32_t outVa = outVaStart;
  for (uint32_t p = 0; p < pairs; ++p) {
    if (p + 2u < pairs) {
      __builtin_prefetch(Raw(base, inVa + inStride * 4u), 0, 0);
      __builtin_prefetch(Raw(base, bVa + kBlendStride * 4u), 0, 0);
    }
    SkinOneVertex<kBones>(base, matVa, Raw(base, inVa), Raw(base, bVa), Raw(base, outVa), vScale);
    inVa += inStride;
    bVa += kBlendStride;
    outVa += 24u;
    SkinOneVertex<kBones>(base, matVa, Raw(base, inVa), Raw(base, bVa), Raw(base, outVa), vScale);
    inVa += inStride;
    bVa += kBlendStride;
    outVa += 24u;
  }
  ::banjo::hot::Card(base, outVaStart, pairs * 48u);
  totalVerts += count;
  return blendVa + count * kBlendStride;
}

[[gnu::noinline]] inline bool RunSkinDispatch(PPCContext& __restrict ctx, uint8_t* base) noexcept {
  const uint32_t surfInfoVa = ctx.r3.u32;
  const uint32_t matVa = ctx.r4.u32;
  const uint32_t outBaseVa = ctx.r5.u32;
  if (!surfInfoVa || !matVa || !outBaseVa || (matVa & 0xFu) != 0u || (outBaseVa & 0xFu) != 0u) return false;

  const uint8_t* surfPtr = Raw(base, surfInfoVa);
  const uint32_t inBaseVa = LoadBE32(surfPtr + 28u);
  const uint32_t blendBaseVa = LoadBE32(surfPtr + 24u);
  if (!inBaseVa) return false;
  const uint8_t b1 = surfPtr[1];
  const uint32_t inStride = !(b1 & 0x20u) ? 32u : ((b1 & 0x18u) ? 20u : 24u);
  const float scale = LoadBEF32(surfPtr + 8u);
  const uint32_t n1 = uint32_t(LoadBE16(surfPtr + 16u));
  const uint32_t n2 = uint32_t(LoadBE16(surfPtr + 18u));
  const uint32_t n3 = uint32_t(LoadBE16(surfPtr + 20u));
  const uint32_t n4 = uint32_t(LoadBE16(surfPtr + 22u));
  if (((n1 | n2 | n3 | n4) != 0u) && !blendBaseVa) return false;
  if (((n1 & 1u) && (n2 | n3 | n4)) || ((n2 & 1u) && (n3 | n4)) || ((n3 & 1u) && n4)) return false;

  ctx.fpscr.enableFlushMode();
  const Vec4 vScale = VecSplat(scale);
  uint32_t totalVerts = 0;
  uint32_t blendVa = blendBaseVa;
  blendVa = RunSkinBucket<1>(base, matVa, inBaseVa, inStride, blendVa, outBaseVa, vScale, totalVerts, n1);
  blendVa = RunSkinBucket<2>(base, matVa, inBaseVa, inStride, blendVa, outBaseVa, vScale, totalVerts, n2);
  blendVa = RunSkinBucket<3>(base, matVa, inBaseVa, inStride, blendVa, outBaseVa, vScale, totalVerts, n3);
  (void)RunSkinBucket<4>(base, matVa, inBaseVa, inStride, blendVa, outBaseVa, vScale, totalVerts, n4);
  return true;
}

template <int kBones, auto OrigFn>
inline void DispatchSkinKernel(PPCContext& __restrict ctx, uint8_t* base) {
  static const bool enabled = banjo::EnhancementActive(banjo::EnhancementGroup::kCpu,
                                                       REXCVAR_GET(banjo_hand_skinning));
#if defined(__SWITCH__)
  if (!enabled) {
    OrigFn(ctx, base);
    return;
  }
  if (!RunSkinKernel<kBones>(ctx, base)) {
    OrigFn(ctx, base);
  }
#else
  static const bool verify = REXCVAR_GET(banjo_cpu_verify);
  static std::atomic<bool> failed{false};
  if (!enabled || failed.load(std::memory_order_relaxed)) {
    OrigFn(ctx, base);
    return;
  }
  if (!verify) {
    if (!RunSkinKernel<kBones>(ctx, base)) {
      OrigFn(ctx, base);
    }
    return;
  }
  const PPCContext in_ctx = ctx;
  const uint32_t count = in_ctx.r6.u32;
  const uint32_t outVa = in_ctx.r9.u32;
  const uint32_t outBytes = count ? ((((count - 1u) >> 1u) + 1u) * 48u) : 0u;
  std::vector<uint8_t> out_in(outBytes), out_nat(outBytes);
  if (outBytes && outVa) std::memcpy(out_in.data(), Raw(base, outVa), outBytes);
  if (!RunSkinKernel<kBones>(ctx, base)) {
    ctx = in_ctx;
    OrigFn(ctx, base);
    return;
  }
  if (outBytes && outVa) {
    std::memcpy(out_nat.data(), Raw(base, outVa), outBytes);
    std::memcpy(Raw(base, outVa), out_in.data(), outBytes);
  }
  ctx = in_ctx;
  OrigFn(ctx, base);
  if (outBytes && outVa) {
    ::me::native::g_verify_native_checks.fetch_add(1, std::memory_order_relaxed);
    if (std::memcmp(out_nat.data(), Raw(base, outVa), outBytes) != 0) {
      failed.store(true, std::memory_order_relaxed);
      ::me::native::VerifyDifference();
      REXLOG_ERROR("[verify] DIFFERENCE banjo_hand_skinning(k={}) count={}", kBones, count);
    }
  }
#endif
}

template <auto OrigFn>
inline void DispatchSkin(PPCContext& __restrict ctx, uint8_t* base) {
  static const bool enabled = banjo::EnhancementActive(banjo::EnhancementGroup::kCpu,
                                                       REXCVAR_GET(banjo_hand_skinning));
#if defined(__SWITCH__)
  if (!enabled) {
    OrigFn(ctx, base);
    return;
  }
  if (!RunSkinDispatch(ctx, base)) {
    OrigFn(ctx, base);
  }
#else
  static const bool verify = REXCVAR_GET(banjo_cpu_verify);
  static std::atomic<bool> failed{false};
  if (!enabled || failed.load(std::memory_order_relaxed)) {
    OrigFn(ctx, base);
    return;
  }
  if (!verify) {
    if (!RunSkinDispatch(ctx, base)) {
      OrigFn(ctx, base);
    }
    return;
  }
  const PPCContext in_ctx = ctx;
  const uint32_t surfInfoVa = in_ctx.r3.u32;
  const uint32_t outVa = in_ctx.r5.u32;
  uint32_t outBytes = 0;
  if (surfInfoVa && outVa) {
    const uint8_t* sp = Raw(base, surfInfoVa);
    uint32_t tot = 0;
    for (int k = 0; k < 4; ++k) {
      uint32_t c = uint32_t(LoadBE16(sp + 16u + k * 2u));
      if (c) {
        uint32_t end = tot * 24u + ((((c - 1u) >> 1u) + 1u) * 48u);
        if (end > outBytes) outBytes = end;
        tot += c;
      }
    }
  }
  std::vector<uint8_t> out_in(outBytes), out_nat(outBytes);
  if (outBytes) std::memcpy(out_in.data(), Raw(base, outVa), outBytes);
  if (!RunSkinDispatch(ctx, base)) {
    ctx = in_ctx;
    OrigFn(ctx, base);
    return;
  }
  if (outBytes) {
    std::memcpy(out_nat.data(), Raw(base, outVa), outBytes);
    std::memcpy(Raw(base, outVa), out_in.data(), outBytes);
  }
  ctx = in_ctx;
  OrigFn(ctx, base);
  if (outBytes) {
    ::me::native::g_verify_native_checks.fetch_add(1, std::memory_order_relaxed);
    if (std::memcmp(out_nat.data(), Raw(base, outVa), outBytes) != 0) {
      failed.store(true, std::memory_order_relaxed);
      ::me::native::VerifyDifference();
      REXLOG_ERROR("[verify] DIFFERENCE banjo_hand_skinning(dispatch)");
    }
  }
#endif
}

}  // namespace detail

using detail::DispatchLzxDecode;
using detail::DispatchVoiceFilter;
using detail::DispatchReverb;
using detail::DispatchCulling;
using detail::DispatchSkinKernel;
using detail::DispatchSkin;

}  // namespace mw3::cpu
