// IW5 Multiplayer Bot Warfare native runtime bridge (COD_MW3_MP.nro / default_mp.xex TU24).
// Ported from codxenon/iw5-bot-warfare-xenon (v2.4.1-xenon) and codxenon/codxe IW5 TU24 ABI.
#ifdef MW3_BUILD_MP

#include "mw3_botwarfare_embedded.h"
#include "mw3_gsc_loader.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

REXCVAR_DECLARE(bool, mw3_bot_warfare);
REXCVAR_DECLARE(int32_t, mw3_bot_count);

// Guest functions in default_mp.xex (TU24) called or hooked by Bot Warfare.
REX_EXTERN(__imp__sub_821EEBF0);  // DB_FindXAssetHeader
REX_EXTERN(__imp__sub_821EEEB0);  // DB_IsXAssetDefault
REX_EXTERN(__imp__sub_82244378);  // G_ShutdownGame
REX_EXTERN(__imp__sub_823335F0);  // PMem_AllocFromSource_NoDebug
REX_EXTERN(__imp__sub_822660E8);  // Scr_GetFunction
REX_EXTERN(__imp__sub_822B13E8);  // Scr_RegisterFunction
REX_EXTERN(__imp__sub_82233538);  // PlayerCmd_GetViewmodel
REX_EXTERN(__imp__sub_8232FEB8);  // Dvar_SetInt (CL_AllocatePerLocalClientMemory caller)
REX_EXTERN(__imp__sub_82272800);  // G_SelectWeapon
REX_EXTERN(__imp__sub_822C7D60);  // SV_ClientThink
REX_EXTERN(__imp__sub_822CE380);  // SV_CalcPings

// Helpers invoked directly via guest __imp__ (never hooked here, free to inline).
REX_EXTERN(__imp__sub_8232E100);  // Dvar_FindMalleableVar
REX_EXTERN(__imp__sub_823303E8);  // Dvar_SetStringByName
REX_EXTERN(__imp__sub_822BFAB8);  // Scr_AddInt
REX_EXTERN(__imp__sub_822BFB60);  // Scr_AddUndefined
REX_EXTERN(__imp__sub_822BFC68);  // Scr_AddString
REX_EXTERN(__imp__sub_822BFBD0);  // Scr_AddEntityNum
REX_EXTERN(__imp__sub_822BD368);  // Scr_ErrorInternal
REX_EXTERN(__imp__sub_822BEB30);  // Scr_GetInt
REX_EXTERN(__imp__sub_822BEDD8);  // Scr_GetFloat
REX_EXTERN(__imp__sub_822BF108);  // Scr_GetString
REX_EXTERN(__imp__sub_822BFA70);  // Scr_GetNumParam
REX_EXTERN(__imp__sub_8226FC80);  // G_IRand
REX_EXTERN(__imp__sub_8232A320);  // GetProtocolVersion
REX_EXTERN(__imp__sub_820E0B50);  // BG_NetDataChecksum
REX_EXTERN(__imp__sub_822889F0);  // SV_Cmd_TokenizeString
REX_EXTERN(__imp__sub_822C8AB0);  // SV_DirectConnect
REX_EXTERN(__imp__sub_82288A10);  // SV_Cmd_EndTokenizedString
REX_EXTERN(__imp__sub_822C6DD0);  // SV_SendClientGameState
REX_EXTERN(__imp__sub_822C6F50);  // SV_ClientEnterWorld

