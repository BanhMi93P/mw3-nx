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
// Engine FPS & Culling/Shadow/LOD/FX/Physics Reducers (Stock by default)
REXCVAR_DEFINE_STRING(mw3_gfx_game_fps, "Stock", "MW3/Graphics",
                      "Engine FPS counter (cg_drawFPS): Stock, 0 (Off), 1 (Simple), 2 (Verbose)");
REXCVAR_DEFINE_STRING(mw3_gfx_sun_sample_size, "Stock", "MW3/Graphics",
                      "Sun shadow sample size near (sm_sunSampleSizeNear): Stock, 0.25..2.0");
REXCVAR_DEFINE_STRING(mw3_gfx_spot_limit, "Stock", "MW3/Graphics",
                      "Spot shadow limit (sm_spotLimit): Stock, 0, 1, 2, 4");
REXCVAR_DEFINE_STRING(mw3_gfx_spot_dist_cull, "Stock", "MW3/Graphics",
                      "Distance cull spot shadows (sm_spotDistCull): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_strict_shadow_cull, "Stock", "MW3/Graphics",
                      "Strict shadow map cull (sm_strictCull): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_dynlight_smodels, "Stock", "MW3/Graphics",
                      "Static model dynlight shadows (sm_dynlightAllSModels): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_r_spot_shadows, "Stock", "MW3/Graphics",
                      "Spotlight shadows (r_spotLightShadows): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_r_spot_ent_shadows, "Stock", "MW3/Graphics",
                      "Spotlight entity shadows (r_spotLightEntityShadows): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_portal_clip, "Stock", "MW3/Graphics",
                      "Portal min clip area (r_portalMinClipArea): Stock, 0.02..0.35");
REXCVAR_DEFINE_STRING(mw3_gfx_portal_walk, "Stock", "MW3/Graphics",
                      "Portal walk limit (r_portalWalkLimit): Stock, 0, 2, 4, 8, 16");
REXCVAR_DEFINE_STRING(mw3_gfx_portal_bevels, "Stock", "MW3/Graphics",
                      "Portal bevel culling (r_portalBevels): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_high_lod_dist, "Stock", "MW3/Graphics",
                      "High LOD distance (r_highLodDist): Stock, -1, 150..1000");
REXCVAR_DEFINE_STRING(mw3_gfx_med_lod_dist, "Stock", "MW3/Graphics",
                      "Medium LOD distance (r_mediumLodDist): Stock, -1, 300..2000");
REXCVAR_DEFINE_STRING(mw3_gfx_low_lod_dist, "Stock", "MW3/Graphics",
                      "Low LOD distance (r_lowLodDist): Stock, -1, 600..4000");
REXCVAR_DEFINE_STRING(mw3_gfx_lowest_lod_dist, "Stock", "MW3/Graphics",
                      "Lowest LOD distance (r_lowestLodDist): Stock, -1, 1000..8000");
REXCVAR_DEFINE_STRING(mw3_gfx_depth_prepass, "Stock", "MW3/Graphics",
                      "Depth prepass far distance (r_depthPrepassFar): Stock, 0..3000");
REXCVAR_DEFINE_STRING(mw3_gfx_cache_model_light, "Stock", "MW3/Graphics",
                      "Cache model lighting (r_cacheModelLighting): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_cache_smodel_light, "Stock", "MW3/Graphics",
                      "Cache static model lighting (r_cacheSModelLighting): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_light_cache_period, "Stock", "MW3/Graphics",
                      "Light cache update period (r_lightCacheLessFrequentPeriod): Stock, 10..80");
REXCVAR_DEFINE_STRING(mw3_gfx_light_cache_dist, "Stock", "MW3/Graphics",
                      "Light cache distance (r_lightCacheLessFrequentMaxDistance): Stock, 32..256");
REXCVAR_DEFINE_STRING(mw3_gfx_resample_scene, "Stock", "MW3/Graphics",
                      "Resample scene buffer (r_resampleScene): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_aniso_max, "Stock", "MW3/Graphics",
                      "Engine max anisotropy (r_texFilterAnisoMax): Stock, 1, 2, 4, 8, 16");
