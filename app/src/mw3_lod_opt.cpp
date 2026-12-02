// MW3 native XModel LOD, far-object culling, shadow far culling, depth-prepass
// skip flag, and curated Graphics presets (adapted from BO2's ChooseModelVersion).
#include "mw3_lod_opt.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/memory/utils.h>
#include <rex/ppc/context.h>
#include <rex/string.h>

REXCVAR_DEFINE_STRING(
    mw3_gfx_preset, "Very Low", "MW3/Graphics",
    "Graphics preset: Stock, Medium, Low, Very Low, Lowest, or Custom.");

REXCVAR_DEFINE_STRING(
    mw3_far_objects, "Simple", "MW3/Graphics",
    "Far static model mode past Far Draw Distance: Stock (Off), Simple (keep large silhouettes at lowest LOD), or Hide.");

REXCVAR_DEFINE_STRING(
    mw3_far_distance, "1200", "MW3/Graphics",
    "Static model far culling distance (when Far Objects != Stock): Stock, 900, 1200, 1500, 2000, or 3000.");

REXCVAR_DEFINE_DOUBLE(
    mw3_far_simple_size, 0.06, "MW3/Graphics",
    "Minimum reach/distance ratio for Simple far objects to stay rendered (0.0..1.0).")
    .range(0.0, 1.0);

REXCVAR_DEFINE_STRING(
    mw3_model_detail, "Low", "MW3/Graphics",
    "Native XModel LOD aggressiveness: Stock (1.0x), High (1.5x), Medium (2.0x), Low (3.0x), or Lowest (4.0x).");

REXCVAR_DEFINE_STRING(
    mw3_shadow_far_cull, "Aggressive", "MW3/Graphics",
    "Aggressive LOD/distance culling in sun/spot shadow passes: Stock (Off), Medium, or Aggressive.");

REXCVAR_DEFINE_BOOL(
    mw3_skip_depth_prepass, true, "MW3/Graphics",
    "Skip non-stencil scene depth prepass draws and enable Z-write on opaque scene color draws.");