namespace {

using namespace mw3::mod;

constexpr int kMaxClients = 18;
constexpr uint16_t kEntityNumNone = 2047;
constexpr uint32_t kCallerAllocateMaxClientsLr = 0x8217651Cu;

// Verified IW5 TU24 MP globals & struct offsets (codxenon/codxe symbols.h + structs.h).
constexpr uint32_t kVaGEntities = 0x82DCCC80u;
constexpr uint32_t kSizeofGEntity = 640u;
constexpr uint32_t kOffGEntityClient = 344u;

constexpr uint32_t kVaLevel = 0x82FDA080u;  // level_locals_t.clients (+0)
constexpr uint32_t kSizeofGClient = 14720u;
constexpr uint32_t kOffPsDeltaAngles = 96u;
constexpr uint32_t kOffPsViewAngles = 344u;
constexpr uint32_t kOffPsOffHand = 868u;
constexpr uint32_t kOffPsWeapon = 880u;

constexpr uint32_t kVaSvsNumClients = 0x836C630Cu;
constexpr uint32_t kVaSvsClients = 0x836C6310u;
constexpr uint32_t kSizeofClientT = 428928u;
constexpr uint32_t kOffClientState = 0u;
constexpr uint32_t kOffClientRemoteAddrType = 40u;  // netchan.remoteAddress.type (0 = NA_BOT)
constexpr uint32_t kOffClientReliableSeq = 134756u;
constexpr uint32_t kOffClientReliableAck = 134760u;
constexpr uint32_t kOffClientGEntity = 136220u;
constexpr uint32_t kOffClientLastPacketTime = 136340u;
constexpr uint32_t kOffClientPing = 136360u;
constexpr uint32_t kOffClientScriptId = 217830u;
constexpr uint32_t kOffClientIsTestClient = 217836u;

constexpr uint32_t kSizeofUsercmd = 44u;
constexpr int kConDisconnected = 0;
constexpr int kNsInvalidNetSrc = 6;

constexpr uint32_t kTokenAddTestClient = 0xEEu;
constexpr uint32_t kTokenOpenFile = 0x99u;
constexpr uint32_t kTokenCloseFile = 0x9Au;
constexpr uint32_t kTokenFprintln = 0x9Bu;
constexpr uint32_t kTokenFreadln = 0x9Du;

// Five zero-caller pure-blr guest stub VAs in default_mp.xex (used as GSC function pointers).
constexpr uint32_t kStubAddTestClientVa = 0x820D89F0u;
constexpr uint32_t kStubOpenFileVa = 0x820E7820u;
constexpr uint32_t kStubCloseFileVa = 0x820E7A24u;
constexpr uint32_t kStubFprintlnVa = 0x820F26ECu;
constexpr uint32_t kStubFreadlnVa = 0x820F2DFCu;

enum CmdButton : uint32_t {
  kBtnAttack = 1u << 0,
  kBtnSprint = 1u << 1,
  kBtnMelee = 1u << 2,
  kBtnActivate = 1u << 3,
  kBtnReload = 1u << 4,
  kBtnUseReload = 1u << 5,
  kBtnLeanLeft = 1u << 6,
  kBtnLeanRight = 1u << 7,
  kBtnProne = 1u << 8,
  kBtnCrouch = 1u << 9,
  kBtnUp = 1u << 10,
  kBtnAds = 1u << 11,
  kBtnBreath = 1u << 13,
  kBtnFrag = 1u << 14,
  kBtnOffhandSec = 1u << 15,
  kBtnThrow = 1u << 19,
  kBtnRemote = 1u << 20,
};

struct BotActionEntry {
  const char* name;
  uint32_t button;
};

constexpr BotActionEntry kBotActions[] = {
    {"gostand", kBtnUp},
    {"gocrouch", kBtnCrouch},
    {"goprone", kBtnProne},
    {"fire", kBtnAttack},
    {"attack", kBtnAttack},
    {"melee", kBtnMelee},
    {"frag", kBtnFrag},
    {"smoke", kBtnOffhandSec},
    {"reload", kBtnReload},
    {"sprint", kBtnSprint},
    {"leanleft", kBtnLeanLeft},
    {"leanright", kBtnLeanRight},
    {"ads", kBtnAds | kBtnThrow},
    {"speed_throw", kBtnAds | kBtnThrow},
    {"holdbreath", kBtnBreath},
    {"usereload", kBtnUseReload},
    {"activate", kBtnActivate},
    {"use", kBtnActivate},
    {"remote", kBtnRemote},
    {"crouch", kBtnCrouch},
    {"prone", kBtnProne},
};

struct BotMovementInfo {
  bool active = false;
  uint32_t buttons = 0;
  uint32_t weapon = 0;
  bool has_move = false;
  int8_t forward_move = 0;
  int8_t right_move = 0;
  bool has_angles = false;
  float angles[3]{};
  bool has_remote_angles = false;
  int8_t remote_angles[2]{};
  uint16_t melee_charge_ent = kEntityNumNone;
  uint8_t melee_charge_dist = 0;
};

std::mutex g_bot_mtx;
std::array<BotMovementInfo, kMaxClients> g_botai{};
uint32_t g_bot_port = 0;
std::atomic<int32_t> g_applied_bot_count{-1};
bool g_logged_first_bot_spawn = false;
GscOverrideStore g_gsc_store("bot_warfare", __imp__sub_823335F0, LookupEmbeddedBotWarfareFile);

struct ScriptFileSlot {
  std::FILE* fp = nullptr;
  const uint8_t* mem = nullptr;
  size_t mem_len = 0;
  size_t mem_pos = 0;

  bool IsOpen() const { return fp != nullptr || mem != nullptr; }