REXCVAR_DEFINE_STRING(mw3_gfx_fx_draw, "Stock", "MW3/Graphics",
                      "Draw FX after processing (fx_draw): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_fx_marks_ents, "Stock", "MW3/Graphics",
                      "Entity bullet marks (fx_marks_ents): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_fx_marks_smodels, "Stock", "MW3/Graphics",
                      "Static model bullet marks (fx_marks_smodels): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_fx_cull_spawn, "Stock", "MW3/Graphics",
                      "Cull FX element spawn (fx_cull_elem_spawn): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_fx_cull_draw, "Stock", "MW3/Graphics",
                      "Cull FX element draw (fx_cull_elem_draw): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_fx_vis_dist, "Stock", "MW3/Graphics",
                      "FX visibility trace distance (fx_visMinTraceDist): Stock, 40..320");
REXCVAR_DEFINE_STRING(mw3_gfx_marks_player_only, "Stock", "MW3/Graphics",
                      "Player-only entity marks (cg_marks_ents_player_only): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_cull_bullets, "Stock", "MW3/Graphics",
                      "Cull distant bullet effects (cg_cullBullets): Stock, 1 (On), or 0 (Off)");
REXCVAR_DEFINE_STRING(mw3_gfx_ragdoll_limit, "Stock", "MW3/Graphics",
                      "Max total ragdolls (ragdoll_limit): Stock, 0, 4, 8, 16, 32");
REXCVAR_DEFINE_STRING(mw3_gfx_ragdoll_fps, "Stock", "MW3/Graphics",
                      "Ragdoll update rate (ragdoll_fps): Stock, 5, 10, 15, 20, 30");
REXCVAR_DEFINE_STRING(mw3_gfx_ragdoll_life, "Stock", "MW3/Graphics",
                      "Ragdoll max lifetime ms (ragdoll_max_life): Stock, 1500..9000");
REXCVAR_DEFINE_STRING(mw3_gfx_dynent_max, "Stock", "MW3/Graphics",
                      "Max explosion physics props (dynEnt_explodeMaxEnts): Stock, 0, 4, 8, 16, 20");
REXCVAR_DEFINE_STRING(mw3_gfx_phys_sleep, "Stock", "MW3/Graphics",
                      "Physics idle sleep delay (phys_autoDisableTime): Stock, 0.2, 0.5, 0.9, 1.5");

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

