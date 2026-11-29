// MW3 Spec Ops / SP 2-tier Co-op Partner script loader (COD_MW3.nro / default.xex TU24).
// Tier 1: stock splitscreen / Special Ops engine support.
// Tier 2: optional external .gscbin override loader from mods/specops_bots/ gated by mw3_specops_ally_bot.
#ifndef MW3_BUILD_MP

#include "mw3_gsc_loader.h"

#include <mutex>
#include <string>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

REXCVAR_DECLARE(bool, mw3_specops_ally_bot);

REX_EXTERN(__imp__sub_8217EA50);  // SP DB_FindXAssetHeader
REX_EXTERN(__imp__sub_8217ED10);  // SP DB_IsXAssetDefault
REX_EXTERN(__imp__sub_82309428);  // SP PMem_AllocFromSource_NoDebug

namespace {

using namespace mw3::mod;

std::mutex g_sp_gsc_mtx;
bool g_sp_mod_logged = false;
GscOverrideStore g_sp_gsc_store("specops_bots", __imp__sub_82309428);

}  // namespace

// SP DB_FindXAssetHeader(XAssetType type, const char* name, int allowCreateDefault)
REX_HOOK_RAW(sub_8217EA50) {
  const uint32_t type = ctx.r3.u32;
  const uint32_t name_va = ctx.r4.u32;
  if (REXCVAR_GET(mw3_specops_ally_bot) && type == kAssetTypeScriptFile && name_va >= 0x10000u) {
    const std::string name = ReadGuestCString(base, name_va, 256);
    if (!name.empty()) {
      std::lock_guard lock(g_sp_gsc_mtx);
      if (!g_sp_mod_logged) {
        g_sp_mod_logged = true;
        REXLOG_INFO("[specops_bots] Spec Ops 2-tier Co-op Partner GSC loader active ({})",
                    g_sp_gsc_store.ModDir().string());
      }
      if (const uint32_t sf_va = g_sp_gsc_store.FindOrLoad(ctx, base, name)) {
        ctx.r3.u64 = sf_va;
        return;
      }
    }
  }
  __imp__sub_8217EA50(ctx, base);
}

// SP DB_IsXAssetDefault(XAssetType type, const char* name)
REX_HOOK_RAW(sub_8217ED10) {
  const uint32_t type = ctx.r3.u32;
  const uint32_t name_va = ctx.r4.u32;
  if (REXCVAR_GET(mw3_specops_ally_bot) && type == kAssetTypeScriptFile && name_va >= 0x10000u) {
    const std::string name = ReadGuestCString(base, name_va, 256);
    std::lock_guard lock(g_sp_gsc_mtx);
    if (g_sp_gsc_store.FindLoaded(name) != 0) {
      ctx.r3.u64 = 0;
      return;
    }
  }
  __imp__sub_8217ED10(ctx, base);
}

#endif  // !MW3_BUILD_MP