namespace mw3::lod {
namespace {

enum FarMode : int {
  kFarStock = 0,
  kFarSimple = 1,
  kFarHide = 2,
};

enum ShadowCullMode : int {
  kShadowCullStock = 0,
  kShadowCullMedium = 1,
  kShadowCullAggressive = 2,
};

std::atomic<int> g_far_mode{kFarSimple};
std::atomic<float> g_far_dist{1200.0f};
std::atomic<float> g_far_simple_size{0.06f};
std::atomic<float> g_model_factor{3.0f};
std::atomic<int> g_shadow_cull{kShadowCullAggressive};
std::atomic<bool> g_skip_depth_prepass{true};
std::atomic<bool> g_any_lod_opt{true};
std::once_flag g_init_once;

#ifdef MW3_BUILD_MP
constexpr std::array<uint32_t, 4> kStaticModelCalls = {
    0x823EFA3Cu,  // sub_823EF810
    0x823EFE04u,  // sub_823EFC80
    0x823F0078u,  // sub_823EFF38
    0x823F03F0u,  // sub_823F01A8
};
constexpr std::array<uint32_t, 3> kShadowModelCalls = {
    0x823EFE04u,  // sub_823EFC80
    0x823F0078u,  // sub_823EFF38
    0x823F03F0u,  // sub_823F01A8
};
#else
constexpr std::array<uint32_t, 4> kStaticModelCalls = {
    0x823C5174u,  // sub_823C4F48
    0x823C553Cu,  // sub_823C53B8
    0x823C57B0u,  // sub_823C5670
    0x823C5B28u,  // sub_823C58E0
};
constexpr std::array<uint32_t, 3> kShadowModelCalls = {
    0x823C553Cu,  // sub_823C53B8
    0x823C57B0u,  // sub_823C5670
    0x823C5B28u,  // sub_823C58E0
};
#endif

inline const uint8_t *GuestRaw(const uint8_t *base, uint32_t va) noexcept {
  return base + va + rex::memory::detail::PhysicalHostOffset(va);
}

inline float ReadBeFloat(const uint8_t *p) noexcept {
  uint32_t bits = 0;
  std::memcpy(&bits, p, 4);
  bits = __builtin_bswap32(bits);
  float v = 0.0f;
  std::memcpy(&v, &bits, 4);
  return v;
}

inline uint16_t ReadBeU16(const uint8_t *p) noexcept {
  return uint16_t((uint16_t(p[0]) << 8) | uint16_t(p[1]));
}

inline float LodDist(const uint8_t *model, int idx) noexcept {
  return ReadBeFloat(model + 64 + 40 * idx);
}

inline uint16_t LodSurfs(const uint8_t *model, int idx) noexcept {
  return ReadBeU16(model + 64 + 40 * idx + 4);
}

float ComputeReach(const uint8_t *model) noexcept {
  float radius = ReadBeFloat(model + 244);
  if (!std::isfinite(radius) || radius < 0.0f)
    radius = 0.0f;
  float corner_sq = 0.0f;
  for (int axis = 0; axis < 3; ++axis) {
    const float mid = std::fabs(ReadBeFloat(model + 248 + 4 * axis));
    const float half = std::fabs(ReadBeFloat(model + 260 + 4 * axis));
    if (std::isfinite(mid) && std::isfinite(half)) {
      const float m = mid + half;
      corner_sq += m * m;
    }
  }
  const float corner = corner_sq > 0.0f ? std::sqrt(corner_sq) : 0.0f;
  return std::isfinite(corner) ? std::max(radius, corner) : radius;
}

int32_t StockLod(const uint8_t *model, float ramp_dist, float plain_dist,
                 int min_lod, int last_lod) noexcept {
  for (int i = min_lod; i < last_lod; ++i) {
    if (ramp_dist < LodDist(model, i))
      return i;
  }
  if (min_lod <= last_lod && plain_dist < LodDist(model, last_lod))
    return last_lod;
  return -1;
}

bool ContainsCaller(const uint32_t *arr, size_t n, uint32_t lr) noexcept {
  for (size_t i = 0; i < n; ++i) {
    if (arr[i] == lr)
      return true;
  }
  return false;
}

void EnsureInit() noexcept {
  std::call_once(g_init_once, []() { RefreshFromCvars(); });
}

}  // namespace

void RefreshFromCvars() noexcept {
  const std::string far_mode_s = REXCVAR_GET(mw3_far_objects);
  int far_mode = kFarStock;
  if (rex::string::compare_case(far_mode_s.c_str(), "Simple") == 0)
    far_mode = kFarSimple;
  else if (rex::string::compare_case(far_mode_s.c_str(), "Hide") == 0)
    far_mode = kFarHide;

  const std::string far_dist_s = REXCVAR_GET(mw3_far_distance);
  float far_dist = 0.0f;
  if (rex::string::compare_case(far_dist_s.c_str(), "Stock") != 0 &&
      !far_dist_s.empty()) {
    char *end = nullptr;
    const float parsed = std::strtof(far_dist_s.c_str(), &end);
    if (end != far_dist_s.c_str() && *end == '\0' && std::isfinite(parsed) &&
        parsed > 0.0f) {
      far_dist = parsed;
    }
  }

  float simple_size = float(REXCVAR_GET(mw3_far_simple_size));
  if (!std::isfinite(simple_size) || simple_size < 0.0f)
    simple_size = 0.06f;
  else if (simple_size > 1.0f)
    simple_size = 1.0f;

  const std::string detail_s = REXCVAR_GET(mw3_model_detail);
  float factor = 1.0f;
  if (rex::string::compare_case(detail_s.c_str(), "High") == 0)
    factor = 1.5f;
  else if (rex::string::compare_case(detail_s.c_str(), "Medium") == 0)
    factor = 2.0f;
  else if (rex::string::compare_case(detail_s.c_str(), "Low") == 0)
    factor = 3.0f;
  else if (rex::string::compare_case(detail_s.c_str(), "Lowest") == 0)
    factor = 4.0f;

  const std::string shadow_s = REXCVAR_GET(mw3_shadow_far_cull);
  int shadow_cull = kShadowCullStock;
  if (rex::string::compare_case(shadow_s.c_str(), "Medium") == 0)
    shadow_cull = kShadowCullMedium;
  else if (rex::string::compare_case(shadow_s.c_str(), "Aggressive") == 0)
    shadow_cull = kShadowCullAggressive;

  const bool skip_prepass = REXCVAR_GET(mw3_skip_depth_prepass);

  g_far_mode.store(far_mode, std::memory_order_relaxed);
  g_far_dist.store(far_dist, std::memory_order_relaxed);
  g_far_simple_size.store(simple_size, std::memory_order_relaxed);
  g_model_factor.store(factor, std::memory_order_relaxed);
  g_shadow_cull.store(shadow_cull, std::memory_order_relaxed);
  g_skip_depth_prepass.store(skip_prepass, std::memory_order_relaxed);

  const bool any_lod = (far_mode != kFarStock && far_dist > 0.0f) ||
                       (factor > 1.0f) || (shadow_cull != kShadowCullStock);
  g_any_lod_opt.store(any_lod, std::memory_order_relaxed);
}

bool SkipDepthPrepassOn() noexcept {
  EnsureInit();
  return g_skip_depth_prepass.load(std::memory_order_relaxed);
}

int32_t ChooseModelLod(const uint8_t *base, uint32_t model_va, float ramp_dist,
                       float plain_dist, uint32_t caller_lr) noexcept {
  if (!base || model_va < 0x10000u)
    return -1;

  EnsureInit();

  const uint8_t *const model = GuestRaw(base, model_va);
  const int min_lod = std::clamp<int>(int8_t(model[224]), 0, 3);
  const int num_lods = std::clamp<int>(int8_t(model[225]), 0, 4);
  if (num_lods <= 0)
    return -1;
  const int last_lod = num_lods - 1;
  if (min_lod > last_lod)
    return -1;

  if (!g_any_lod_opt.load(std::memory_order_relaxed))
    return StockLod(model, ramp_dist, plain_dist, min_lod, last_lod);

  const int far_mode = g_far_mode.load(std::memory_order_relaxed);
  const float far_dist = g_far_dist.load(std::memory_order_relaxed);
  const float simple_size = g_far_simple_size.load(std::memory_order_relaxed);
  float factor = g_model_factor.load(std::memory_order_relaxed);
  const int shadow_cull = g_shadow_cull.load(std::memory_order_relaxed);

  const bool is_static =
      ContainsCaller(kStaticModelCalls.data(), kStaticModelCalls.size(), caller_lr);
  const bool is_shadow =
      ContainsCaller(kShadowModelCalls.data(), kShadowModelCalls.size(), caller_lr);

  const float reach = ComputeReach(model);

  if (is_shadow && shadow_cull != kShadowCullStock) {
    if (shadow_cull == kShadowCullMedium) {
      if (plain_dist - reach > 1200.0f && reach < 0.08f * plain_dist)
        return -1;
      factor = std::max(factor, 2.0f);
    } else {
      if (plain_dist - reach > 750.0f && reach < 0.12f * plain_dist)
        return -1;
      const int stock = StockLod(model, ramp_dist, plain_dist, min_lod, last_lod);
      return stock >= 0 ? last_lod : -1;
    }
  }

  if (is_static && far_mode != kFarStock && far_dist > 0.0f) {
    if (plain_dist - reach > far_dist) {
      if (far_mode == kFarSimple && reach >= simple_size * plain_dist) {
        const int stock = StockLod(model, ramp_dist, plain_dist, min_lod, last_lod);
        return stock >= 0 ? last_lod : -1;
      }
      return -1;
    }
  }

  const int stock = StockLod(model, ramp_dist, plain_dist, min_lod, last_lod);
  if (stock < 0)
    return -1;

  if (factor <= 1.0f || model[7] > 1)
    return stock;

  constexpr float kReachLong = 256.0f;
  const float effective =
      (reach >= kReachLong ? std::max(ramp_dist - reach, 0.0f) : ramp_dist) *
      factor;

  int chosen = min_lod;
  while (chosen < num_lods && !(effective < LodDist(model, chosen)))
    ++chosen;

  chosen = std::max(chosen, stock);
  if (chosen >= num_lods) {
    if (far_mode != kFarStock && far_dist > 0.0f && plain_dist - reach > far_dist &&
        (far_mode == kFarHide || reach < simple_size * plain_dist)) {
      return -1;
    }
    chosen = last_lod;
    if (last_lod > min_lod && stock < last_lod &&
        LodSurfs(model, last_lod) < LodSurfs(model, last_lod - 1)) {
      chosen = last_lod - 1;
    }
  }

  return std::clamp(chosen, min_lod, last_lod);
}

const std::vector<PresetEntry> &EntriesForPreset(std::string_view preset_name) {
  static const std::unordered_map<std::string, std::vector<PresetEntry>> kPresets = {
      {"Stock",
       {
           {"mw3_far_objects", "Stock"},
           {"mw3_far_distance", "Stock"},
           {"mw3_model_detail", "Stock"},
           {"mw3_shadow_far_cull", "Stock"},
           {"mw3_skip_depth_prepass", "false"},
           {"mw3_gfx_shadows", "Stock"},
           {"mw3_gfx_sun_shadows", "Stock"},
           {"mw3_gfx_spot_shadows", "Stock"},
           {"mw3_gfx_fast_sun_shadow", "Stock"},
           {"mw3_gfx_sun_shadow_scale", "Stock"},
           {"mw3_gfx_dof", "Stock"},
           {"mw3_gfx_glow", "Stock"},
           {"mw3_gfx_distortion", "Stock"},
           {"mw3_gfx_specular", "Stock"},
           {"mw3_gfx_detail_map", "Stock"},
           {"mw3_gfx_fx_marks", "Stock"},
           {"mw3_gfx_fx_clouds", "Stock"},
           {"mw3_gfx_brass", "Stock"},
           {"mw3_gfx_ragdoll", "Stock"},
           {"mw3_gfx_ragdoll_max", "Stock"},
           {"mw3_gfx_mip_bias", "Stock"},
       }},
      {"Medium",
       {
           {"mw3_far_objects", "Simple"},
           {"mw3_far_distance", "2000"},
           {"mw3_model_detail", "High"},
           {"mw3_shadow_far_cull", "Medium"},
           {"mw3_skip_depth_prepass", "false"},
           {"mw3_gfx_shadows", "Stock"},
           {"mw3_gfx_sun_shadows", "Stock"},
           {"mw3_gfx_spot_shadows", "Stock"},
           {"mw3_gfx_fast_sun_shadow", "1"},
           {"mw3_gfx_sun_shadow_scale", "Stock"},
           {"mw3_gfx_dof", "0"},
           {"mw3_gfx_glow", "Stock"},
           {"mw3_gfx_distortion", "0"},
           {"mw3_gfx_specular", "Stock"},
           {"mw3_gfx_detail_map", "Stock"},
           {"mw3_gfx_fx_marks", "Stock"},
           {"mw3_gfx_fx_clouds", "Stock"},
           {"mw3_gfx_brass", "Stock"},
           {"mw3_gfx_ragdoll", "Stock"},
           {"mw3_gfx_ragdoll_max", "Stock"},
           {"mw3_gfx_mip_bias", "Stock"},
       }},
      {"Low",
       {
           {"mw3_far_objects", "Simple"},
           {"mw3_far_distance", "1500"},
           {"mw3_model_detail", "Medium"},
           {"mw3_shadow_far_cull", "Aggressive"},
           {"mw3_skip_depth_prepass", "true"},
           {"mw3_gfx_shadows", "Stock"},
           {"mw3_gfx_sun_shadows", "Stock"},
           {"mw3_gfx_spot_shadows", "0"},
           {"mw3_gfx_fast_sun_shadow", "1"},
           {"mw3_gfx_sun_shadow_scale", "0.5"},
           {"mw3_gfx_dof", "0"},
           {"mw3_gfx_glow", "0"},
           {"mw3_gfx_distortion", "0"},
           {"mw3_gfx_specular", "Stock"},
           {"mw3_gfx_detail_map", "Stock"},
           {"mw3_gfx_fx_marks", "0"},
           {"mw3_gfx_fx_clouds", "Stock"},
           {"mw3_gfx_brass", "Stock"},
           {"mw3_gfx_ragdoll", "Stock"},
           {"mw3_gfx_ragdoll_max", "8"},
           {"mw3_gfx_mip_bias", "Stock"},
       }},
      {"Very Low",
       {
           {"mw3_far_objects", "Simple"},
           {"mw3_far_distance", "1200"},
           {"mw3_model_detail", "Low"},
           {"mw3_shadow_far_cull", "Aggressive"},
           {"mw3_skip_depth_prepass", "true"},
           {"mw3_gfx_shadows", "0"},
           {"mw3_gfx_sun_shadows", "0"},
           {"mw3_gfx_spot_shadows", "0"},
           {"mw3_gfx_fast_sun_shadow", "1"},
           {"mw3_gfx_sun_shadow_scale", "0.5"},
           {"mw3_gfx_dof", "0"},
           {"mw3_gfx_glow", "0"},
           {"mw3_gfx_distortion", "0"},
           {"mw3_gfx_specular", "Stock"},
           {"mw3_gfx_detail_map", "0"},
           {"mw3_gfx_fx_marks", "0"},
           {"mw3_gfx_fx_clouds", "Stock"},
           {"mw3_gfx_brass", "0"},
           {"mw3_gfx_ragdoll", "Stock"},
           {"mw3_gfx_ragdoll_max", "4"},
           {"mw3_gfx_mip_bias", "0.5"},
       }},
      {"Lowest",
       {
           {"mw3_far_objects", "Simple"},
           {"mw3_far_distance", "900"},
           {"mw3_model_detail", "Lowest"},
           {"mw3_shadow_far_cull", "Aggressive"},
           {"mw3_skip_depth_prepass", "true"},
           {"mw3_gfx_shadows", "0"},
           {"mw3_gfx_sun_shadows", "0"},
           {"mw3_gfx_spot_shadows", "0"},
           {"mw3_gfx_fast_sun_shadow", "1"},
           {"mw3_gfx_sun_shadow_scale", "0.25"},
           {"mw3_gfx_dof", "0"},
           {"mw3_gfx_glow", "0"},
           {"mw3_gfx_distortion", "0"},
           {"mw3_gfx_specular", "0"},
           {"mw3_gfx_detail_map", "0"},
           {"mw3_gfx_fx_marks", "0"},
           {"mw3_gfx_fx_clouds", "0"},
           {"mw3_gfx_brass", "0"},
           {"mw3_gfx_ragdoll", "0"},
           {"mw3_gfx_ragdoll_max", "0"},
           {"mw3_gfx_mip_bias", "1.0"},
       }},
  };
  static const std::vector<PresetEntry> kEmpty;
  auto it = kPresets.find(std::string(preset_name));
  return it != kPresets.end() ? it->second : kEmpty;
}

bool IsPresetManagedKey(std::string_view key) noexcept {
  for (const PresetEntry &e : EntriesForPreset("Very Low")) {
    if (key == e.cvar_key)
      return true;
  }
  return false;
}

}  // namespace mw3::lod

#ifdef MW3_BUILD_MP
REX_HOOK_RAW(sub_823507A8) {
  ctx.r3.s64 = mw3::lod::ChooseModelLod(base, ctx.r3.u32, float(ctx.f1.f64),
                                        float(ctx.f2.f64), uint32_t(ctx.lr));
}
#else
REX_HOOK_RAW(sub_82326AE8) {
  ctx.r3.s64 = mw3::lod::ChooseModelLod(base, ctx.r3.u32, float(ctx.f1.f64),
                                        float(ctx.f2.f64), uint32_t(ctx.lr));
}
#endif