  void Reset() {
    if (fp) {
      std::fclose(fp);
      fp = nullptr;
    }
    mem = nullptr;
    mem_len = 0;
    mem_pos = 0;
  }
};

constexpr size_t kMaxScriptFiles = 64;
std::array<ScriptFileSlot, kMaxScriptFiles> g_script_files{};

void CloseAllScriptFiles() {
  for (auto& slot : g_script_files) {
    slot.Reset();
  }
}

void ResetBotState() {
  for (auto& b : g_botai) {
    b = BotMovementInfo{};
    b.melee_charge_ent = kEntityNumNone;
  }
}

inline int Angle2Short(float angle) {
  return static_cast<int>(angle * (65536.0f / 360.0f)) & 0xFFFF;
}

inline int8_t ClampMove(int v) {
  return static_cast<int8_t>(std::clamp(v, -SCHAR_MAX, SCHAR_MAX));
}

inline uint8_t ClampByte(int v) {
  return static_cast<uint8_t>(std::clamp(v, 0, UCHAR_MAX));
}

inline uint16_t ClampEntityNum(int v) {
  return (v < 0 || v > kEntityNumNone) ? kEntityNumNone : static_cast<uint16_t>(v);
}

int32_t GuestScrGetNumParam(PPCContext& ctx, uint8_t* base) {
  GuestStackFrame frame(ctx, 256);
  __imp__sub_822BFA70(ctx, base);
  return ctx.r3.s32;
}

int32_t GuestScrGetInt(PPCContext& ctx, uint8_t* base, uint32_t idx) {
  GuestStackFrame frame(ctx, 256);
  ctx.r3.u64 = idx;
  __imp__sub_822BEB30(ctx, base);
  return ctx.r3.s32;
}

float GuestScrGetFloat(PPCContext& ctx, uint8_t* base, uint32_t idx) {
  GuestStackFrame frame(ctx, 256);
  ctx.r3.u64 = idx;
  __imp__sub_822BEDD8(ctx, base);
  return static_cast<float>(ctx.f1.f64);
}

std::string GuestScrGetString(PPCContext& ctx, uint8_t* base, uint32_t idx) {
  GuestStackFrame frame(ctx, 256);
  ctx.r3.u64 = idx;
  __imp__sub_822BF108(ctx, base);
  return ReadGuestCString(base, ctx.r3.u32, 1024);
}

void GuestScrAddInt(PPCContext& ctx, uint8_t* base, int32_t val) {
  GuestStackFrame frame(ctx, 256);
  ctx.r3.s64 = val;
  __imp__sub_822BFAB8(ctx, base);
}

void GuestScrAddUndefined(PPCContext& ctx, uint8_t* base) {
  GuestStackFrame frame(ctx, 256);
  __imp__sub_822BFB60(ctx, base);
}

void GuestScrErrorInternal(PPCContext& ctx, uint8_t* base) {
  GuestStackFrame frame(ctx, 256);
  __imp__sub_822BD368(ctx, base);
}

int GetMaxClients(PPCContext& ctx, uint8_t* base) {
  uint32_t dvar_va = 0;
  {
    GuestStackFrame frame(ctx, 512);
    const uint32_t name_va = frame.PushString(base, "sv_maxclients");
    ctx.r3.u64 = name_va;
    __imp__sub_8232E100(ctx, base);
    dvar_va = ctx.r3.u32;
  }
  if (dvar_va < 0x10000u)
    return 0;

  // dvar_t.current.integer is at offset +8.
  const int32_t max_clients = GuestRead<int32_t>(base, dvar_va + 8);
  const int32_t alloc_clients = GuestRead<int32_t>(base, kVaSvsNumClients);
  if (max_clients <= 0 || alloc_clients <= 0)
    return 0;
  return (std::min)({max_clients, alloc_clients, kMaxClients});
}

BotMovementInfo* ValidateBotEntity(PPCContext& ctx, uint8_t* base, uint16_t entnum, uint16_t classnum) {
  if (classnum != 0 || entnum >= kMaxClients ||
      GuestRead<uint32_t>(base, kVaGEntities + entnum * kSizeofGEntity + kOffGEntityClient) == 0) {
    GuestScrErrorInternal(ctx, base);
    return nullptr;
  }
  return &g_botai[entnum];
}

void RegisterBuiltin(PPCContext& ctx, uint8_t* base, uint32_t fn_va, uint32_t token) {
  GuestStackFrame frame(ctx, 256);
  ctx.r3.u64 = fn_va;
  ctx.r4.u64 = 0;
  ctx.r5.u64 = token;
  __imp__sub_822B13E8(ctx, base);
}

void GuestSetDvarString(PPCContext& ctx, uint8_t* base, std::string_view name,
                        std::string_view value) {
  GuestStackFrame frame(ctx, 512);
  const uint32_t name_va = frame.PushString(base, name);
  const uint32_t val_va = frame.PushString(base, value);
  ctx.r3.u64 = name_va;
  ctx.r4.u64 = val_va;
  __imp__sub_823303E8(ctx, base);
}

std::filesystem::path ResolveSafeModPath(std::string_view rel_path) {
  std::string clean(rel_path);
  std::replace(clean.begin(), clean.end(), '\\', '/');
  std::filesystem::path rel(clean);
  std::filesystem::path combined = g_gsc_store.ModDir() / rel.lexically_normal();
  return combined;
}

}  // namespace

// DB_FindXAssetHeader(XAssetType type, const char* name, int allowCreateDefault)
REX_HOOK_RAW(sub_821EEBF0) {
  const uint32_t type = ctx.r3.u32;
  const uint32_t name_va = ctx.r4.u32;
  if (REXCVAR_GET(mw3_bot_warfare) && type == kAssetTypeScriptFile && name_va >= 0x10000u) {
    const std::string name = ReadGuestCString(base, name_va, 256);
    if (!name.empty()) {
      std::lock_guard lock(g_bot_mtx);
      if (const uint32_t sf_va = g_gsc_store.FindOrLoad(ctx, base, name)) {
        ctx.r3.u64 = sf_va;
        return;
      }
    }
  }
  __imp__sub_821EEBF0(ctx, base);
}

// DB_IsXAssetDefault(XAssetType type, const char* name)
REX_HOOK_RAW(sub_821EEEB0) {
  const uint32_t type = ctx.r3.u32;
  const uint32_t name_va = ctx.r4.u32;
  if (REXCVAR_GET(mw3_bot_warfare) && type == kAssetTypeScriptFile && name_va >= 0x10000u) {
    const std::string name = ReadGuestCString(base, name_va, 256);
    std::lock_guard lock(g_bot_mtx);
    if (g_gsc_store.FindLoaded(name) != 0) {
      ctx.r3.u64 = 0;
      return;
    }
  }
  __imp__sub_821EEEB0(ctx, base);
}

