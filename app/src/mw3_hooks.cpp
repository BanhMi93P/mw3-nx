// MW3 host CRT, error logging, and Worker2 anti-spin hooks.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <csetjmp>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <thread>
#include <unordered_map>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/memory/utils.h>
#include <rex/ppc/func.h>
#include <rex/system/xmemory.h>

#include "cpu/mw3_hand_natives.h"
#include "mw3_startup_overlay.h"
#include "renut_engine/gpu/backend/render_thread.h"

namespace {

inline const uint8_t *GuestRaw(const uint8_t *base, uint32_t va) {
  return base + va + rex::memory::detail::PhysicalHostOffset(va);
}

inline uint8_t *GuestRaw(uint8_t *base, uint32_t va) {
  return base + va + rex::memory::detail::PhysicalHostOffset(va);
}

std::string_view SafeGuestString(const uint8_t *base, uint32_t va) {
  if (!va)
    return "<null>";
  const char *p = reinterpret_cast<const char *>(GuestRaw(base, va));
  size_t len = 0;
  while (len < 512 && p[len] != '\0')
    ++len;
  return std::string_view(p, len);
}

} // namespace

#ifdef MW3_BUILD_MP
constexpr uint32_t kMw3ClientUiBase = 0x82713610u;
constexpr uint32_t kMw3ClientUiStride = 484u;
constexpr uint32_t kMw3OffKeyCatchers = 84u;
constexpr uint32_t kMw3OffConnState = 92u;
constexpr uint32_t kMw3ConnActive = 10u;
constexpr uint32_t kMw3MaxLocalClients = 4u;
constexpr uint32_t kMw3CgArrayPtr = 0x8263EE60u;
constexpr uint32_t kMw3CgStride = 0x105A80u;
constexpr uint32_t kMw3CgOffPmType = 0x0004u;
constexpr uint32_t kMw3CgOffOtherFlags = 0x0010u;
constexpr uint32_t kMw3CgOffDemoOrSpec = 0x333Cu;
constexpr uint32_t kMw3CgOffNextSnap = 0x335Cu;
constexpr uint32_t kMw3CgOffInKillCam = 0x77B08u;
#define MW3_HOOK_MEMSET sub_82558350
#define MW3_HOOK_MEMMOVE sub_82558490
#define MW3_HOOK_MEMCPY sub_82558550
#define MW3_HOOK_FLOOR sub_82558180
#define MW3_HOOK_POW sub_8255AB48
#define MW3_HOOK_COM_ERROR sub_822A17F8
#define MW3_IMP_COM_ERROR __imp__sub_822A17F8
#define MW3_HOOK_SYS_ERROR sub_82360158
#define MW3_IMP_SYS_ERROR __imp__sub_82360158
#define MW3_HOOK_GPU_MEMMOVE sub_82409888
#define MW3_HOOK_WORKER2 sub_824377A0
#define MW3_W2_GET_SETJMP __imp__sub_822AF038
#define MW3_W2_ERR_CLEANUP __imp__sub_8229F530
#define MW3_W2_WAIT_EVENT __imp__sub_822AF050
#define MW3_W2_NOTIFY_IDLE __imp__sub_822AF098
#define MW3_W2_PROCESS_CMD __imp__sub_82436820
#define MW3_W2_CMDLIST_VA 0x83EEDC74u
#define MW3_W2_TABLE_VA 0x825BBF78u
#define MW3_HOOK_WEIGHT_CMP sub_821F95C8
constexpr uint32_t kMw3WeightTableVa = 0x83CE3500u;
#else
constexpr uint32_t kMw3ClientUiBase = 0x8275E560u;
constexpr uint32_t kMw3ClientUiStride = 408u;
constexpr uint32_t kMw3OffKeyCatchers = 4u;
constexpr uint32_t kMw3OffConnState = 12u;
constexpr uint32_t kMw3ConnActive = 6u;
constexpr uint32_t kMw3MaxLocalClients = 2u;
#define MW3_HOOK_MEMSET sub_824C9E80
#define MW3_HOOK_MEMMOVE sub_824C9F20
#define MW3_HOOK_MEMCPY sub_824C9FE0
#define MW3_HOOK_FLOOR sub_824C9C10
#define MW3_HOOK_POW sub_824CCF98
#define MW3_HOOK_COM_ERROR sub_8229F290
#define MW3_IMP_COM_ERROR __imp__sub_8229F290
#define MW3_HOOK_SYS_ERROR sub_82334410
#define MW3_IMP_SYS_ERROR __imp__sub_82334410
#define MW3_HOOK_GPU_MEMMOVE sub_823DEF28
#define MW3_HOOK_WORKER2 sub_8240D040
#define MW3_W2_GET_SETJMP __imp__sub_822A6678
#define MW3_W2_ERR_CLEANUP __imp__sub_8229D290
#define MW3_W2_WAIT_EVENT __imp__sub_822A6690
#define MW3_W2_NOTIFY_IDLE __imp__sub_822A66D8
#define MW3_W2_PROCESS_CMD __imp__sub_8240C0C0
#define MW3_W2_CMDLIST_VA 0x8426D574u
#define MW3_W2_TABLE_VA 0x82522EE8u
#define MW3_HOOK_WEIGHT_CMP sub_82189290
constexpr uint32_t kMw3WeightTableVa = 0x84062E80u;
#endif

