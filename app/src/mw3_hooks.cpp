// MW3 SP host CRT & error logging hooks.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string_view>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/memory/utils.h>
#include <rex/system/xmemory.h>

namespace {

inline const uint8_t* GuestRaw(const uint8_t* base, uint32_t va) {
  return base + va + rex::memory::detail::PhysicalHostOffset(va);
}

inline uint8_t* GuestRaw(uint8_t* base, uint32_t va) {
  return base + va + rex::memory::detail::PhysicalHostOffset(va);
}

std::string_view SafeGuestString(const uint8_t* base, uint32_t va) {
  if (!va)
    return "<null>";
  const char* p = reinterpret_cast<const char*>(GuestRaw(base, va));
  size_t len = 0;
  while (len < 512 && p[len] != '\0')
    ++len;
  return std::string_view(p, len);
}

}  // namespace

#ifdef MW3_BUILD_MP
#define MW3_HOOK_MEMSET sub_82558350
#define MW3_HOOK_MEMCPY sub_82558550
#define MW3_HOOK_COM_ERROR sub_822A17F8
#define MW3_IMP_COM_ERROR __imp__sub_822A17F8
#define MW3_HOOK_SYS_ERROR sub_82360158
#define MW3_IMP_SYS_ERROR __imp__sub_82360158
#else
#define MW3_HOOK_MEMSET sub_824C9E80
#define MW3_HOOK_MEMCPY sub_824C9FE0
#define MW3_HOOK_COM_ERROR sub_8229F290
#define MW3_IMP_COM_ERROR __imp__sub_8229F290
#define MW3_HOOK_SYS_ERROR sub_82334410
#define MW3_IMP_SYS_ERROR __imp__sub_82334410
#endif

// void* memset(void* dst, int val, size_t len)
REX_HOOK_RAW(MW3_HOOK_MEMSET) {
  const uint32_t dst = ctx.r3.u32;
  const uint32_t val = ctx.r4.u32 & 0xFFu;
  const uint32_t len = ctx.r5.u32;
  if (dst && len) {
    std::memset(GuestRaw(base, dst), static_cast<int>(val), len);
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
    std::memmove(GuestRaw(base, dst), GuestRaw(base, src), len);
    rex::memory::MarkStoreCardsAt(base, dst, len);
  }
  ctx.r3.u64 = dst;
}

// void Com_Error(errorParm_t code, const char* fmt, ...)
REX_EXTERN(MW3_IMP_COM_ERROR);
REX_HOOK_RAW(MW3_HOOK_COM_ERROR) {
  REXLOG_ERROR("[MW3 Com_Error] code={} fmt={}", ctx.r3.u32, SafeGuestString(base, ctx.r4.u32));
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

inline uint32_t GuestReadU32(const uint8_t* base, uint32_t va) {
  return rex::memory::load_and_swap<uint32_t>(GuestRaw(base, va));
}

inline void GuestWriteU32(uint8_t* base, uint32_t va, uint32_t val) {
  rex::memory::store_and_swap<uint32_t>(GuestRaw(base, va), val);
  rex::memory::MarkStoreCardsAt(base, va, 4u);
}

// Guard ODE dxProcessIslands (sub_82283268) against dangling dxJointNode entries whose
// joint pointer (+0) is null/invalid. Unlinks broken nodes from body->firstjoint (+20)
// before stepping so it cannot dereference g_store_cards at guest page 0.
void SanitizeOdeWorldJoints(uint8_t* base, uint32_t world_va) {
  if (world_va < 0x10000u)
    return;
  uint32_t body_va = GuestReadU32(base, world_va + 0);
  uint32_t unlinked_total = 0;
  for (uint32_t body_guard = 0; body_va >= 0x10000u && body_guard < 4096u; ++body_guard) {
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
      REXLOG_WARN("[MW3 ODE] Unlinked {} null/invalid joint node(s) in world {:08X}",
                  unlinked_total, world_va);
    }
  }
}

}  // namespace

// dWorldQuickStep(world, stepsize) wrapper -> calls sub_82283268 (dxProcessIslands)
REX_EXTERN(__imp__sub_8227F3B0);
REX_HOOK_RAW(sub_8227F3B0) {
  SanitizeOdeWorldJoints(base, ctx.r3.u32);
  __imp__sub_8227F3B0(ctx, base);
}
#endif
