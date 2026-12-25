// mw3-nx: runtime CVARs and frame-rate limiter kept independent of guest addresses
// (defines the CVARs read by banjo_enhancements.cpp, game_menu.cpp, and Renut D3D hooks).

#include <rex/cvar.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <thread>

#include "profiler/profiler.h"
#include "renut_engine/display_sync.h"

// Audio natives (not mapped for MW3 yet)
REXCVAR_DEFINE_BOOL(banjo_native_reverb, false, "MW3/Not built", "Native XAudio reverb (not enabled)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_native_reverb_verify, false, "MW3/Not built", "Verify mode for native XAudio reverb")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_native_xaudio_src, false, "MW3/Not built", "Native XAudio SRC (not enabled)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_native_xaudio_src_verify, false, "MW3/Not built", "Verify mode for native XAudio SRC")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_BOOL(disable_msaa, false, "MW3/Graphics",
                    "Compat key (unused in Renut renderer): msaa_level sets the sample count (1, 2 or 4)");

REXCVAR_DEFINE_STRING(frame_cap, "Off", "MW3/Performance",
                      "Frame rate cap: Off (uncapped) or a target FPS number (e.g. 40, 60)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_STRING(mw3_vsync_mode, "Off", "MW3/Graphics",
                      "VSync / frame pacing mode: Off, 30, 40, or 60");

static std::atomic<int> g_frame_cap_live{-1};
static std::atomic<int> g_vsync_mode_live{-1};

static int ParseFpsString(const std::string &v) {
  if (v.empty() || v == "Off")
    return 0;
  const int n = std::atoi(v.c_str());
  return (n == 30 || n == 40 || n == 60) ? n : 0;
}

int Mw3VsyncTargetFps() {
  const int live = g_vsync_mode_live.load(std::memory_order_relaxed);
  if (live >= 0)
    return live;
  return ParseFpsString(REXCVAR_GET(mw3_vsync_mode));
}

void BlurSetFrameCapLive(int fps) { g_frame_cap_live.store(fps < 0 ? 0 : fps, std::memory_order_relaxed); }

void Mw3ApplyVsyncModeLive(int fps) {
  const int mode = (fps == 30 || fps == 40 || fps == 60) ? fps : 0;
  g_vsync_mode_live.store(mode, std::memory_order_relaxed);
  rex::cvar::SetFlagByName("renut_vsync", mode > 0 ? "true" : "false");
  if (mode == 40) {
    BlurSetFrameCapLive(40);
  } else if (mode == 30 || mode == 60) {
    BlurSetFrameCapLive(0);
  } else {
    const std::string &cap = REXCVAR_GET(frame_cap);
    BlurSetFrameCapLive(cap.empty() || cap == "Off" ? 0 : std::atoi(cap.c_str()));
  }
}

int BlurFrameCapNow() {
  const int live = g_frame_cap_live.load(std::memory_order_relaxed);
  if (live >= 0)
    return live;
  const std::string &v = REXCVAR_GET(frame_cap);
  return v.empty() || v == "Off" ? 0 : std::atoi(v.c_str());
}

std::atomic<int> g_renut_lsfg_hold_fps{0};

void renutFrameLimit() {
  using clock = std::chrono::steady_clock;
  static const int configured = [] {
    const int vsync_fps = Mw3VsyncTargetFps();
    if (vsync_fps == 40)
      return 40;
    const std::string &v = REXCVAR_GET(frame_cap);
    return v.empty() || v == "Off" ? 0 : std::atoi(v.c_str());
  }();
  const int live = g_frame_cap_live.load(std::memory_order_relaxed);
  int fps = live >= 0 ? live : configured;
  const int lsfg_hold = g_renut_lsfg_hold_fps.load(std::memory_order_relaxed);
  if (lsfg_hold > 0 && (fps <= 0 || lsfg_hold < fps))
    fps = lsfg_hold;
  if (fps <= 0) {
    static const bool pacing = banjo::display_sync::FramePacingOn();
    if (pacing)
      banjo::display_sync::WaitForFrameStart();
    return;
  }
  static const bool drain = banjo::display_sync::QueueDrainOn();
  const bool hold = drain && banjo::display_sync::TakeHold();
  constexpr uint64_t kRefreshNs = 16'666'667ull;
  banjo::display_sync::Start();
  static clock::time_point next = clock::now();
  static uint64_t previous_release = 0;
  const clock::time_point wait_start = clock::now();
  clock::time_point now = wait_start;
  const auto frame = std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(1.0 / fps));
  constexpr auto kTail = std::chrono::microseconds(400);
  const auto wait_until = [&](clock::time_point target) {
    for (;;) {
      now = clock::now();
      if (now >= target)
        break;
      if (target - now > kTail)
        std::this_thread::sleep_for(target - now - kTail);
      else
        std::this_thread::yield();
    }
  };
  bool anchored = false;
  uint64_t release = banjo::display_sync::NextRelease(
      uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count()), previous_release,
      uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(frame).count()), &anchored);
  if (release && hold)
    release += kRefreshNs;
  if (release) {
    previous_release = release;
    next = clock::time_point(std::chrono::duration_cast<clock::duration>(std::chrono::nanoseconds(release)));
    wait_until(next);
    banjo::display_sync::NoteRelease(release, anchored);
  } else {
    previous_release = 0;
    next += frame;
    if (next <= now)
      next = now;
    else
      wait_until(next);
  }
  banjo::profiler::RecordLimiterWait(std::chrono::duration<double, std::milli>(clock::now() - wait_start).count());
}

REXCVAR_DEFINE_BOOL(banjo_d3d_api_clear, false, "MW3/Not built", "PM4 renderer Clear markers (unused)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_d3d_api_resolve, false, "MW3/Not built", "PM4 renderer Resolve markers (unused)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_d3d_native_draw_indexed, false, "MW3/Not built", "PM4 renderer native DrawIndexed (unused)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_d3d_native_draw_vertices, false, "MW3/Not built", "PM4 renderer native DrawVertices (unused)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

std::atomic<uint64_t> g_banjo_game_frames{0};

REXCVAR_DEFINE_STRING(profile, "default", "MW3/Profile",
                      "Configuration profile: 'default' or 'safe' (diagnostic fallback)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_STRING(mw3_username, "User", "MW3/Profile",
                      "Player gamertag shown in Multiplayer and Spec Ops (1-15 ASCII chars)");

REXCVAR_DEFINE_BOOL(mw3_bot_warfare, true, "MW3/Mods",
                    "Enable Bot Warfare offline MP bots (COD_MW3_MP.nro)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_INT32(
    mw3_bot_count, 11, "MW3/Mods",
    "Auto-fill bot count for MP Bot Warfare (0 = manual via D-Pad Down menu, default 11 for 6v6)");

REXCVAR_DEFINE_BOOL(mw3_specops_ally_bot, true, "MW3/Mods",
                    "Load optional external .gscbin mods from mods/specops_bots/ in COD_MW3.nro")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

void RenutSaveConfig() {}