inline bool TouchesPhysicalView(uint32_t addr, uint32_t len) noexcept {
  const uint64_t end = uint64_t(addr) + len;
  if (end <= 0x7F000000ull)
    return false;
  if (addr >= 0x80000000u && end <= 0xA0000000ull)
    return false;
  return true;
}

static std::atomic<uint8_t *> g_mw3_guest_base{nullptr};

inline bool IsValidGuestPtr(uint32_t va) noexcept {
  return va >= 0x00010000u && va <= 0xFFF00000u;
}

void Mw3SetGuestBase(uint8_t *base) {
  g_mw3_guest_base.store(base, std::memory_order_release);
}

bool Mw3IsInGameplay(uint32_t player_index) {
  uint8_t *base = g_mw3_guest_base.load(std::memory_order_acquire);
  if (!base)
    return false;
  const uint32_t idx = player_index < kMw3MaxLocalClients ? player_index : 0u;
  const uint32_t client_va = kMw3ClientUiBase + idx * kMw3ClientUiStride;
  const uint32_t catchers =
      rex::memory::load_and_swap<uint32_t>(GuestRaw(base, client_va + kMw3OffKeyCatchers));
  const uint32_t conn_state =
      rex::memory::load_and_swap<uint32_t>(GuestRaw(base, client_va + kMw3OffConnState));
  bool in_game = conn_state >= kMw3ConnActive && (catchers & 0x10u) == 0u;
#ifdef MW3_BUILD_MP
  uint32_t cg_array = 0;
  uint32_t pm_type = 0;
  uint32_t in_killcam = 0;
  uint32_t demo_or_spec = 0;
  uint32_t other_flags = 0;
  uint32_t next_snap = 0;
  uint32_t snap_pm_type = 0;
  uint32_t snap_other_flags = 0;
  if (in_game) {
    cg_array = rex::memory::load_and_swap<uint32_t>(GuestRaw(base, kMw3CgArrayPtr));
    const uint64_t cg_va64 = uint64_t(cg_array) + uint64_t(idx) * kMw3CgStride;
    if (IsValidGuestPtr(cg_array) && cg_va64 + kMw3CgOffInKillCam + 4ull <= 0xFFF00000ull) {
      const uint32_t cg_va = static_cast<uint32_t>(cg_va64);
      next_snap = rex::memory::load_and_swap<uint32_t>(GuestRaw(base, cg_va + kMw3CgOffNextSnap));
      in_killcam = rex::memory::load_and_swap<uint32_t>(GuestRaw(base, cg_va + kMw3CgOffInKillCam));
      demo_or_spec = rex::memory::load_and_swap<uint32_t>(GuestRaw(base, cg_va + kMw3CgOffDemoOrSpec));
      pm_type = rex::memory::load_and_swap<uint32_t>(GuestRaw(base, cg_va + kMw3CgOffPmType));
      other_flags = rex::memory::load_and_swap<uint32_t>(GuestRaw(base, cg_va + kMw3CgOffOtherFlags));
      if (IsValidGuestPtr(next_snap)) {
        snap_pm_type =
            rex::memory::load_and_swap<uint32_t>(GuestRaw(base, next_snap + kMw3CgOffPmType));
        snap_other_flags =
            rex::memory::load_and_swap<uint32_t>(GuestRaw(base, next_snap + kMw3CgOffOtherFlags));
        const bool dead_or_spec =
            (in_killcam != 0u) || (demo_or_spec != 0u) ||
            ((other_flags & 0x800u) != 0u) || ((snap_other_flags & 0x800u) != 0u) ||
            (pm_type == 5u) || (pm_type == 6u) || (pm_type >= 8u) ||
            (snap_pm_type == 5u) || (snap_pm_type == 6u) || (snap_pm_type >= 8u);
        in_game = !dead_or_spec;
      } else {
        in_game = false;
      }
    } else {
      in_game = false;
    }
  }
  if (idx == 0u) {
    static std::atomic<int8_t> s_last_state{-1};
    static std::atomic<uint32_t> s_log_count{0};
    const int8_t cur = in_game ? 1 : 0;
    const int8_t prev = s_last_state.load(std::memory_order_relaxed);
    if (cur != prev && s_last_state.exchange(cur, std::memory_order_relaxed) != cur &&
        s_log_count.fetch_add(1u, std::memory_order_relaxed) < 32u) {
      REXLOG_INFO(
          "[MW3 Input] gameplay={} (connState={}, catchers=0x{:X}, cg=0x{:X}, pmType={}, snapPm={}, killcam={}, demo={}, oflags=0x{:X}, snapOflags=0x{:X}, snap=0x{:X})",
          in_game, conn_state, catchers, cg_array, pm_type, snap_pm_type, in_killcam, demo_or_spec,
          other_flags, snap_other_flags, next_snap);
    }
  }
#else
  if (idx == 0u) {
    static std::atomic<int8_t> s_last_state{-1};
    static std::atomic<uint32_t> s_log_count{0};
    const int8_t cur = in_game ? 1 : 0;
    const int8_t prev = s_last_state.load(std::memory_order_relaxed);
    if (cur != prev && s_last_state.exchange(cur, std::memory_order_relaxed) != cur &&
        s_log_count.fetch_add(1u, std::memory_order_relaxed) < 24u) {
      REXLOG_INFO("[MW3 Input] gameplay={} (connState={}, catchers=0x{:X})",
                  in_game, conn_state, catchers);
    }
  }
#endif
  return in_game;
}