constexpr size_t kMaxSpecs = 96;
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
      {"mw3_gfx_shadows", "Dynamic Shadows (CPU/GPU)", "sm_enable",
       "MW3 sm_enable: master dynamic shadow map switch. Stock keeps the developer's default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_sun_shadows", "Sun Shadows (CPU/GPU)", "sm_sunEnable",
       "MW3 sm_sunEnable: directional sun shadow maps. Stock keeps the developer's default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_spot_shadows", "Spotlight Shadows (CPU/GPU)", "sm_spotEnable",
       "MW3 sm_spotEnable: local spotlight shadows. Stock keeps the developer's default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_fast_sun_shadow", "Fast Sun Shadow (GPU)", "sm_fastSunShadow",
       "MW3 sm_fastSunShadow: cheaper sun shadow filtering. Stock keeps the developer's default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_quality_spot_shadow", "Quality Spot Shadow (GPU)", "sm_qualitySpotShadow",
       "MW3 sm_qualitySpotShadow: higher-quality spotlight shadow filtering. Stock keeps default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_sun_shadow_scale", "Sun Shadow Resolution Scale (GPU)", "sm_sunShadowScale",
       "MW3 sm_sunShadowScale: sun shadow cascade texel scale. Stock keeps default.",
       kDvarFloat,
       {{"Stock", "Stock"}, {"0.25x", "0.25"}, {"0.50x", "0.5"}, {"0.75x", "0.75"}, {"1.00x", "1.0"}}},
      {"mw3_gfx_sun_sample_size", "Sun Shadow Texel Size (GPU)", "sm_sunSampleSizeNear",
       "MW3 sm_sunSampleSizeNear: world texel size of near sun shadow cascade (larger = lower shadow res). Stock keeps default.",
       kDvarFloat,
       {{"Stock", "Stock"}, {"0.25", "0.25"}, {"0.50", "0.5"}, {"0.75", "0.75"}, {"1.0", "1.0"}, {"1.5", "1.5"}, {"2.0", "2.0"}}},
      {"mw3_gfx_shadow_max_lights", "Shadow Max Lights (CPU/GPU)", "sm_maxLights",
       "MW3 sm_maxLights: maximum simultaneous shadow-casting lights. Stock keeps default.",
       kDvarInt,
       {{"Stock", "Stock"}, {"1", "1"}, {"2", "2"}, {"4", "4"}}},
      {"mw3_gfx_spot_limit", "Spot Shadow Limit (CPU/GPU)", "sm_spotLimit",
       "MW3 sm_spotLimit: cap local spot shadow lights. Lower saves CPU/GPU shadow passes.",
       kDvarInt,
       {{"Stock", "Stock"}, {"0", "0"}, {"1", "1"}, {"2", "2"}, {"4", "4"}}},
      {"mw3_gfx_spot_dist_cull", "Spot Shadow Distance Cull (CPU/GPU)", "sm_spotDistCull",
       "MW3 sm_spotDistCull: cull distant spotlight shadow casters. Stock keeps default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_strict_shadow_cull", "Strict Shadow Culling (CPU)", "sm_strictCull",
       "MW3 sm_strictCull: stricter CPU frustum/shadow caster culling. Stock keeps default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_dynlight_smodels", "Static Model Dynamic Shadows (CPU/GPU)", "sm_dynlightAllSModels",
       "MW3 sm_dynlightAllSModels: render all static models in dynamic light shadow volumes.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_r_spot_shadows", "Spotlight Map Shadows (CPU/GPU)", "r_spotLightShadows",
       "MW3 r_spotLightShadows: toggle spotlight shadows. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_r_spot_ent_shadows", "Spotlight Entity Shadows (CPU/GPU)", "r_spotLightEntityShadows",
       "MW3 r_spotLightEntityShadows: toggle character/entity shadows under spotlights.",
       kDvarBool, BoolChoices()},

      {"mw3_gfx_dof", "Depth of Field (GPU)", "r_dof_enable",
       "MW3 r_dof_enable: camera/ADS depth of field blur. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_glow", "Bloom / Glow (GPU)", "r_glow_allowed",
       "MW3 r_glow_allowed: HDR bloom and glow post-processing. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_distortion", "Heat Distortion (GPU)", "r_distortion",
       "MW3 r_distortion: refractive heat/explosion distortion passes. Stock keeps default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_fog", "World Fog (GPU)", "r_fog",
       "MW3 r_fog: distance atmospheric fog. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_film_tweaks", "Film Color Tweaks (GPU)", "r_filmEnable",
       "MW3 r_filmEnable: cinematic film color grading. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_water", "Water Effects (CPU/GPU)", "r_drawWater",
       "MW3 r_drawWater: animated water shaders and simulation. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_resample_scene", "Resample Scene Buffer (GPU)", "r_resampleScene",
       "MW3 r_resampleScene: scene post-process resample pass. Stock keeps developer default.",
       kDvarBool, BoolChoices()},

      {"mw3_gfx_specular", "Specular Maps (GPU)", "r_specularMap",
       "MW3 r_specularMap: surface specular reflections. Stock keeps developer default.",
       kDvarEnum,
       {{"Stock", "Stock"}, {"On (1)", "1"}, {"Off (0)", "0"}}},
      {"mw3_gfx_normal_map", "Normal Maps (GPU)", "r_normalMap",
       "MW3 r_normalMap: surface bump/normal mapping. Stock keeps developer default.",
       kDvarEnum,
       {{"Stock", "Stock"}, {"On (1)", "1"}, {"Flat (0)", "0"}}},
      {"mw3_gfx_detail_map", "Detail Maps (GPU)", "r_detailMap",
       "MW3 r_detailMap: fine surface detail textures. Stock keeps developer default.",
       kDvarEnum,
       {{"Stock", "Stock"}, {"On (1)", "1"}, {"Off (0)", "0"}}},
      {"mw3_gfx_hero_lighting", "Hero Character Lighting (CPU/GPU)", "r_heroLighting",
       "MW3 r_heroLighting: rim/hero lighting on characters. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_dlight_limit", "Dynamic Light Limit (CPU/GPU)", "r_dlightLimit",
       "MW3 r_dlightLimit: max dynamic point lights rendered. Stock keeps developer default.",
       kDvarInt,
       {{"Stock", "Stock"}, {"0", "0"}, {"1", "1"}, {"2", "2"}, {"4", "4"}}},
      {"mw3_gfx_force_lod", "Force Model LOD (CPU/GPU)", "r_forceLod",
       "MW3 r_forceLod: override mesh detail level (4=Auto, 0=High, 3=Lowest). Stock keeps default.",
       kDvarEnum,
       {{"Stock", "Stock"},
        {"Auto (4)", "4"},
        {"High (0)", "0"},
        {"Medium (1)", "1"},
        {"Low (2)", "2"},
        {"Lowest (3)", "3"}}},
      {"mw3_gfx_high_lod_dist", "High LOD Distance (CPU/GPU)", "r_highLodDist",
       "MW3 r_highLodDist: max distance for highest mesh LOD (-1=Auto). Lower reduces triangles & CPU draw prep.",
       kDvarFloat,
       {{"Stock", "Stock"}, {"Auto (-1)", "-1"}, {"150", "150"}, {"300", "300"}, {"600", "600"}, {"1000", "1000"}}},
      {"mw3_gfx_med_lod_dist", "Medium LOD Distance (CPU/GPU)", "r_mediumLodDist",
       "MW3 r_mediumLodDist: max distance for medium mesh LOD (-1=Auto). Stock keeps default.",
       kDvarFloat,
       {{"Stock", "Stock"}, {"Auto (-1)", "-1"}, {"300", "300"}, {"600", "600"}, {"1200", "1200"}, {"2000", "2000"}}},
      {"mw3_gfx_low_lod_dist", "Low LOD Distance (CPU/GPU)", "r_lowLodDist",
       "MW3 r_lowLodDist: max distance for low mesh LOD (-1=Auto). Stock keeps default.",
       kDvarFloat,
       {{"Stock", "Stock"}, {"Auto (-1)", "-1"}, {"600", "600"}, {"1200", "1200"}, {"2400", "2400"}, {"4000", "4000"}}},
      {"mw3_gfx_lowest_lod_dist", "Lowest LOD Distance (CPU/GPU)", "r_lowestLodDist",
       "MW3 r_lowestLodDist: max distance for lowest mesh LOD (-1=Auto). Stock keeps default.",
       kDvarFloat,
       {{"Stock", "Stock"}, {"Auto (-1)", "-1"}, {"1000", "1000"}, {"2000", "2000"}, {"4000", "4000"}, {"8000", "8000"}}},
      {"mw3_gfx_draw_distance", "Draw Distance ZFar (CPU/GPU)", "r_zfar",
       "MW3 r_zfar: far clip plane distance (0=Unlimited). Lower drops distant scene draws.",
       kDvarFloat,
       {{"Stock", "Stock"},
        {"Unlimited (0)", "0"},
        {"2000", "2000"},
        {"4000", "4000"},
        {"8000", "8000"},
        {"16000", "16000"}}},
      {"mw3_gfx_depth_prepass", "Depth Prepass Distance (CPU/GPU)", "r_depthPrepassFar",
       "MW3 r_depthPrepassFar: max distance for depth prepass (0 disables extra pass). Stock keeps default.",
       kDvarFloat,
       {{"Stock", "Stock"}, {"0 (Off)", "0"}, {"500", "500"}, {"1500", "1500"}, {"3000", "3000"}}},
      {"mw3_gfx_portal_clip", "Portal Min Clip Area (CPU)", "r_portalMinClipArea",
       "MW3 r_portalMinClipArea: higher value skips tiny portals to cut CPU visibility walk & draws.",
       kDvarFloat,
       {{"Stock", "Stock"}, {"0.02", "0.02"}, {"0.05", "0.05"}, {"0.10", "0.1"}, {"0.20", "0.2"}, {"0.35", "0.35"}}},
      {"mw3_gfx_portal_walk", "Portal Walk Limit (CPU)", "r_portalWalkLimit",
       "MW3 r_portalWalkLimit: max portal recursion depth (0=Unlimited). Lower saves CPU culling.",
       kDvarInt,
       {{"Stock", "Stock"}, {"Unlimited (0)", "0"}, {"2", "2"}, {"4", "4"}, {"8", "8"}, {"16", "16"}}},
      {"mw3_gfx_portal_bevels", "Portal Bevel Culling (CPU)", "r_portalBevels",
       "MW3 r_portalBevels: acute portal bevel geometry culling. Stock keeps default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_cache_model_light", "Cache Model Lighting (CPU)", "r_cacheModelLighting",
       "MW3 r_cacheModelLighting: reuse cached dynamic model lighting instead of recalculating each frame.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_cache_smodel_light", "Cache Static Model Lighting (CPU)", "r_cacheSModelLighting",
       "MW3 r_cacheSModelLighting: reuse cached static model lighting. Stock keeps default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_light_cache_period", "Light Cache Update Period (CPU)", "r_lightCacheLessFrequentPeriod",
       "MW3 r_lightCacheLessFrequentPeriod: frames between distant model light updates (higher = less CPU).",
       kDvarInt,
       {{"Stock", "Stock"}, {"10", "10"}, {"20", "20"}, {"40", "40"}, {"80", "80"}}},
      {"mw3_gfx_light_cache_dist", "Light Cache Distance (CPU)", "r_lightCacheLessFrequentMaxDistance",
       "MW3 r_lightCacheLessFrequentMaxDistance: distance threshold for less-frequent model lighting updates.",
       kDvarFloat,
       {{"Stock", "Stock"}, {"32", "32"}, {"64", "64"}, {"128", "128"}, {"256", "256"}}},
      {"mw3_gfx_mip_bias", "Texture Mip Bias (GPU)", "r_texFilterMipBias",
       "MW3 r_texFilterMipBias: texture sharpness bias (-1 sharper, +2 blurrier/lighter). Stock default.",
       kDvarFloat,
       {{"Stock", "Stock"},
        {"-1.0", "-1.0"},
        {"0.0", "0.0"},
        {"0.5", "0.5"},
        {"1.0", "1.0"},
        {"2.0", "2.0"}}},
      {"mw3_gfx_aniso_max", "Engine Max Anisotropy (GPU)", "r_texFilterAnisoMax",
       "MW3 r_texFilterAnisoMax: max anisotropic filtering requested by engine. Stock keeps default.",
       kDvarInt,
       {{"Stock", "Stock"}, {"1", "1"}, {"2", "2"}, {"4", "4"}, {"8", "8"}, {"16", "16"}}},

      {"mw3_gfx_fx", "Particle Effects Master (CPU/GPU)", "fx_enable",
       "MW3 fx_enable: explosions, smoke, and particle systems. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_fx_draw", "Draw All FX (CPU/GPU)", "fx_draw",
       "MW3 fx_draw: toggle drawing processed particles. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_fx_clouds", "FX Smoke Clouds (CPU/GPU)", "fx_drawClouds",
       "MW3 fx_drawClouds: volumetric particle clouds. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_fx_marks", "Bullet & Scorch Marks (CPU/GPU)", "fx_marks",
       "MW3 fx_marks: impact decals on walls and terrain. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_fx_marks_ents", "Entity Bullet Marks (CPU/GPU)", "fx_marks_ents",
       "MW3 fx_marks_ents: bullet impact marks on dynamic entities. Stock keeps default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_fx_marks_smodels", "Static Model Marks (CPU/GPU)", "fx_marks_smodels",
       "MW3 fx_marks_smodels: bullet impact marks on static models. Stock keeps default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_fx_cull_spawn", "Cull FX Element Spawn (CPU)", "fx_cull_elem_spawn",
       "MW3 fx_cull_elem_spawn: skip spawning off-screen/culled FX elements (saves CPU).",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_fx_cull_draw", "Cull FX Element Draw (CPU/GPU)", "fx_cull_elem_draw",
       "MW3 fx_cull_elem_draw: cull FX elements during draw submission. Stock keeps default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_fx_vis_dist", "FX Visibility Trace Dist (CPU)", "fx_visMinTraceDist",
       "MW3 fx_visMinTraceDist: distance step for FX visibility traces (higher = fewer CPU traces).",
       kDvarFloat,
       {{"Stock", "Stock"}, {"40", "40"}, {"80", "80"}, {"160", "160"}, {"320", "320"}}},
      {"mw3_gfx_fx_omni_light", "FX Omni Lights (CPU/GPU)", "fx_draw_omniLight",
       "MW3 fx_draw_omniLight: dynamic point lights attached to particles. Stock keeps default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_fx_spot_light", "FX Spotlights (CPU/GPU)", "fx_draw_spotLight",
       "MW3 fx_draw_spotLight: spotlights attached to effects. Stock keeps default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_marks_player_only", "Player-Only Entity Marks (CPU)", "cg_marks_ents_player_only",
       "MW3 cg_marks_ents_player_only: restrict entity marks to player shots (saves CPU).",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_cull_bullets", "Cull Distant Bullets (CPU)", "cg_cullBullets",
       "MW3 cg_cullBullets: cull bullet tracer/prediction outside view. Stock keeps default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_brass", "Shell Casings (CPU)", "cg_brass",
       "MW3 cg_brass: ejected bullet brass physics/rendering. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_blood", "Blood Effects (CPU/GPU)", "cg_blood",
       "MW3 cg_blood: blood impact and splatter effects. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_ragdoll", "Ragdoll Physics (CPU)", "ragdoll_enable",
       "MW3 ragdoll_enable: character ragdoll physics. Stock keeps developer default.",
       kDvarBool, BoolChoices()},
      {"mw3_gfx_ragdoll_max", "Max Simultaneous Ragdolls (CPU)", "ragdoll_max_simulating",
       "MW3 ragdoll_max_simulating: max active ragdoll bodies. Stock keeps developer default.",
       kDvarInt,
       {{"Stock", "Stock"}, {"0", "0"}, {"4", "4"}, {"8", "8"}, {"16", "16"}}},
      {"mw3_gfx_ragdoll_limit", "Max Total Ragdolls (CPU)", "ragdoll_limit",
       "MW3 ragdoll_limit: total ragdoll corpses kept alive. Lower saves CPU & ODE physics.",
       kDvarInt,
       {{"Stock", "Stock"}, {"0", "0"}, {"4", "4"}, {"8", "8"}, {"16", "16"}, {"32", "32"}}},
      {"mw3_gfx_ragdoll_fps", "Ragdoll Update Rate (CPU)", "ragdoll_fps",
       "MW3 ragdoll_fps: physics tick rate for ragdolls (lower saves CPU). Stock keeps default.",
       kDvarInt,
       {{"Stock", "Stock"}, {"5", "5"}, {"10", "10"}, {"15", "15"}, {"20", "20"}, {"30", "30"}}},
      {"mw3_gfx_ragdoll_life", "Ragdoll Lifetime ms (CPU)", "ragdoll_max_life",
       "MW3 ragdoll_max_life: ragdoll simulation lifetime in ms. Lower drops idle corpses faster.",
       kDvarInt,
       {{"Stock", "Stock"}, {"1500", "1500"}, {"3000", "3000"}, {"4500", "4500"}, {"9000", "9000"}}},
      {"mw3_gfx_dynent_max", "Explosion Physics Props (CPU)", "dynEnt_explodeMaxEnts",
       "MW3 dynEnt_explodeMaxEnts: max dynamic debris props per explosion (saves CPU physics).",
       kDvarInt,
       {{"Stock", "Stock"}, {"0", "0"}, {"4", "4"}, {"8", "8"}, {"16", "16"}, {"20", "20"}}},
      {"mw3_gfx_phys_sleep", "Physics Sleep Delay (CPU)", "phys_autoDisableTime",
       "MW3 phys_autoDisableTime: seconds before idle rigid bodies go to sleep (lower saves CPU).",
       kDvarFloat,
       {{"Stock", "Stock"}, {"0.2", "0.2"}, {"0.5", "0.5"}, {"0.9", "0.9"}, {"1.5", "1.5"}}},
      {"mw3_gfx_fov", "Field of View FOV (CPU/GPU)", "cg_fov",
       "MW3 cg_fov: camera field of view in degrees (higher renders more objects). Stock default.",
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
      {"mw3_gfx_fov_scale", "FOV Scale (CPU/GPU)", "cg_fovScale",
       "MW3 cg_fovScale: multiplier applied to FOV. Stock keeps developer default.",
       kDvarFloat,
       {{"Stock", "Stock"},
        {"1.00x", "1.0"},
        {"1.10x", "1.1"},
        {"1.15x", "1.15"},
        {"1.20x", "1.2"},
        {"1.25x", "1.25"}}},
      {"mw3_gfx_game_fps", "Engine FPS Readout (CPU)", "cg_drawFPS",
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