// G_ShutdownGame(int freeScripts)
REX_HOOK_RAW(sub_82244378) {
  const int32_t free_scripts = ctx.r3.s32;
  __imp__sub_82244378(ctx, base);
  if (REXCVAR_GET(mw3_bot_warfare)) {
    std::lock_guard lock(g_bot_mtx);
    CloseAllScriptFiles();
    ResetBotState();
    g_applied_bot_count.store(-1, std::memory_order_relaxed);
    g_logged_first_bot_spawn = false;
    g_gsc_store.Reset(free_scripts != 0);
  }
}

// Dvar_SetInt(dvar_t* dvar, int value) — unclamp offline sv_maxclients in CL_AllocatePerLocalClientMemory.
REX_HOOK_RAW(sub_8232FEB8) {
  if (REXCVAR_GET(mw3_bot_warfare) && static_cast<uint32_t>(ctx.lr) == kCallerAllocateMaxClientsLr) {
    ctx.r4.u64 = kMaxClients;
  }
  __imp__sub_8232FEB8(ctx, base);
}

// Scr_GetFunction(const char** pName, int* type)
REX_HOOK_RAW(sub_822660E8) {
  const uint32_t p_name = ctx.r3.u32;
  __imp__sub_822660E8(ctx, base);
  const uint64_t orig_res = ctx.r3.u64;

  if (!p_name && REXCVAR_GET(mw3_bot_warfare)) {
    const int32_t bot_count = std::clamp(REXCVAR_GET(mw3_bot_count), 0, kMaxClients - 1);
    std::string mod_dir_str;
    {
      std::lock_guard lock(g_bot_mtx);
      CloseAllScriptFiles();
      ResetBotState();
      g_logged_first_bot_spawn = false;
      mod_dir_str = g_gsc_store.ModDir().string();
      RegisterBuiltin(ctx, base, kStubAddTestClientVa, kTokenAddTestClient);
      RegisterBuiltin(ctx, base, kStubOpenFileVa, kTokenOpenFile);
      RegisterBuiltin(ctx, base, kStubCloseFileVa, kTokenCloseFile);
      RegisterBuiltin(ctx, base, kStubFprintlnVa, kTokenFprintln);
      RegisterBuiltin(ctx, base, kStubFreadlnVa, kTokenFreadln);
    }
    GuestSetDvarString(ctx, base, "bots_main_firstIsHost", "1");
    GuestSetDvarString(ctx, base, "bots_main_waitForHostTime", "2");
    if (bot_count > 0) {
      const std::string count_str = std::to_string(bot_count);
      GuestSetDvarString(ctx, base, "bots_manage_fill_mode", "1");
      GuestSetDvarString(ctx, base, "bots_manage_fill", count_str);
      GuestSetDvarString(ctx, base, "bots_manage_fill_kick", "1");
    } else {
      GuestSetDvarString(ctx, base, "bots_manage_fill_mode", "1");
      GuestSetDvarString(ctx, base, "bots_manage_fill", "0");
      GuestSetDvarString(ctx, base, "bots_manage_fill_kick", "1");
    }
    g_applied_bot_count.store(bot_count, std::memory_order_relaxed);
    REXLOG_WARN(
        "[bot_warfare] Ready: 5 builtins registered, auto-fill={} bots (embedded={} files, sd={})",
        bot_count, EmbeddedBotWarfareFileCount(), mod_dir_str);
  }
  ctx.r3.u64 = orig_res;
}