// void* memset(void* dst, int val, size_t len)
REX_HOOK_RAW(MW3_HOOK_MEMSET) {
  const uint32_t dst = ctx.r3.u32;
  const uint32_t val = ctx.r4.u32 & 0xFFu;
  const uint32_t len = ctx.r5.u32;
  if (dst && len) {
    std::memset(GuestRaw(base, dst), static_cast<int>(val), len);
    if (TouchesPhysicalView(dst, len))
      rex::memory::MarkStoreCardsAt(base, dst, len);
  }
  ctx.r3.u64 = dst;
}

// void* memcpy(void* dst, const void* src, size_t len)
REX_HOOK_RAW(MW3_HOOK_MEMCPY) {
  const uint32_t dst = ctx.r3.u32;
  const uint32_t src = ctx.r4.u32;
  const uint32_t len = ctx.r5.u32;
  if (dst && src && len && dst != src) {
    if (!TouchesPhysicalView(dst, len) && !TouchesPhysicalView(src, len) &&
        (uint64_t(dst) + len <= uint64_t(src) || uint64_t(src) + len <= uint64_t(dst)))
      std::memcpy(GuestRaw(base, dst), GuestRaw(base, src), len);
    else
      std::memmove(GuestRaw(base, dst), GuestRaw(base, src), len);
    if (TouchesPhysicalView(dst, len))
      rex::memory::MarkStoreCardsAt(base, dst, len);
  }
  ctx.r3.u64 = dst;
}

// void* memmove(void* dst, const void* src, size_t len)
REX_HOOK_RAW(MW3_HOOK_MEMMOVE) {
  const uint32_t dst = ctx.r3.u32;
  const uint32_t src = ctx.r4.u32;
  const uint32_t len = ctx.r5.u32;
  if (dst && src && len && dst != src) {
    std::memmove(GuestRaw(base, dst), GuestRaw(base, src), len);
    if (TouchesPhysicalView(dst, len))
      rex::memory::MarkStoreCardsAt(base, dst, len);
  }
  ctx.r3.u64 = dst;
}

// double floor(double x)
REX_HOOK_RAW(MW3_HOOK_FLOOR) {
  ctx.f1.f64 = std::floor(ctx.f1.f64);
}

// double pow(double x, double y)
REX_HOOK_RAW(MW3_HOOK_POW) {
  ctx.f1.f64 = std::pow(ctx.f1.f64, ctx.f2.f64);
}

// Fast asset/weight comparator (sub_82189290 SP / sub_821F95C8 MP): 147 samples on Database thread.
REX_HOOK_RAW(MW3_HOOK_WEIGHT_CMP) {
  const uint32_t lhs_idx = ctx.r3.u32;
  const uint32_t rhs_idx = ctx.r4.u32;
  const uint32_t a =
      rex::memory::load_and_swap<uint32_t>(GuestRaw(base, kMw3WeightTableVa + (lhs_idx << 2)));
  const uint32_t b =
      rex::memory::load_and_swap<uint32_t>(GuestRaw(base, kMw3WeightTableVa + (rhs_idx << 2)));
  const uint32_t diff = a - b;
  if (diff != 0u) {
    ctx.r3.u64 = (diff >> 31);
  } else {
    ctx.r3.u64 = lhs_idx < rhs_idx ? 1u : 0u;
  }
}

