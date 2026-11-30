// MW3 engine graphics dvar bridge: defaults every option to "Stock" (preserving
// the developer's untouched stock game visuals) while exposing live overrides
// to the in-game Graphics menu and COD_MW3.toml / CLI CVARs.
#include "mw3_graphics_dvars.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string_view>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/string.h>

#include "mw3_gsc_loader.h"

extern std::atomic<uint64_t> g_banjo_game_frames;

// Declared only via __imp__sub_* so tools/direct_calls.py does not mark these
// guest engine functions as hooked.
#ifdef MW3_BUILD_MP
REX_EXTERN(__imp__sub_8232E100);  // Dvar_FindVar
REX_EXTERN(__imp__sub_8232FE50);  // Dvar_SetBool
REX_EXTERN(__imp__sub_8232FEB8);  // Dvar_SetInt
REX_EXTERN(__imp__sub_8232FEC0);  // Dvar_SetFloat
#define MW3_DVAR_FIND __imp__sub_8232E100
#define MW3_DVAR_SET_BOOL __imp__sub_8232FE50
#define MW3_DVAR_SET_INT __imp__sub_8232FEB8
#define MW3_DVAR_SET_FLOAT __imp__sub_8232FEC0
#else
REX_EXTERN(__imp__sub_82304258);  // Dvar_FindVar
REX_EXTERN(__imp__sub_82306010);  // Dvar_SetBool
REX_EXTERN(__imp__sub_82306078);  // Dvar_SetInt
REX_EXTERN(__imp__sub_82306080);  // Dvar_SetFloat
#define MW3_DVAR_FIND __imp__sub_82304258
#define MW3_DVAR_SET_BOOL __imp__sub_82306010
#define MW3_DVAR_SET_INT __imp__sub_82306078
#define MW3_DVAR_SET_FLOAT __imp__sub_82306080
#endif

// Shadows (Stock by default)
REXCVAR_DEFINE_STRING(mw3_gfx_shadows, "Stock", "MW3/Graphics",
                      "Dynamic shadow maps (sm_enable): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_sun_shadows, "Stock", "MW3/Graphics",
                      "Sun directional shadows (sm_sunEnable): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_spot_shadows, "Stock", "MW3/Graphics",
                      "Spotlight shadows (sm_spotEnable): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_fast_sun_shadow, "Stock", "MW3/Graphics",
                      "Fast sun shadow filter (sm_fastSunShadow): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_quality_spot_shadow, "Stock", "MW3/Graphics",
                      "High-quality spot shadow filter (sm_qualitySpotShadow): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_sun_shadow_scale, "Stock", "MW3/Graphics",
                      "Sun shadow texel scale (sm_sunShadowScale): Stock, 0.25, 0.5, 0.75, 1.0");
REXCVAR_DEFINE_STRING(mw3_gfx_shadow_max_lights, "Stock", "MW3/Graphics",
                      "Max simultaneous shadow-casting lights (sm_maxLights): Stock, 1, 2, 4");

// Post-Processing & Effects (Stock by default)
REXCVAR_DEFINE_STRING(mw3_gfx_dof, "Stock", "MW3/Graphics",
                      "Depth of field (r_dof_enable): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_glow, "Stock", "MW3/Graphics",
                      "Bloom / glow pass (r_glow_allowed): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_distortion, "Stock", "MW3/Graphics",
                      "Heat / refractive distortion (r_distortion): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_fog, "Stock", "MW3/Graphics",
                      "World atmospheric fog (r_fog): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_film_tweaks, "Stock", "MW3/Graphics",
                      "Film color grading tweaks (r_filmEnable): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_water, "Stock", "MW3/Graphics",
                      "Water simulation & shading (r_drawWater): Stock, 1 (On), or 0 (Off)");

// Materials, Lighting & Detail (Stock by default)
REXCVAR_DEFINE_STRING(mw3_gfx_specular, "Stock", "MW3/Graphics",
                      "Specular highlights (r_specularMap): Stock, 1 (Unchanged), or 0 (None)");
REXCVAR_DEFINE_STRING(mw3_gfx_normal_map, "Stock", "MW3/Graphics",
                      "Normal maps (r_normalMap): Stock, 1 (Unchanged), or 0 (Flat)");