// GScr_AddTestClient([name])
REX_HOOK_RAW(sub_820D89F0) {
  std::lock_guard lock(g_bot_mtx);
  const int32_t nparams = GuestScrGetNumParam(ctx, base);
  if (nparams > 1) {
    GuestScrErrorInternal(ctx, base);
    return;
  }

  std::string requested_name;
  if (nparams == 1) {
    requested_name = GuestScrGetString(ctx, base, 0);
  }

  const uint32_t clients_va = GuestRead<uint32_t>(base, kVaSvsClients);
  const int32_t max_clients = GetMaxClients(ctx, base);
  if (clients_va < 0x10000u || max_clients <= 0) {
    REXLOG_WARN("[bot_warfare] addtestclient skipped: clients=0x{:08X} maxClients={}",
                clients_va, max_clients);
    return;
  }

  int client_num = 0;
  for (; client_num < max_clients; ++client_num) {
    if (GuestRead<int32_t>(base, clients_va + client_num * kSizeofClientT + kOffClientState) ==
        kConDisconnected) {
      break;
    }
  }
  if (client_num >= max_clients) {
    return;
  }

  char bot_name[32]{};
  if (nparams == 1) {
    size_t len = 0;
    for (unsigned char c : requested_name) {
      if (len + 1 >= sizeof(bot_name))
        break;
      if (c >= 0x20 && c != '\\' && c != '"' && c != ';')
        bot_name[len++] = static_cast<char>(c);
    }
    bot_name[len] = '\0';
    if (len == 0)
      return;
  } else {
    std::snprintf(bot_name, sizeof(bot_name), "Bot_%d", client_num);
  }

  const uint32_t bot_port = g_bot_port++;
  int32_t proto = 0, checksum = 0, xuid_hi = 0, xuid_lo = 0;
  {
    GuestStackFrame frame(ctx, 256);
    __imp__sub_8232A320(ctx, base);
    proto = ctx.r3.s32;
    __imp__sub_820E0B50(ctx, base);
    checksum = ctx.r3.s32;
    ctx.r3.s64 = 0;
    ctx.r4.s64 = INT_MAX;
    __imp__sub_8226FC80(ctx, base);
    xuid_hi = ctx.r3.s32;
    ctx.r3.s64 = 0;
    ctx.r4.s64 = INT_MAX;
    __imp__sub_8226FC80(ctx, base);
    xuid_lo = ctx.r3.s32;
  }

  char connect_buf[512]{};
  std::snprintf(connect_buf, sizeof(connect_buf),
                "connect bot%u "
                "\"snaps\\20\\rate\\5000\\name\\%s\\natType\\1\\protocol\\%i\\checksum\\%i\\"
                "challenge\\0\\statver\\26 3648679816\\invited\\1\\xuid\\%08x%08x\\"
                "onlineStats\\0\\migrating\\0\\qport\\%u\"",
                bot_port, bot_name, proto, checksum, static_cast<uint32_t>(xuid_hi),
                static_cast<uint32_t>(xuid_lo), bot_port);

  {
    GuestStackFrame frame(ctx, 1024);
    const uint32_t cmd_str_va = frame.PushString(base, connect_buf);
    ctx.r3.u64 = cmd_str_va;
    __imp__sub_822889F0(ctx, base);

    // SV_DirectConnect(netadr_t from): 16-byte BE struct passed in r3:r4.
    const uint32_t local_net_id = static_cast<uint32_t>(kNsInvalidNetSrc + client_num + 1);
    ctx.r3.u64 = 0;
    ctx.r4.u64 = (static_cast<uint64_t>(static_cast<uint16_t>(bot_port)) << 48) |
                 static_cast<uint64_t>(local_net_id);
    __imp__sub_822C8AB0(ctx, base);
    __imp__sub_82288A10(ctx, base);
  }

  const uint32_t client_va = clients_va + client_num * kSizeofClientT;
  const int32_t state = GuestRead<int32_t>(base, client_va + kOffClientState);
  const uint32_t gentity_va = GuestRead<uint32_t>(base, client_va + kOffClientGEntity);
  if (state == kConDisconnected || gentity_va < 0x10000u) {
    REXLOG_WARN("[bot_warfare] addtestclient failed after SV_DirectConnect: slot={} state={} gent=0x{:08X}",
                client_num, state, gentity_va);
    return;
  }

  GuestWrite<uint16_t>(base, client_va + kOffClientScriptId, 1023);
  GuestWrite<int32_t>(base, client_va + kOffClientIsTestClient, 1);
  GuestWrite<int32_t>(base, gentity_va + 0, client_num);

  {
    GuestStackFrame frame(ctx, 512);
    const uint32_t cmd_va = frame.Alloc(kSizeofUsercmd, 4);
    std::memset(GuestRaw(base, cmd_va), 0, kSizeofUsercmd);
    rex::memory::MarkStoreCardsAt(base, cmd_va, kSizeofUsercmd);
    ctx.r3.u64 = client_va;
    __imp__sub_822C6DD0(ctx, base);
    ctx.r3.u64 = client_va;
    ctx.r4.u64 = cmd_va;
    __imp__sub_822C6F50(ctx, base);
  }

  g_botai[client_num] = BotMovementInfo{};
  g_botai[client_num].melee_charge_ent = kEntityNumNone;

  if (!g_logged_first_bot_spawn) {
    g_logged_first_bot_spawn = true;
    REXLOG_WARN("[bot_warfare] Spawned first bot '{}' (slot={}, maxClients={})", bot_name,
                client_num, max_clients);
  }

  GuestStackFrame frame(ctx, 256);
  ctx.r3.s64 = client_num;
  ctx.r4.u64 = 0;
  __imp__sub_822BFBD0(ctx, base);
}

// GScr_OpenFile(filename, mode)
REX_HOOK_RAW(sub_820E7820) {
  std::lock_guard lock(g_bot_mtx);
  if (GuestScrGetNumParam(ctx, base) != 2) {
    GuestScrErrorInternal(ctx, base);
    return;
  }
  const std::string rel_name = GuestScrGetString(ctx, base, 0);
  const std::string mode = GuestScrGetString(ctx, base, 1);

  const char* fmode = nullptr;
  bool is_read = false;
  if (CaseInsensitiveCompare(mode.c_str(), "read") == 0) {
    fmode = "rb";
    is_read = true;
  } else if (CaseInsensitiveCompare(mode.c_str(), "write") == 0) {
    fmode = "wb";
  } else if (CaseInsensitiveCompare(mode.c_str(), "append") == 0) {
    fmode = "ab";
  } else {
    GuestScrAddInt(ctx, base, 0);
    return;
  }

  const std::filesystem::path full_path = ResolveSafeModPath(rel_name);
  if (fmode[0] == 'w' || fmode[0] == 'a') {
    std::error_code ec;
    std::filesystem::create_directories(full_path.parent_path(), ec);
  }

  int handle = 0;
  for (size_t i = 0; i < kMaxScriptFiles; ++i) {
    if (!g_script_files[i].IsOpen()) {
      std::FILE* fp = std::fopen(full_path.string().c_str(), fmode);
      if (fp) {
        g_script_files[i].fp = fp;
        handle = static_cast<int>(i + 1);
      } else if (is_read) {
        const uint8_t* emb_data = nullptr;
        size_t emb_size = 0;
        if (LookupEmbeddedBotWarfareFile(rel_name, emb_data, emb_size) && emb_data) {
          g_script_files[i].mem = emb_data;
          g_script_files[i].mem_len = emb_size;
          g_script_files[i].mem_pos = 0;
          handle = static_cast<int>(i + 1);
        }
      }
      break;
    }
  }
  GuestScrAddInt(ctx, base, handle);
}