// void GPU_MemoryMove(void* dst, const void* src, uint32_t size, BOOL flush)
// MW3 streams/defragments texture pool pages through XDK GPUMemoryMove
// (VS_MemoryMove_MemoryMoveVS, vs_67984546499d1b2a) via GPU memexport.
// Because that sample shader is not in the static shader cache, memexport
// draws are dropped as "no host shader", leaving destination texture pages
// uncopied. Execute the 64-byte-aligned raw move on CPU after draining any
// queued render-thread work that might still read dst, and invalidate store
// cards for both dst and its 0xA0000000 physical alias.
REX_HOOK_RAW(MW3_HOOK_GPU_MEMMOVE) {
  const uint32_t dst = ctx.r3.u32;
  const uint32_t src = ctx.r4.u32;
  const uint32_t raw_len = ctx.r5.u32;
  const uint32_t len = raw_len & ~63u;
  if (dst && src && len && dst != src) {
    static uint32_t s_log = 0;
    if (s_log++ < 5) {
      REXLOG_INFO("[MW3 GpuMemMove] dst={:08X} src={:08X} len={} (raw={}) last={}",
                  dst, src, len, raw_len, ctx.r6.u32);
    }
    renut::gpu::render_thread::Drain();
    std::memmove(GuestRaw(base, dst), GuestRaw(base, src), len);
    rex::memory::MarkStoreCardsAt(base, dst, len);
    const uint32_t phys =
        (dst & 0x1FFFFFFFu) +
        static_cast<uint32_t>(rex::memory::detail::PhysicalHostOffset(dst));
    if (phys < 0x20000000u) {
      const uint32_t phys_len = std::min(len, 0x20000000u - phys);
      rex::memory::MarkStoreCardsAt(base, 0xA0000000u + phys, phys_len);
    }
  }
}

// void Com_Error(errorParm_t code, const char* fmt, ...)
REX_EXTERN(MW3_IMP_COM_ERROR);
REX_HOOK_RAW(MW3_HOOK_COM_ERROR) {
  REXLOG_ERROR("[MW3 Com_Error] code={} fmt={}", ctx.r3.u32,
               SafeGuestString(base, ctx.r4.u32));
  MW3_IMP_COM_ERROR(ctx, base);
}

// void Sys_Error(const char* fmt, ...)
REX_EXTERN(MW3_IMP_SYS_ERROR);
REX_HOOK_RAW(MW3_HOOK_SYS_ERROR) {
  REXLOG_ERROR("[MW3 Sys_Error] fmt={}", SafeGuestString(base, ctx.r3.u32));
  MW3_IMP_SYS_ERROR(ctx, base);
}

#ifndef MW3_BUILD_MP
namespace {

inline uint32_t GuestReadU32(const uint8_t *base, uint32_t va) {
  return rex::memory::load_and_swap<uint32_t>(GuestRaw(base, va));
}

inline void GuestWriteU32(uint8_t *base, uint32_t va, uint32_t val) {
  rex::memory::store_and_swap<uint32_t>(GuestRaw(base, va), val);
  rex::memory::MarkStoreCardsAt(base, va, 4u);
}

// Guard ODE dxProcessIslands (sub_82283268) against dangling dxJointNode
// entries whose joint pointer (+0) is null/invalid. Unlinks broken nodes from
// body->firstjoint (+20) before stepping so it cannot dereference g_store_cards
// at guest page 0.
void SanitizeOdeWorldJoints(uint8_t *base, uint32_t world_va) {
  if (world_va < 0x10000u)
    return;
  uint32_t body_va = GuestReadU32(base, world_va + 0);
  uint32_t unlinked_total = 0;
  for (uint32_t body_guard = 0; body_va >= 0x10000u && body_guard < 4096u;
       ++body_guard) {
    uint32_t prev_link_va = body_va + 20u;
    uint32_t jn_va = GuestReadU32(base, prev_link_va);
    for (uint32_t jn_guard = 0; jn_guard < 1024u; ++jn_guard) {
      if (jn_va == 0u)
        break;
      if (jn_va < 0x10000u) {
        GuestWriteU32(base, prev_link_va, 0u);
        ++unlinked_total;
        break;
      }
      const uint32_t joint_va = GuestReadU32(base, jn_va + 0);
      const uint32_t next_va = GuestReadU32(base, jn_va + 12);
      if (joint_va < 0x10000u) {
        GuestWriteU32(base, prev_link_va, next_va);
        ++unlinked_total;
        jn_va = next_va;
        continue;
      }
      prev_link_va = jn_va + 12u;
      jn_va = next_va;
    }
    body_va = GuestReadU32(base, body_va + 0);
  }
  if (unlinked_total > 0) {
    static uint32_t s_log_count = 0;
    if (s_log_count < 16u) {
      ++s_log_count;
      REXLOG_WARN(
          "[MW3 ODE] Unlinked {} null/invalid joint node(s) in world {:08X}",
          unlinked_total, world_va);
    }
  }
}

} // namespace

