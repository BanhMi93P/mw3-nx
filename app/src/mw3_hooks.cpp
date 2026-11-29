// MW3 SP host CRT & error logging hooks.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string_view>

#include <rex/hook.h>
#include <rex/logging.h>

namespace {

inline const uint8_t* GuestRaw(const uint8_t* base, uint32_t va) {
  return base + va + (va >= 0xE0000000u ? 0x1000u : 0u);
}

inline uint8_t* GuestRaw(uint8_t* base, uint32_t va) {
  return base + va + (va >= 0xE0000000u ? 0x1000u : 0u);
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

// void* memset(void* dst, int val, size_t len)
REX_HOOK_RAW(sub_824C9E80) {
  const uint32_t dst = ctx.r3.u32;
  const uint32_t val = ctx.r4.u32 & 0xFFu;
  const uint32_t len = ctx.r5.u32;
  if (dst && len)
    std::memset(GuestRaw(base, dst), static_cast<int>(val), len);
  ctx.r3.u64 = dst;
}

// void* memcpy(void* dst, const void* src, size_t len)
REX_HOOK_RAW(sub_824C9FE0) {
  const uint32_t dst = ctx.r3.u32;
  const uint32_t src = ctx.r4.u32;
  const uint32_t len = ctx.r5.u32;
  if (dst && src && len && dst != src)
    std::memmove(GuestRaw(base, dst), GuestRaw(base, src), len);
  ctx.r3.u64 = dst;
}

// void Com_Printf(int channel, const char* fmt, ...)
REX_EXTERN(__imp__sub_8229F290);
REX_HOOK_RAW(sub_8229F290) {
  REXLOG_INFO("[MW3 Print] ch={} fmt={}", ctx.r3.u32, SafeGuestString(base, ctx.r4.u32));
  __imp__sub_8229F290(ctx, base);
}

// void Sys_Error(const char* fmt, ...)
REX_EXTERN(__imp__sub_82334410);
REX_HOOK_RAW(sub_82334410) {
  REXLOG_ERROR("[MW3 Sys_Error] fmt={}", SafeGuestString(base, ctx.r3.u32));
  __imp__sub_82334410(ctx, base);
}
