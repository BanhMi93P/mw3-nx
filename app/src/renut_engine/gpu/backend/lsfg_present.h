// Copyright 2026 StevensND / nfsmw-nx contributors, PalindromicBreadLoaf, Bánh Mì
// SPDX-License-Identifier: GPL-3.0-or-later
//
// LSFG (Lossless Scaling Frame Generation) runtime bridge for MW3 / reNut on deko3d.
#pragma once

#include <atomic>
#include <cstdint>
#include <string>

// Active real-FPS cap while LSFG is presenting generated frames (30 / 25 / 20), or 0 when inactive.
extern std::atomic<int> g_renut_lsfg_hold_fps;

namespace plume {
class RenderFramebuffer;
class RenderTexture;
}  // namespace plume

namespace renut::gpu {
struct VideoState;
}  // namespace renut::gpu

namespace renut::gpu::lsfg_present {

enum class Status {
  NotInstalled,
  ReadyDll,
  Compiling,
  Ready,
  Error,
};

#if defined(RENUT_LSFG)

void Init();
void KickPrepareIfNeeded();
bool Planned();
bool Active();
bool BeforeDraw(VideoState& s, plume::RenderTexture** out_tex,
                plume::RenderFramebuffer** out_fb,
                uint32_t* out_w, uint32_t* out_h);
void SubmitFrame(VideoState& s);
void Drain(VideoState& s);
void Shutdown();

Status GetStatus(int* out_done = nullptr, int* out_total = nullptr);
bool StatusIsError();
std::string StatusText();
std::string RowStatusLabel();
float ShownFps();
float RealFps();

#else

inline void Init() {}
inline void KickPrepareIfNeeded() {}
inline bool Planned() { return false; }
inline bool Active() { return false; }
inline bool BeforeDraw(VideoState&, plume::RenderTexture**, plume::RenderFramebuffer**,
                       uint32_t*, uint32_t*) {
  return false;
}
inline void SubmitFrame(VideoState&) {}
inline void Drain(VideoState&) {}
inline void Shutdown() {}
inline Status GetStatus(int* out_done = nullptr, int* out_total = nullptr) {
  if (out_done) *out_done = 0;
  if (out_total) *out_total = 0;
  return Status::NotInstalled;
}
inline bool StatusIsError() { return false; }
inline std::string StatusText() { return {}; }
inline std::string RowStatusLabel() { return {}; }
inline float ShownFps() { return 0.0f; }
inline float RealFps() { return 0.0f; }

#endif

}  // namespace renut::gpu::lsfg_present