// dWorldQuickStep(world, stepsize) wrapper -> calls sub_82283268
// (dxProcessIslands)
REX_EXTERN(__imp__sub_8227F3B0);
REX_HOOK_RAW(sub_8227F3B0) {
  SanitizeOdeWorldJoints(base, ctx.r3.u32);
  __imp__sub_8227F3B0(ctx, base);
}

// Fix ReXGlue fake-switch __builtin_trap() in SP state-machine dispatcher sub_821D0C50:
//   r11 = *(u32*)(r3 + 64)
//   r9  = *(u32*)(r3 + 8)
//   r11 = *(u32*)(r3 + ((r11 + 4) << 2))
//   r10 = *(u32*)(0x82512210 + (r9 << 2))
//   r8  = *(u32*)(r10 + r11 * 28)
//   mtctr r8; bctr
REX_HOOK_RAW(sub_821D0C50) {
  const uint32_t obj_va = ctx.r3.u32;
  if (!IsValidGuestPtr(obj_va))
    return;
  const uint32_t depth = GuestReadU32(base, obj_va + 64u);
  const uint32_t table_idx = GuestReadU32(base, obj_va + 8u);
  const uint32_t state_off = (depth + 4u) << 2;
  const uint32_t state_va = obj_va + state_off;
  const uint32_t table_entry_va = 0x82512210u + (table_idx << 2);
  if (!IsValidGuestPtr(state_va) || !IsValidGuestPtr(table_entry_va))
    return;
  const uint32_t state = GuestReadU32(base, state_va);
  const uint32_t vtable_va = GuestReadU32(base, table_entry_va);
  const uint32_t fn_slot_va = vtable_va + static_cast<uint32_t>(state * 28u);
  if (!IsValidGuestPtr(vtable_va) || !IsValidGuestPtr(fn_slot_va))
    return;
  const uint32_t fn_va = GuestReadU32(base, fn_slot_va);
  ctx.r5.u64 = static_cast<uint32_t>(table_idx << 2);
  ctx.r6.u64 = state_off;
  ctx.r7.s64 = static_cast<int64_t>(static_cast<int32_t>(0x82512210u));
  ctx.r8.u64 = fn_va;
  ctx.r9.s64 = static_cast<int64_t>(static_cast<uint64_t>(state) * 28ull);
  ctx.r10.u64 = vtable_va;
  ctx.r11.u64 = state;
  if (fn_va) {
    if (PPCFunc *fn = rex::runtime::ResolveIndirectFunction(fn_va)) {
      fn(ctx, base);
      return;
    }
    static uint32_t s_missing_logs = 0;
    if (s_missing_logs < 16u) {
      ++s_missing_logs;
      REXLOG_ERROR(
          "[MW3 sub_821D0C50] Unresolved target {:08X} (obj={:08X}, type={}, depth={}, state={})",
          fn_va, obj_va, table_idx, depth, state);
    }
  }
}
#endif

#if defined(__SWITCH__)
#ifdef MW3_BUILD_MP
// UI_StartSingleplayer -> XamLoaderLaunchTitle("default.xex", 0).
// Intercept both direct entry (0x82172CA8) and tail-call thunk (0x822EE118)
// before audio/render teardown and show a clean NRO switch modal.
REX_HOOK_RAW(sub_82172CA8) {
  REXLOG_INFO(
      "[MW3] Intercepted MP -> Singleplayer switch on Switch; showing COD_MW3.nro notice");
  mw3::RequestModeSwitchNotice();
}
REX_HOOK_RAW(sub_822EE118) {
  REXLOG_INFO(
      "[MW3] Intercepted MP -> Singleplayer switch thunk on Switch; showing COD_MW3.nro notice");
  mw3::RequestModeSwitchNotice();
}