REXCVAR_DEFINE_STRING(mw3_gfx_detail_map, "Stock", "MW3/Graphics",
                      "Detail maps (r_detailMap): Stock, 1 (Unchanged), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_hero_lighting, "Stock", "MW3/Graphics",
                      "Hero character lighting (r_heroLighting): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_dlight_limit, "Stock", "MW3/Graphics",
                      "Dynamic point lights limit (r_dlightLimit): Stock, 0, 1, 2, 4");
REXCVAR_DEFINE_STRING(mw3_gfx_force_lod, "Stock", "MW3/Graphics",
                      "Force model LOD (r_forceLod): Stock, 4 (Auto/None), 0 (High), 1 (Med), 2 (Low), 3 (Lowest)");
REXCVAR_DEFINE_STRING(mw3_gfx_draw_distance, "Stock", "MW3/Graphics",
                      "Far clip draw distance (r_zfar): Stock, 0 (Unlimited), 2000, 4000, 8000, 16000");
REXCVAR_DEFINE_STRING(mw3_gfx_mip_bias, "Stock", "MW3/Graphics",
                      "Texture mip LOD bias (r_texFilterMipBias): Stock, -1.0, 0.0, 0.5, 1.0, 2.0");

// Particles, Decals, Physics & Camera (Stock by default)
REXCVAR_DEFINE_STRING(mw3_gfx_fx, "Stock", "MW3/Graphics",
                      "Particle effects (fx_enable): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_fx_clouds, "Stock", "MW3/Graphics",
                      "Smoke/dust cloud effects (fx_drawClouds): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_fx_marks, "Stock", "MW3/Graphics",
                      "Bullet holes & scorch marks (fx_marks): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_fx_omni_light, "Stock", "MW3/Graphics",
                      "FX omni lights (fx_draw_omniLight): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_fx_spot_light, "Stock", "MW3/Graphics",
                      "FX spotlights (fx_draw_spotLight): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_brass, "Stock", "MW3/Graphics",
                      "Ejected shell casings (cg_brass): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_blood, "Stock", "MW3/Graphics",
                      "Blood splatter effects (cg_blood): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_ragdoll, "Stock", "MW3/Graphics",
                      "Ragdoll body physics (ragdoll_enable): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_ragdoll_max, "Stock", "MW3/Graphics",
                      "Max simultaneous ragdolls (ragdoll_max_simulating): Stock, 0, 4, 8, 16");
REXCVAR_DEFINE_STRING(mw3_gfx_fov, "Stock", "MW3/Graphics",
                      "Field of view (cg_fov): Stock, 65, 70, 75, 80, 85, 90, 95, 100");
REXCVAR_DEFINE_STRING(mw3_gfx_fov_scale, "Stock", "MW3/Graphics",
                      "FOV scale multiplier (cg_fovScale): Stock, 1.0, 1.1, 1.15, 1.2, 1.25");
REXCVAR_DEFINE_STRING(mw3_gfx_game_fps, "Stock", "MW3/Graphics",
                      "Engine FPS counter (cg_drawFPS): Stock, 0 (Off), 1 (Simple), 2 (Verbose)");