// GScr_CloseFile(handle)
REX_HOOK_RAW(sub_820E7A24) {
  std::lock_guard lock(g_bot_mtx);
  if (GuestScrGetNumParam(ctx, base) != 1) {
    GuestScrErrorInternal(ctx, base);
    return;
  }
  const int32_t handle = GuestScrGetInt(ctx, base, 0);
  if (handle <= 0 || static_cast<size_t>(handle) > kMaxScriptFiles ||
      !g_script_files[handle - 1].IsOpen()) {
    GuestScrAddInt(ctx, base, 0);
    return;
  }
  auto& slot = g_script_files[handle - 1];
  int ok = 1;
  if (slot.fp) {
    ok = (std::fclose(slot.fp) == 0) ? 1 : 0;
    slot.fp = nullptr;
  }
  slot.mem = nullptr;
  slot.mem_len = 0;
  slot.mem_pos = 0;
  GuestScrAddInt(ctx, base, ok);
}

// GScr_WriteLine(handle, contents)
REX_HOOK_RAW(sub_820F26EC) {
  std::lock_guard lock(g_bot_mtx);
  if (GuestScrGetNumParam(ctx, base) != 2) {
    GuestScrErrorInternal(ctx, base);
    return;
  }
  const int32_t handle = GuestScrGetInt(ctx, base, 0);
  if (handle <= 0 || static_cast<size_t>(handle) > kMaxScriptFiles ||
      !g_script_files[handle - 1].fp) {
    GuestScrAddInt(ctx, base, 0);
    return;
  }
  const std::string line = GuestScrGetString(ctx, base, 1);
  const int ok = std::fprintf(g_script_files[handle - 1].fp, "%s\n", line.c_str()) >= 0 ? 1 : 0;
  GuestScrAddInt(ctx, base, ok);
}

// GScr_ReadLine(handle)
REX_HOOK_RAW(sub_820F2DFC) {
  std::lock_guard lock(g_bot_mtx);
  if (GuestScrGetNumParam(ctx, base) != 1) {
    GuestScrErrorInternal(ctx, base);
    return;
  }
  const int32_t handle = GuestScrGetInt(ctx, base, 0);
  if (handle <= 0 || static_cast<size_t>(handle) > kMaxScriptFiles ||
      !g_script_files[handle - 1].IsOpen()) {
    GuestScrAddUndefined(ctx, base);
    return;
  }
  auto& slot = g_script_files[handle - 1];
  char line[4096];
  size_t len = 0;
  if (slot.fp) {
    if (!std::fgets(line, sizeof(line), slot.fp)) {
      GuestScrAddUndefined(ctx, base);
      return;
    }
    len = std::strlen(line);
  } else {
    if (slot.mem_pos >= slot.mem_len) {
      GuestScrAddUndefined(ctx, base);
      return;
    }
    while (slot.mem_pos < slot.mem_len && len + 1 < sizeof(line)) {
      const char ch = static_cast<char>(slot.mem[slot.mem_pos++]);
      line[len++] = ch;
      if (ch == '\n')
        break;
    }
    line[len] = '\0';
  }
  while (len && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
    line[--len] = '\0';
  }
  GuestStackFrame frame(ctx, 4352);
  const uint32_t str_va = frame.PushString(base, std::string_view(line, len));
  ctx.r3.u64 = str_va;
  __imp__sub_822BFC68(ctx, base);
}