REX_EXTERN(__imp__sub_821AD040);
REX_EXTERN(__imp__sub_821ABEC0);
REX_EXTERN(__imp__sub_8232AF18);
REX_EXTERN(__imp__sub_822AE590);
REX_EXTERN(__imp__sub_8243FBC8);
REX_HOOK_RAW(sub_821AD040) {
  if (ctx.r3.u32 != 0u) {
    __imp__sub_821AD040(ctx, base);
    return;
  }
  const uint64_t saved_lr = ctx.lr;
  const uint32_t file_info_va =
      rex::memory::load_and_swap<uint32_t>(GuestRaw(base, 0x8288F780u));
  rex::memory::store_and_swap<uint32_t>(GuestRaw(base, 0x825A3968u), 1u);
  rex::memory::MarkStoreCardsAt(base, 0x825A3968u, 4u);
  ctx.r3.u64 = 0x8288F7B0u;
  ctx.r4.u64 = 0u;
  ctx.r5.u64 = static_cast<uint64_t>(file_info_va + 12u);
  ctx.r8.s64 = static_cast<int64_t>(static_cast<int32_t>(0x825A0000u));
  ctx.r9.s64 = 1;
  ctx.r10.u64 = file_info_va;
  ctx.lr = 0x821AD088u;
  __imp__sub_821ABEC0(ctx, base);
  if (ctx.r3.s32 != 0) {
    __imp__sub_8232AF18(ctx, base);
    ctx.r3.s64 = 1000;
    ctx.lr = 0x821AD09Cu;
    __imp__sub_822AE590(ctx, base);
    __imp__sub_8232AF18(ctx, base);
    __imp__sub_8243FBC8(ctx, base);
  }
  ctx.lr = saved_lr;
}
#else
// UI_StartMultiplayer -> XamLoaderLaunchTitle("default_mp.xex", 0).
// Intercept before audio/render teardown and show a clean NRO switch modal.
REX_HOOK_RAW(sub_82123608) {
  REXLOG_INFO(
      "[MW3] Intercepted SP -> Multiplayer switch on Switch; showing COD_MW3_MP.nro notice");
  mw3::RequestModeSwitchNotice();
}
#endif
#endif

// OPT-2: Worker2 (SP sub_8240D040 / MP sub_824377A0) only handles cmd types 5 and 19.
// When any other queue owned by Worker0/Worker1 is active (*CMDLIST_VA != 0x7FFFFFFF),
// the stock guest loop scans types [first..33], skips every disallowed queue with 0 work,
// and jumps straight back with 0 yields / 0 sleeps, burning 85.3% of a Switch CPU core.
// Back off cleanly with a 50 us sleep after 4 empty active scans so Worker0/1/Main/Server run uncontended.
#if defined(__SWITCH__)
extern "C" void RexSwitchSleepNs(int64_t ns);
#endif

inline std::unordered_map<uint32_t, jmp_buf> &get_jmp_buf_map() {
  static thread_local std::unordered_map<uint32_t, jmp_buf> map;
  return map;
}