namespace mw3::gfx {
namespace {

constexpr uint8_t kDvarBool = 0;
constexpr uint8_t kDvarFloat = 1;
constexpr uint8_t kDvarInt = 5;
constexpr uint8_t kDvarEnum = 6;

std::vector<DvarOption> BoolChoices() {
  return {{"Stock", "Stock"}, {"On", "1"}, {"Off", "0"}};
}

bool IsStockValue(std::string_view v) {
  if (v.empty())
    return true;
  return rex::string::compare_case(std::string(v).c_str(), "Stock") == 0;
}

bool ParseBoolValue(std::string_view v, bool &out) {
  if (v == "1" || rex::string::compare_case(std::string(v).c_str(), "true") == 0 ||
      rex::string::compare_case(std::string(v).c_str(), "on") == 0) {
    out = true;
    return true;
  }
  if (v == "0" || rex::string::compare_case(std::string(v).c_str(), "false") == 0 ||
      rex::string::compare_case(std::string(v).c_str(), "off") == 0) {
    out = false;
    return true;
  }
  return false;
}

bool ParseIntValue(std::string_view v, int32_t &out) {
  bool b = false;
  if (rex::string::compare_case(std::string(v).c_str(), "true") == 0 ||
      rex::string::compare_case(std::string(v).c_str(), "on") == 0) {
    out = 1;
    return true;
  }
  if (rex::string::compare_case(std::string(v).c_str(), "false") == 0 ||
      rex::string::compare_case(std::string(v).c_str(), "off") == 0) {
    out = 0;
    return true;
  }
  (void)b;
  std::string tmp(v);
  char *end = nullptr;
  long parsed = std::strtol(tmp.c_str(), &end, 10);
  if (end == tmp.c_str() || *end != '\0')
    return false;
  out = static_cast<int32_t>(parsed);
  return true;
}

bool ParseFloatValue(std::string_view v, float &out) {
  std::string tmp(v);
  char *end = nullptr;
  float parsed = std::strtof(tmp.c_str(), &end);
  if (end == tmp.c_str() || *end != '\0' || !std::isfinite(parsed))
    return false;
  out = parsed;
  return true;
}

struct CachedDvarState {
  bool resolved = false;
  uint32_t dvar_va = 0;
  uint8_t dvar_type = 0;
  bool has_stock = false;
  bool stock_bool = false;
  int32_t stock_int = 0;
  float stock_float = 0.0f;
  bool was_overridden = false;
  std::string last_applied;
};

constexpr size_t kMaxSpecs = 40;
std::array<CachedDvarState, kMaxSpecs> g_cache{};
std::atomic<uint32_t> g_dirty_epoch{1};
uint32_t g_last_epoch = 0;
uint32_t g_periodic_ticks = 0;

uint32_t GuestFindDvar(PPCContext &ctx, uint8_t *base, std::string_view name) {
  mw3::mod::GuestStackFrame frame(ctx, 512);
  const uint32_t name_va = frame.PushString(base, name);
  ctx.r3.u64 = name_va;
  MW3_DVAR_FIND(ctx, base);
  return ctx.r3.u32;
}

void GuestSetBool(PPCContext &ctx, uint8_t *base, uint32_t dvar_va, bool value) {
  mw3::mod::GuestStackFrame frame(ctx, 256);
  ctx.r3.u64 = dvar_va;
  ctx.r4.u64 = value ? 1u : 0u;
  MW3_DVAR_SET_BOOL(ctx, base);
}

void GuestSetInt(PPCContext &ctx, uint8_t *base, uint32_t dvar_va, int32_t value) {
  mw3::mod::GuestStackFrame frame(ctx, 256);
  ctx.r3.u64 = dvar_va;
  ctx.r4.u64 = static_cast<uint64_t>(static_cast<int64_t>(value));
  MW3_DVAR_SET_INT(ctx, base);
}

void GuestSetFloat(PPCContext &ctx, uint8_t *base, uint32_t dvar_va, float value) {
  mw3::mod::GuestStackFrame frame(ctx, 256);
  ctx.r3.u64 = dvar_va;
  ctx.f1.f64 = static_cast<double>(value);
  MW3_DVAR_SET_FLOAT(ctx, base);
}

}  // namespace

const std::vector<DvarSpec> &AllDvarSpecs() {
  static const std::vector<DvarSpec> kSpecs = {
      {"mw3_gfx_shadows", "Dynamic Shadows", "sm_enable",
       "MW3 sm_enable: master dynamic shadow map switch. Stock keeps the developer's default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_sun_shadows", "Sun Shadows", "sm_sunEnable",
       "MW3 sm_sunEnable: directional sun shadow maps. Stock keeps the developer's default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_spot_shadows", "Spotlight Shadows", "sm_spotEnable",
       "MW3 sm_spotEnable: local spotlight shadows. Stock keeps the developer's default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_fast_sun_shadow", "Fast Sun Shadow", "sm_fastSunShadow",
       "MW3 sm_fastSunShadow: cheaper sun shadow filtering. Stock keeps the developer's default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_quality_spot_shadow", "Quality Spot Shadow", "sm_qualitySpotShadow",
       "MW3 sm_qualitySpotShadow: higher-quality spotlight shadow filtering. Stock keeps default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_sun_shadow_scale", "Sun Shadow Scale", "sm_sunShadowScale",
       "MW3 sm_sunShadowScale: sun shadow cascade texel scale. Stock keeps default.",
       kDvarFloat,
       {{"Stock", "Stock"}, {"0.25x", "0.25"}, {"0.50x", "0.5"}, {"0.75x", "0.75"}, {"1.00x", "1.0"}}},
      {"mw3_gfx_shadow_max_lights", "Shadow Max Lights", "sm_maxLights",
       "MW3 sm_maxLights: maximum simultaneous shadow-casting lights. Stock keeps default.",
       kDvarInt,
       {{"Stock", "Stock"}, {"1", "1"}, {"2", "2"}, {"4", "4"}}},

      {"mw3_gfx_dof", "Depth of Field", "r_dof_enable",
       "MW3 r_dof_enable: camera/ADS depth of field blur. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_glow", "Bloom / Glow", "r_glow_allowed",
       "MW3 r_glow_allowed: HDR bloom and glow post-processing. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_distortion", "Heat Distortion", "r_distortion",
       "MW3 r_distortion: refractive heat/explosion distortion passes. Stock keeps default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_fog", "World Fog", "r_fog",
       "MW3 r_fog: distance atmospheric fog. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_film_tweaks", "Film Color Tweaks", "r_filmEnable",
       "MW3 r_filmEnable: cinematic film color grading. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_water", "Water Effects", "r_drawWater",
       "MW3 r_drawWater: animated water shaders and ripples. Stock keeps developer default.",
       kDvarBool, BoolChoices()},

      {"mw3_gfx_specular", "Specular Maps", "r_specularMap",
       "MW3 r_specularMap: surface specular reflections. Stock keeps developer default.",
       kDvarEnum,
       {{"Stock", "Stock"}, {"On (1)", "1"}, {"Off (0)", "0"}}},
      {"mw3_gfx_normal_map", "Normal Maps", "r_normalMap",
       "MW3 r_normalMap: surface bump/normal mapping. Stock keeps developer default.",
       kDvarEnum,
       {{"Stock", "Stock"}, {"On (1)", "1"}, {"Flat (0)", "0"}}},
      {"mw3_gfx_detail_map", "Detail Maps", "r_detailMap",
       "MW3 r_detailMap: fine surface detail textures. Stock keeps developer default.",
       kDvarEnum,
       {{"Stock", "Stock"}, {"On (1)", "1"}, {"Off (0)", "0"}}},
      {"mw3_gfx_hero_lighting", "Hero Character Lighting", "r_heroLighting",
       "MW3 r_heroLighting: rim/hero lighting on characters. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_dlight_limit", "Dynamic Light Limit", "r_dlightLimit",
       "MW3 r_dlightLimit: max dynamic point lights rendered. Stock keeps developer default.",
       kDvarInt,
       {{"Stock", "Stock"}, {"0", "0"}, {"1", "1"}, {"2", "2"}, {"4", "4"}}},
      {"mw3_gfx_force_lod", "Force Model LOD", "r_forceLod",
       "MW3 r_forceLod: override mesh detail level (4=Auto, 0=High, 3=Lowest). Stock keeps default.",
       kDvarEnum,
       {{"Stock", "Stock"},
        {"Auto (4)", "4"},
        {"High (0)", "0"},
        {"Medium (1)", "1"},
        {"Low (2)", "2"},
        {"Lowest (3)", "3"}}},
      {"mw3_gfx_draw_distance", "Draw Distance (ZFar)", "r_zfar",
       "MW3 r_zfar: far clip plane distance (0=Unlimited). Stock keeps developer default.",
       kDvarFloat,
       {{"Stock", "Stock"},
        {"Unlimited (0)", "0"},
        {"2000", "2000"},
        {"4000", "4000"},
        {"8000", "8000"},
        {"16000", "16000"}}},
      {"mw3_gfx_mip_bias", "Texture Mip Bias", "r_texFilterMipBias",
       "MW3 r_texFilterMipBias: texture sharpness bias (-1 sharper, +2 blurrier/lighter). Stock default.",
       kDvarFloat,
       {{"Stock", "Stock"},
        {"-1.0", "-1.0"},
        {"0.0", "0.0"},
        {"0.5", "0.5"},
        {"1.0", "1.0"},
        {"2.0", "2.0"}}},

      {"mw3_gfx_fx", "Particle Effects", "fx_enable",
       "MW3 fx_enable: explosions, smoke, and particle systems. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_fx_clouds", "FX Smoke Clouds", "fx_drawClouds",
       "MW3 fx_drawClouds: volumetric particle clouds. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_fx_marks", "Bullet & Scorch Marks", "fx_marks",
       "MW3 fx_marks: impact decals on walls and terrain. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_fx_omni_light", "FX Omni Lights", "fx_draw_omniLight",
       "MW3 fx_draw_omniLight: dynamic point lights attached to particles. Stock keeps default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_fx_spot_light", "FX Spotlights", "fx_draw_spotLight",
       "MW3 fx_draw_spotLight: spotlights attached to effects. Stock keeps default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_brass", "Shell Casings", "cg_brass",
       "MW3 cg_brass: ejected bullet brass physics/rendering. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_blood", "Blood Effects", "cg_blood",
       "MW3 cg_blood: blood impact and splatter effects. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_ragdoll", "Ragdoll Physics", "ragdoll_enable",
       "MW3 ragdoll_enable: character ragdoll physics. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_ragdoll_max", "Max Ragdolls", "ragdoll_max_simulating",
       "MW3 ragdoll_max_simulating: max active ragdoll bodies. Stock keeps developer default.",
       kDvarInt,
       {{"Stock", "Stock"}, {"0", "0"}, {"4", "4"}, {"8", "8"}, {"16", "16"}}},
      {"mw3_gfx_fov", "Field of View (FOV)", "cg_fov",
       "MW3 cg_fov: camera field of view in degrees. Stock keeps developer default.",
       kDvarFloat,
       {{"Stock", "Stock"},
        {"65", "65"},
        {"70", "70"},
        {"75", "75"},
        {"80", "80"},
        {"85", "85"},
        {"90", "90"},
        {"95", "95"},
        {"100", "100"}}},
      {"mw3_gfx_fov_scale", "FOV Scale", "cg_fovScale",
       "MW3 cg_fovScale: multiplier applied to FOV. Stock keeps developer default.",
       kDvarFloat,
       {{"Stock", "Stock"},
        {"1.00x", "1.0"},
        {"1.10x", "1.1"},
        {"1.15x", "1.15"},
        {"1.20x", "1.2"},
        {"1.25x", "1.25"}}},
      {"mw3_gfx_game_fps", "Engine FPS Readout", "cg_drawFPS",
       "MW3 cg_drawFPS: engine's built-in FPS readout. Stock keeps developer default.",
       kDvarEnum,
       {{"Stock", "Stock"}, {"Off (0)", "0"}, {"Simple (1)", "1"}, {"Verbose (2)", "2"}}},
  };
  return kSpecs;
}

void NotifyChanged() {
  g_dirty_epoch.fetch_add(1, std::memory_order_release);
}

bool AnyOverrideConfigured() {
  for (const DvarSpec &spec : AllDvarSpecs()) {
    if (!IsStockValue(rex::cvar::GetFlagByName(spec.cvar_key)))
      return true;
  }
  return false;
}

void ApplyPending(PPCContext &ctx, uint8_t *base) {
  if (!base)
    return;
  if (g_banjo_game_frames.load(std::memory_order_relaxed) < 15)
    return;

  const uint32_t epoch = g_dirty_epoch.load(std::memory_order_acquire);
  const bool epoch_changed = (epoch != g_last_epoch);
  bool any_active_or_pending = epoch_changed;
  if (!any_active_or_pending) {
    const auto &specs = AllDvarSpecs();
    for (size_t i = 0; i < specs.size() && i < g_cache.size(); ++i) {
      if (g_cache[i].was_overridden || !IsStockValue(rex::cvar::GetFlagByName(specs[i].cvar_key))) {
        any_active_or_pending = true;
        break;
      }
    }
  }
  if (!any_active_or_pending) {
    g_last_epoch = epoch;
    return;
  }
  if (!epoch_changed && (++g_periodic_ticks % 120u) != 0u)
    return;

  const auto &specs = AllDvarSpecs();
  bool missing_any_target = false;
  for (size_t i = 0; i < specs.size() && i < g_cache.size(); ++i) {
    const DvarSpec &spec = specs[i];
    CachedDvarState &st = g_cache[i];
    const std::string desired = rex::cvar::GetFlagByName(spec.cvar_key);
    const bool want_stock = IsStockValue(desired);

    if (want_stock && !st.was_overridden)
      continue;

    if (!st.resolved || st.dvar_va < 0x10000u) {
      st.dvar_va = GuestFindDvar(ctx, base, spec.dvar_name);
      if (st.dvar_va < 0x10000u) {
        missing_any_target = true;
        continue;
      }
      st.resolved = true;
      st.dvar_type = *mw3::mod::GuestRaw(base, st.dvar_va + 6u);
    }

    if (!st.has_stock) {
      if (st.dvar_type == kDvarBool) {
        st.stock_bool = (*mw3::mod::GuestRaw(base, st.dvar_va + 8u) != 0);
      } else if (st.dvar_type == kDvarFloat) {
        const uint32_t bits = mw3::mod::GuestRead<uint32_t>(base, st.dvar_va + 8u);
        st.stock_float = std::bit_cast<float>(bits);
      } else if (st.dvar_type == kDvarInt || st.dvar_type == kDvarEnum) {
        st.stock_int = mw3::mod::GuestRead<int32_t>(base, st.dvar_va + 8u);
      }
      st.has_stock = true;
    }

    if (want_stock) {
      if (st.dvar_type == kDvarBool)
        GuestSetBool(ctx, base, st.dvar_va, st.stock_bool);
      else if (st.dvar_type == kDvarFloat)
        GuestSetFloat(ctx, base, st.dvar_va, st.stock_float);
      else if (st.dvar_type == kDvarInt || st.dvar_type == kDvarEnum)
        GuestSetInt(ctx, base, st.dvar_va, st.stock_int);
      st.was_overridden = false;
      st.last_applied = "Stock";
      REXLOG_INFO("[mw3_gfx] {} ({}) restored to Stock (type={})", spec.cvar_key,
                  spec.dvar_name, st.dvar_type);
      continue;
    }

    if (!epoch_changed && !st.was_overridden && st.last_applied == desired)
      continue;

    bool applied = false;
    if (st.dvar_type == kDvarBool) {
      bool v = false;
      if (ParseBoolValue(desired, v)) {
        const bool cur = (*mw3::mod::GuestRaw(base, st.dvar_va + 8u) != 0);
        if (epoch_changed || st.last_applied != desired || cur != v)
          GuestSetBool(ctx, base, st.dvar_va, v);
        applied = true;
      }
    } else if (st.dvar_type == kDvarFloat) {
      float v = 0.0f;
      if (ParseFloatValue(desired, v)) {
        const float cur = std::bit_cast<float>(mw3::mod::GuestRead<uint32_t>(base, st.dvar_va + 8u));
        if (epoch_changed || st.last_applied != desired || cur != v)
          GuestSetFloat(ctx, base, st.dvar_va, v);
        applied = true;
      }
    } else if (st.dvar_type == kDvarInt || st.dvar_type == kDvarEnum) {
      int32_t v = 0;
      if (ParseIntValue(desired, v)) {
        const int32_t cur = mw3::mod::GuestRead<int32_t>(base, st.dvar_va + 8u);
        if (epoch_changed || st.last_applied != desired || cur != v)
          GuestSetInt(ctx, base, st.dvar_va, v);
        applied = true;
      }
    }

    if (applied) {
      const bool first_log = (st.last_applied != desired);
      st.was_overridden = true;
      st.last_applied = desired;
      if (first_log) {
        if (st.dvar_type == kDvarBool) {
          REXLOG_INFO("[mw3_gfx] {} ({}) = {} (type={}, stock={})", spec.cvar_key,
                      spec.dvar_name, desired, st.dvar_type, st.stock_bool ? 1 : 0);
        } else if (st.dvar_type == kDvarFloat) {
          REXLOG_INFO("[mw3_gfx] {} ({}) = {} (type={}, stock={:.3f})", spec.cvar_key,
                      spec.dvar_name, desired, st.dvar_type, st.stock_float);
        } else {
          REXLOG_INFO("[mw3_gfx] {} ({}) = {} (type={}, stock={})", spec.cvar_key,
                      spec.dvar_name, desired, st.dvar_type, st.stock_int);
        }
      }
    } else if (st.last_applied != desired) {
      st.last_applied = desired;
      REXLOG_WARN("[mw3_gfx] {} ({}) ignored value '{}' for dvar type {}",
                  spec.cvar_key, spec.dvar_name, desired, st.dvar_type);
    }
  }

  if (!missing_any_target)
    g_last_epoch = epoch;
}

}  // namespace mw3::gfx