// PlayerCmd_GetViewmodel(scr_entref_t entref) — dispatches bots_adapter_codxe custom commands.
REX_HOOK_RAW(sub_82233538) {
  const uint32_t entref_raw = ctx.r3.u32;
  const uint16_t entnum = static_cast<uint16_t>((entref_raw >> 16) & 0xFFFFu);
  const uint16_t classnum = static_cast<uint16_t>(entref_raw & 0xFFFFu);

  if (REXCVAR_GET(mw3_bot_warfare) && GuestScrGetNumParam(ctx, base) > 0) {
    const std::string selector = GuestScrGetString(ctx, base, 0);
    std::lock_guard lock(g_bot_mtx);

    if (CaseInsensitiveCompare(selector.c_str(), "botaction") == 0) {
      BotMovementInfo* bot = ValidateBotEntity(ctx, base, entnum, classnum);
      if (!bot || GuestScrGetNumParam(ctx, base) != 2) {
        if (bot)
          GuestScrErrorInternal(ctx, base);
        return;
      }
      const std::string act = GuestScrGetString(ctx, base, 1);
      if (act.empty() || (act[0] != '+' && act[0] != '-')) {
        GuestScrErrorInternal(ctx, base);
        return;
      }
      for (const auto& entry : kBotActions) {
        if (CaseInsensitiveCompare(act.c_str() + 1, entry.name) == 0) {
          if (act[0] == '+')
            bot->buttons |= entry.button;
          else
            bot->buttons &= ~entry.button;
          bot->active = true;
          return;
        }
      }
      GuestScrErrorInternal(ctx, base);
      return;
    }

    if (CaseInsensitiveCompare(selector.c_str(), "botstop") == 0) {
      BotMovementInfo* bot = ValidateBotEntity(ctx, base, entnum, classnum);
      if (!bot || GuestScrGetNumParam(ctx, base) != 1) {
        if (bot)
          GuestScrErrorInternal(ctx, base);
        return;
      }
      bot->buttons = 0;
      bot->active = true;
      bot->has_move = false;
      bot->has_remote_angles = false;
      bot->melee_charge_ent = kEntityNumNone;
      bot->melee_charge_dist = 0;
      const uint32_t clients_va = GuestRead<uint32_t>(base, kVaLevel);
      if (clients_va >= 0x10000u) {
        const uint32_t ps_va = clients_va + entnum * kSizeofGClient;
        for (int i = 0; i < 3; ++i)
          bot->angles[i] = GuestRead<float>(base, ps_va + kOffPsViewAngles + i * 4);
        bot->weapon = GuestRead<uint32_t>(base, ps_va + kOffPsWeapon);
      }
      return;
    }

    if (CaseInsensitiveCompare(selector.c_str(), "botmovement") == 0) {
      BotMovementInfo* bot = ValidateBotEntity(ctx, base, entnum, classnum);
      if (!bot || GuestScrGetNumParam(ctx, base) != 3) {
        if (bot)
          GuestScrErrorInternal(ctx, base);
        return;
      }
      bot->forward_move = ClampMove(GuestScrGetInt(ctx, base, 1));
      bot->right_move = ClampMove(GuestScrGetInt(ctx, base, 2));
      bot->has_move = true;
      bot->active = true;
      return;
    }

    if (CaseInsensitiveCompare(selector.c_str(), "botmeleeparams") == 0) {
      BotMovementInfo* bot = ValidateBotEntity(ctx, base, entnum, classnum);
      if (!bot || GuestScrGetNumParam(ctx, base) != 3) {
        if (bot)
          GuestScrErrorInternal(ctx, base);
        return;
      }
      bot->melee_charge_ent = ClampEntityNum(GuestScrGetInt(ctx, base, 1));
      bot->melee_charge_dist = ClampByte(static_cast<int>(GuestScrGetFloat(ctx, base, 2)));
      bot->active = true;
      return;
    }

    if (CaseInsensitiveCompare(selector.c_str(), "botremoteangles") == 0) {
      BotMovementInfo* bot = ValidateBotEntity(ctx, base, entnum, classnum);
      if (!bot || GuestScrGetNumParam(ctx, base) != 3) {
        if (bot)
          GuestScrErrorInternal(ctx, base);
        return;
      }
      bot->remote_angles[0] = ClampMove(static_cast<int>(GuestScrGetFloat(ctx, base, 1)));
      bot->remote_angles[1] = ClampMove(static_cast<int>(GuestScrGetFloat(ctx, base, 2)));
      bot->has_remote_angles = true;
      bot->active = true;
      return;
    }

    if (CaseInsensitiveCompare(selector.c_str(), "botangles") == 0) {
      BotMovementInfo* bot = ValidateBotEntity(ctx, base, entnum, classnum);
      if (!bot || GuestScrGetNumParam(ctx, base) != 4) {
        if (bot)
          GuestScrErrorInternal(ctx, base);
        return;
      }
      for (int i = 0; i < 3; ++i)
        bot->angles[i] = GuestScrGetFloat(ctx, base, static_cast<uint32_t>(i + 1));
      bot->has_angles = true;
      bot->active = true;
      return;
    }
  }

  ctx.r3.u64 = entref_raw;
  __imp__sub_82233538(ctx, base);
}

// G_SelectWeapon(int clientNum, Weapon weapon)
REX_HOOK_RAW(sub_82272800) {
  const int32_t client_num = ctx.r3.s32;
  const uint32_t weapon = ctx.r4.u32;
  if (REXCVAR_GET(mw3_bot_warfare) && client_num >= 0 && client_num < kMaxClients) {
    std::lock_guard lock(g_bot_mtx);
    g_botai[client_num].weapon = weapon;
  }
  __imp__sub_82272800(ctx, base);
}