namespace {

inline void AtomicAddGuestU32(uint8_t *base, uint32_t va, int32_t delta) {
  auto *ptr = reinterpret_cast<uint32_t *>(GuestRaw(base, va));
  uint32_t cur_be = __atomic_load_n(ptr, __ATOMIC_RELAXED);
  for (;;) {
    const uint32_t cur = __builtin_bswap32(cur_be);
    const uint32_t next_be = __builtin_bswap32(static_cast<uint32_t>(static_cast<int32_t>(cur) + delta));
    if (__atomic_compare_exchange_n(ptr, &cur_be, next_be, true, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
      break;
  }
  rex::memory::MarkStoreCardsAt(base, va, 4u);
}

inline void ClearFirstActiveIfEq(uint8_t *base, uint32_t cmdlist_va, uint32_t expected_type) {
  auto *ptr = reinterpret_cast<uint32_t *>(GuestRaw(base, cmdlist_va));
  uint32_t cur_be = __atomic_load_n(ptr, __ATOMIC_RELAXED);
  const uint32_t sentinel_be = __builtin_bswap32(0x7FFFFFFFu);
  for (;;) {
    if (__builtin_bswap32(cur_be) != expected_type)
      break;
    if (__atomic_compare_exchange_n(ptr, &cur_be, sentinel_be, true, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
      rex::memory::MarkStoreCardsAt(base, cmdlist_va, 4u);
      break;
    }
  }
}

inline uint32_t GuestLoadU32(const uint8_t *base, uint32_t va) {
  return rex::memory::load_and_swap<uint32_t>(GuestRaw(base, va));
}

} // namespace

REX_EXTERN(MW3_W2_GET_SETJMP);
REX_EXTERN(MW3_W2_ERR_CLEANUP);
REX_EXTERN(MW3_W2_WAIT_EVENT);
REX_EXTERN(MW3_W2_NOTIFY_IDLE);
REX_EXTERN(MW3_W2_PROCESS_CMD);

REX_HOOK_RAW(MW3_HOOK_WORKER2) {
  REXLOG_INFO("[MW3] Worker2 anti-spin hook active");
  const uint32_t saved_r1 = ctx.r1.u32;
  ctx.r1.u32 = saved_r1 - 160u;
  rex::memory::store_and_swap<uint32_t>(GuestRaw(base, ctx.r1.u32), saved_r1);

  ctx.r3.s64 = 2;
  MW3_W2_GET_SETJMP(ctx, base);
  const PPCContext env = ctx;
  if (setjmp(::get_jmp_buf_map()[ctx.r3.u32]) != 0) {
    ctx = env;
    ctx.r3.s64 = 1;
    MW3_W2_ERR_CLEANUP(ctx, base);
  } else {
    ctx.r3.s64 = 0;
  }

  constexpr uint32_t kCmdListVa = MW3_W2_CMDLIST_VA;
  constexpr uint32_t kTableVa = MW3_W2_TABLE_VA;
  uint32_t idle_spins = 0;

wait_event:
  idle_spins = 0;
  AtomicAddGuestU32(base, kCmdListVa + 8u, 1);
  MW3_W2_WAIT_EVENT(ctx, base);
  AtomicAddGuestU32(base, kCmdListVa + 8u, -1);
  uint32_t signaled_wake = 1u;

  for (;;) {
    uint32_t did_work = 0u;
    const int32_t cur = static_cast<int32_t>(GuestLoadU32(base, kTableVa));
    if (cur >= 0) {
      const uint8_t allowed = *GuestRaw(base, kTableVa + 144u + static_cast<uint32_t>(cur));
      const int32_t count = static_cast<int32_t>(
          GuestLoadU32(base, kCmdListVa + 28u + (static_cast<uint32_t>(cur) << 7)));
      if (allowed != 0u && count > 0) {
        ctx.r3.u64 = static_cast<uint32_t>(cur);
        ctx.r4.s64 = 0;
        MW3_W2_PROCESS_CMD(ctx, base);
        if (ctx.r3.s32 != 0) {
          did_work = 1u;
          do {
            ctx.r3.u64 = static_cast<uint32_t>(cur);
            ctx.r4.s64 = 0;
            MW3_W2_PROCESS_CMD(ctx, base);
          } while (ctx.r3.s32 != 0);
        }
        if (did_work != 0u) {
          idle_spins = 0;
          ClearFirstActiveIfEq(base, kCmdListVa, static_cast<uint32_t>(cur));
          continue;
        }
      }
    }

    const uint32_t raw_first = GuestLoadU32(base, kCmdListVa);
    const int32_t first_active = (raw_first == 0x7FFFFFFFu) ? 0 : static_cast<int32_t>(raw_first);
    int32_t q = first_active;
    bool restarted = false;
    while (q < 34) {
      const uint8_t allowed = *GuestRaw(base, kTableVa + 144u + static_cast<uint32_t>(q));
      if (allowed != 0u) {
        const int32_t count = static_cast<int32_t>(
            GuestLoadU32(base, kCmdListVa + 28u + (static_cast<uint32_t>(q) << 7)));
        if (count > 0) {
          ctx.r3.u64 = static_cast<uint32_t>(q);
          ctx.r4.s64 = 0;
          MW3_W2_PROCESS_CMD(ctx, base);
          if (ctx.r3.s32 != 0) {
            for (;;) {
              const int32_t active_q = static_cast<int32_t>(GuestLoadU32(base, kCmdListVa));
              if (active_q < q) {
                idle_spins = 0;
                restarted = true;
                break;
              }
              did_work = 1u;
              ctx.r3.u64 = static_cast<uint32_t>(q);
              ctx.r4.s64 = 0;
              MW3_W2_PROCESS_CMD(ctx, base);
              if (ctx.r3.s32 == 0)
                break;
            }
            if (restarted)
              break;
          }
          if (did_work != 0u) {
            idle_spins = 0;
            ClearFirstActiveIfEq(base, kCmdListVa, static_cast<uint32_t>(q));
            restarted = true;
            break;
          }
        }
        ClearFirstActiveIfEq(base, kCmdListVa, static_cast<uint32_t>(q));
      }
      ++q;
    }
    if (restarted)
      continue;

    if (first_active != 0) {
      if (++idle_spins > 4u) {
#if defined(__SWITCH__)
        RexSwitchSleepNs(50000);
#else
        std::this_thread::yield();
#endif
      }
      continue;
    }
    idle_spins = 0;
    if (signaled_wake != 0u) {
      MW3_W2_NOTIFY_IDLE(ctx, base);
      signaled_wake = 0u;
      continue;
    }
    goto wait_event;
  }
}

#ifdef MW3_BUILD_MP
REX_EXTERN(__imp__sub_824FF178);
REX_HOOK_RAW(sub_824FF178) {
  mw3::cpu::DispatchLzxDecode<__imp__sub_824FF178>(ctx, base);
}

REX_EXTERN(__imp__sub_82357210);
REX_HOOK_RAW(sub_82357210) {
  mw3::cpu::DispatchVoiceFilter<__imp__sub_82357210>(ctx, base);
}

REX_EXTERN(__imp__sub_8250AAB0);
REX_HOOK_RAW(sub_8250AAB0) {
  mw3::cpu::DispatchReverb<__imp__sub_8250AAB0>(ctx, base);
}

REX_EXTERN(__imp__sub_823FE448);
REX_HOOK_RAW(sub_823FE448) {
  mw3::cpu::DispatchCulling<0x83D0016Cu, __imp__sub_823FE448>(ctx, base);
}

REX_EXTERN(__imp__sub_8241A5C0);
REX_HOOK_RAW(sub_8241A5C0) {
  mw3::cpu::DispatchSkin<__imp__sub_8241A5C0>(ctx, base);
}

REX_EXTERN(__imp__sub_82418F20);
REX_HOOK_RAW(sub_82418F20) {
  mw3::cpu::DispatchSkinKernel<1, __imp__sub_82418F20>(ctx, base);
}

REX_EXTERN(__imp__sub_824191F8);
REX_HOOK_RAW(sub_824191F8) {
  mw3::cpu::DispatchSkinKernel<2, __imp__sub_824191F8>(ctx, base);
}

REX_EXTERN(__imp__sub_82419568);
REX_HOOK_RAW(sub_82419568) {
  mw3::cpu::DispatchSkinKernel<3, __imp__sub_82419568>(ctx, base);
}

REX_EXTERN(__imp__sub_82419970);
REX_HOOK_RAW(sub_82419970) {
  mw3::cpu::DispatchSkinKernel<4, __imp__sub_82419970>(ctx, base);
}
#else
REX_EXTERN(__imp__sub_82472858);
REX_HOOK_RAW(sub_82472858) {
  mw3::cpu::DispatchLzxDecode<__imp__sub_82472858>(ctx, base);
}

REX_EXTERN(__imp__sub_8232D390);
REX_HOOK_RAW(sub_8232D390) {
  mw3::cpu::DispatchVoiceFilter<__imp__sub_8232D390>(ctx, base);
}

REX_EXTERN(__imp__sub_8247E168);
REX_HOOK_RAW(sub_8247E168) {
  mw3::cpu::DispatchReverb<__imp__sub_8247E168>(ctx, base);
}

REX_EXTERN(__imp__sub_823D3B80);
REX_HOOK_RAW(sub_823D3B80) {
  mw3::cpu::DispatchCulling<0x8407FAECu, __imp__sub_823D3B80>(ctx, base);
}

REX_EXTERN(__imp__sub_823EFD38);
REX_HOOK_RAW(sub_823EFD38) {
  mw3::cpu::DispatchSkin<__imp__sub_823EFD38>(ctx, base);
}

REX_EXTERN(__imp__sub_823EE698);
REX_HOOK_RAW(sub_823EE698) {
  mw3::cpu::DispatchSkinKernel<1, __imp__sub_823EE698>(ctx, base);
}

REX_EXTERN(__imp__sub_823EE970);
REX_HOOK_RAW(sub_823EE970) {
  mw3::cpu::DispatchSkinKernel<2, __imp__sub_823EE970>(ctx, base);
}

REX_EXTERN(__imp__sub_823EECE0);
REX_HOOK_RAW(sub_823EECE0) {
  mw3::cpu::DispatchSkinKernel<3, __imp__sub_823EECE0>(ctx, base);
}

REX_EXTERN(__imp__sub_823EF0E8);
REX_HOOK_RAW(sub_823EF0E8) {
  mw3::cpu::DispatchSkinKernel<4, __imp__sub_823EF0E8>(ctx, base);
}
#endif