// SV_ClientThink(client_t* client, usercmd_s* cmd)
REX_HOOK_RAW(sub_822C7D60) {
  const uint32_t client_va = ctx.r3.u32;
  const uint32_t cmd_va = ctx.r4.u32;
  if (!REXCVAR_GET(mw3_bot_warfare) || client_va < 0x10000u || cmd_va < 0x10000u) {
    __imp__sub_822C7D60(ctx, base);
    return;
  }

  const uint32_t clients_va = GuestRead<uint32_t>(base, kVaSvsClients);
  if (clients_va < 0x10000u || client_va < clients_va ||
      ((client_va - clients_va) % kSizeofClientT) != 0) {
    __imp__sub_822C7D60(ctx, base);
    return;
  }

  const int32_t client_num = static_cast<int32_t>((client_va - clients_va) / kSizeofClientT);
  if (client_num < 0 || client_num >= GetMaxClients(ctx, base) ||
      GuestRead<int32_t>(base, client_va + kOffClientRemoteAddrType) != 0) {
    __imp__sub_822C7D60(ctx, base);
    return;
  }

  GuestWrite<int32_t>(base, client_va + kOffClientReliableAck,
                      GuestRead<int32_t>(base, client_va + kOffClientReliableSeq));
  GuestWrite<int32_t>(base, client_va + kOffClientLastPacketTime,
                      GuestRead<int32_t>(base, cmd_va + 0));

  BotMovementInfo snapshot{};
  {
    std::lock_guard lock(g_bot_mtx);
    snapshot = g_botai[client_num];
  }
  if (!snapshot.active) {
    ctx.r3.u64 = client_va;
    ctx.r4.u64 = cmd_va;
    __imp__sub_822C7D60(ctx, base);
    return;
  }

  const uint32_t level_clients_va = GuestRead<uint32_t>(base, kVaLevel);
  if (level_clients_va < 0x10000u) {
    ctx.r3.u64 = client_va;
    ctx.r4.u64 = cmd_va;
    __imp__sub_822C7D60(ctx, base);
    return;
  }

  const uint32_t ps_va = level_clients_va + client_num * kSizeofGClient;
  const int32_t server_time = GuestRead<int32_t>(base, cmd_va + 0);
  const uint32_t ps_weapon = GuestRead<uint32_t>(base, ps_va + kOffPsWeapon);
  const uint32_t ps_offhand = GuestRead<uint32_t>(base, ps_va + kOffPsOffHand);

  GuestStackFrame frame(ctx, 512);
  const uint32_t bot_cmd_va = frame.Alloc(kSizeofUsercmd, 4);
  std::memset(GuestRaw(base, bot_cmd_va), 0, kSizeofUsercmd);

  GuestWrite<int32_t>(base, bot_cmd_va + 0, server_time);
  GuestWrite<uint32_t>(base, bot_cmd_va + 4, snapshot.buttons);
  GuestWrite<uint32_t>(base, bot_cmd_va + 20, snapshot.weapon != 0 ? snapshot.weapon : ps_weapon);
  GuestWrite<uint32_t>(base, bot_cmd_va + 24, ps_offhand);
  *reinterpret_cast<int8_t*>(GuestRaw(base, bot_cmd_va + 28)) =
      snapshot.has_move ? snapshot.forward_move : 0;
  *reinterpret_cast<int8_t*>(GuestRaw(base, bot_cmd_va + 29)) =
      snapshot.has_move ? snapshot.right_move : 0;
  GuestWrite<uint16_t>(base, bot_cmd_va + 32, snapshot.melee_charge_ent);
  *GuestRaw(base, bot_cmd_va + 34) = snapshot.melee_charge_dist;

  if (snapshot.has_angles) {
    for (int i = 0; i < 3; ++i) {
      const float delta = GuestRead<float>(base, ps_va + kOffPsDeltaAngles + i * 4);
      GuestWrite<int32_t>(base, bot_cmd_va + 8 + i * 4, Angle2Short(snapshot.angles[i] - delta));
    }
  }
  if (snapshot.has_remote_angles) {
    *reinterpret_cast<int8_t*>(GuestRaw(base, bot_cmd_va + 38)) = snapshot.remote_angles[0];
    *reinterpret_cast<int8_t*>(GuestRaw(base, bot_cmd_va + 39)) = snapshot.remote_angles[1];
  }
  rex::memory::MarkStoreCardsAt(base, bot_cmd_va, kSizeofUsercmd);

  ctx.r3.u64 = client_va;
  ctx.r4.u64 = bot_cmd_va;
  __imp__sub_822C7D60(ctx, base);
}

// SV_CalcPings()
REX_HOOK_RAW(sub_822CE380) {
  __imp__sub_822CE380(ctx, base);
  if (!REXCVAR_GET(mw3_bot_warfare))
    return;
  const uint64_t saved_r3 = ctx.r3.u64;
  const uint32_t clients_va = GuestRead<uint32_t>(base, kVaSvsClients);
  const int32_t max_clients = GetMaxClients(ctx, base);
  if (clients_va >= 0x10000u && max_clients > 0) {
    for (int i = 0; i < max_clients; ++i) {
      const uint32_t client_va = clients_va + i * kSizeofClientT;
      if (GuestRead<int32_t>(base, client_va + kOffClientRemoteAddrType) == 0) {
        GuestWrite<int32_t>(base, client_va + kOffClientPing, 0);
      }
    }
  }
  const int32_t prev = g_applied_bot_count.load(std::memory_order_relaxed);
  if (prev >= 0) {
    const int32_t desired = std::clamp(REXCVAR_GET(mw3_bot_count), 0, kMaxClients - 1);
    if (desired != prev) {
      g_applied_bot_count.store(desired, std::memory_order_relaxed);
      const std::string count_str = std::to_string(desired);
      GuestSetDvarString(ctx, base, "bots_manage_fill_mode", "1");
      GuestSetDvarString(ctx, base, "bots_manage_fill", count_str);
      GuestSetDvarString(ctx, base, "bots_manage_fill_kick", "1");
      REXLOG_WARN("[bot_warfare] Live auto-fill updated: {} -> {} bots", prev, desired);
    }
  }
  ctx.r3.u64 = saved_r3;
}

#endif  // MW3_BUILD_MP
