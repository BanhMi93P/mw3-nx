#pragma once
#include "banjo_pgo.h"
#include "profiler/banjo_pc_profiler.h"
#include "renut_engine/overlays/fps_overlay_dialog.h"
#include "renut_engine/overlays/renut_logging_overlay.h"
#include "renut_engine/renut_logging.h"
#include <rex/filesystem.h>
#include <rex/platform.h>
#include <rex/rex_app.h>
#include <rex/system/kernel_state.h>
#if !REX_PLATFORM_SWITCH
#include "renut_engine/overlays/mnk_controls_dialog.h"
#include "renut_engine/overlays/path_setup_wizard.h"
#endif
#include "renut_engine/Fps.h"
#include "renut_engine/Timer.h"
#include "renut_engine/hooks.h"
#include "renut_engine/mnk_controls.h"
// katamari-nx: N&B's title update is not part of this port (Beautiful Katamari
// has no title update in the user's files). The DLC installer is (2026-10-31,
// the user's 16 DLC packages): reNut upstream's, game-agnostic.
#include "game_menu.h" // blur-nx (2026-11-18): the game menu (A+B+X+Y+L+R, F8)
#include "me/me_native_system.h"
#include "mw3_startup_overlay.h"
#include "profiler/profiler.h"
#include "profiler/profiler_overlay.h"
#include "renut_engine/dlc_install.h"
#include "renut_engine/title_update.h"
// banjo-nx (2026-10-16): Renut's Direct3D-level renderer, the boot choice
// banjo_renderer = "renut" (app/src/renut_engine/gpu,
// tools/renut_gpu_import.py, docs/renut-renderer-port.md).
#if BANJO_RENUT_RENDERER
#include "renut_engine/gpu/banjo_renut_capture.h"
#include "renut_engine/gpu/banjo_renut_select.h"
#include "renut_engine/gpu/overlay/app_integration.h"
#endif
#include "cpu/banjo_enhancements.h"
#if defined(MW3_BUILTIN_CONFIG)
#include "mw3_builtin_config.h"
#endif
namespace blur::small_alloc {
void Enable(); // blur-nx (2026-11-17, #220; renut-ultimate port 151):
               // src/blur_small_alloc.cpp, after setup
}
#include "native/nfsmw_nativo_captura.h"
#if !REX_PLATFORM_SWITCH
#include "profiler/nfsmw_perfil_pc.h"
#endif
#include <rex/ui/window.h>
// #include <rex/discord_rpc.h>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <string>
#if REX_PLATFORM_SWITCH
#include <rex/input/switch/switch_input_driver.h>
extern "C" void RexSwitchPerfReapplyNamedPriorities(void);
extern "C" unsigned RexSwitchNamedPrioritiesApplied(void);
#endif
void Mw3SetGuestBase(uint8_t *base);
bool Mw3IsInGameplay(uint32_t player_index);

REXCVAR_DECLARE(bool,
                banjo_show_fps); // banjo-nx (2026-10-21): profiler/profiler.cpp

REXCVAR_DECLARE(bool, banjo_mesa_disk_cache_off);
REXCVAR_DECLARE(bool, masseffect_nvk_cache_per_stage);
REXCVAR_DECLARE(bool, banjo_gpu_boost);
#if BANJO_RENUT_RENDERER
REXCVAR_DECLARE(
    bool, banjo_renut_linked_stages); // renut_engine/gpu/banjo_renut_tuning.cpp
#endif
REXCVAR_DECLARE(bool, banjo_gpu_zcull_greater);
REXCVAR_DECLARE(std::string, profile);
REXCVAR_DECLARE(std::string, mw3_username);
#if REX_PLATFORM_SWITCH
extern "C" {
void RexSwitchApmRequestGpuMhz(int mhz); // sdk/src/ui/switch_apm.cpp
void RexSwitchApmApply(void);
}
#endif

extern "C" const char *
RexAppBuildStamp(void); // port 193 (TFU-nx's): src/build_stamp.cpp

class RenutApp : public rex::ReXApp {
public:
  RenutApp(rex::ui::WindowedAppContext &ctx, std::string_view name,
           rex::PPCImageInfo info)
      : rex::ReXApp(ctx, name, info), app_name_(name) {}

  static std::unique_ptr<rex::ui::WindowedApp>
  Create(rex::ui::WindowedAppContext &ctx) {
    // katamari-nx: banjo-nx's name, so its config is renut.toml (the built-in
    // config's build: OnConfigurePaths).
    return std::unique_ptr<RenutApp>(
        new RenutApp(ctx, "renut", PPCImageConfig));
  }

  std::string_view BuiltInConfig() const override {
#if defined(MW3_BUILTIN_CONFIG)
    return kMw3BuiltInConfig;
#else
    return {};
#endif
  }
  std::string_view DefaultConfigFile() const override {
#if defined(MW3_BUILTIN_CONFIG)
    return kMw3PlayerConfig;
#else
    return {};
#endif
  }

  // void OnPostSetup() override {
  //     rex::discord_rpc::Presence rpc;

  //     rpc.details_ = "";
  //     rpc.state_ = "";
  //     rpc.large_image_key_ = "e242d6b6-c34e-47a1-8c2a-5297fe33bce7";
  //     rpc.large_image_text_ = "renut";

  //     //rex::discord_rpc::Start(Application ID, Settings);
  //     rex::discord_rpc::Start("1520303728047951892", rpc);

  //     rex::cvar::LoadConfig("renut.toml");
  // }

  // blur-nx (2026-11-18): the game menu's fonts (the console's own shared font)
  // in the SDK drawer's atlas.
  void OnConfigureFonts(ImFontAtlas *atlas) override {
    blur::AddGameMenuFonts(atlas);
  }

  void OnCreateDialogs(rex::ui::ImGuiDrawer *drawer) override {
#if BANJO_RENUT_RENDERER
    // katamari-nx (2026-11-01): the app's dialogs draw with the ImGui inside
    // this executable, whose context only Renut's overlay drawer creates; under
    // the SDK's presenter (banjo_renderer = "emulated") they would draw into no
    // context at all. The emulated GPU is a reference image: no overlays.
    if (!banjo::renut_gpu::Active())
      return;
#endif
    // drawer->AddDialog(new FpsOverlayDialog(drawer));
    fps_dialog_ = std::make_unique<FpsOverlayDialog>(drawer);
    fps_dialog_->fpsManager = &fpsManager;
    fpsManager.showFPS = REXCVAR_GET(banjo_show_fps); // banjo-nx (2026-10-21)
    fpsManager.GetCreateCounter("Shown"); // port 196 (S4ep1-nx's): made here,
                                          // before the display thread ticks it
    drawer->AddDialog(fps_dialog_.get());
    drawer->AddDialog(new RenuLogOverlayDialog(drawer));
    // CPU/GPU profiler window ported from UnleashedRecomp (F5 /
    // banjo_show_profiler).
    profiler_dialog_ = std::make_unique<ProfilerOverlayDialog>(drawer);
    drawer->AddDialog(profiler_dialog_.get());
    // blur-nx (2026-11-18, the user's request): the game menu. Attached for
    // good (its constructor adds it), it asks for no ImGui frame while closed
    // (WantsFrame), so the drawer builds none for it then.
    blur::SetGameMenuRows(
        [](std::vector<blur::GameMenuDialog::Setting> &settings,
           int /*language_row*/, const std::string & /*file*/) {
          blur::GameMenuDialog::Setting player_name;
          player_name.label = "Player Name (Username)";
          player_name.key = "mw3_username";
          player_name.help = "Player gamertag shown in Multiplayer & Spec Ops "
                             "(press A or tap to edit; saves to COD_MW3.toml; "
                             "applies on next lobby/match or restart).";
          player_name.restart = false;
          player_name.always_in_file = true;
          player_name.value = -1;
          player_name.custom = "User";
          settings.push_back(std::move(player_name));

          blur::GameMenuDialog::Setting bot_warfare;
          bot_warfare.label = "MP Bot Warfare (Offline Bots)";
          bot_warfare.key = "mw3_bot_warfare";
          bot_warfare.help = "Enable Bot Warfare offline MP bots in "
                             "COD_MW3_MP.nro (System Link -> Create Match; "
                             "press D-Pad Down in-game for Bot menu; restart to apply).";
          bot_warfare.restart = true;
          bot_warfare.choices = {{"On", "true", "true"},
                                 {"Off", "false", "false"}};
          bot_warfare.default_choice = 0;
          settings.push_back(std::move(bot_warfare));

          blur::GameMenuDialog::Setting bot_count;
          bot_count.label = "MP Bot Count (Auto-Fill)";
          bot_count.key = "mw3_bot_count";
          bot_count.help = "Auto-fill bots in System Link matches (updates live in-match). "
                           "Press D-Pad Down in-game for full Bot Warfare menu.";
          bot_count.restart = false;
          bot_count.choices = {{"Off (Manual Menu)", "0", "0"},
                               {"5 Bots (3v3)", "5", "5"},
                               {"7 Bots (4v4)", "7", "7"},
                               {"11 Bots (6v6)", "11", "11"},
                               {"17 Bots (9v9)", "17", "17"}};
          bot_count.default_choice = 3;
          settings.push_back(std::move(bot_count));

          blur::GameMenuDialog::Setting specops_bot;
          specops_bot.label = "Spec Ops Custom GSC Mods";
          specops_bot.key = "mw3_specops_ally_bot";
          specops_bot.help = "Load optional external .gscbin mods from "
                             "mods/specops_bots/ in COD_MW3.nro (no bundled Spec Ops "
                             "bots; use COD_MW3_MP.nro System Link for Bot Warfare).";
          specops_bot.restart = true;
          specops_bot.choices = {{"On", "true", "true"},
                                 {"Off", "false", "false"}};
          specops_bot.default_choice = 0;
          settings.push_back(std::move(specops_bot));
        });
    game_menu_ = std::make_unique<blur::GameMenuDialog>(
        drawer, config_path(), [this] { return runtime(); },
        [this] { return immediate_drawer(); });
    startup_dialog_ = std::make_unique<mw3::MW3StartupDialog>(
        drawer, [this] { return immediate_drawer(); });
    startup_dialog_->SetExitCallback([this]() {
      app_context().CallInUIThreadDeferred([this]() {
#if REX_PLATFORM_SWITCH
        if (window()) {
          window()->RequestClose();
          return;
        }
#endif
        app_context().QuitFromUIThread();
      });
    });
#if !REX_PLATFORM_SWITCH
    path_wizard_ = new PathSetupWizard(drawer);
    drawer->AddDialog(path_wizard_);

    // Keyboard & mouse: the window exists by the time dialogs are created,
    // so this is where the host-side listener gets attached.
    mnk_dialog_ = std::make_unique<MnkControlsDialog>(drawer);
    drawer->AddDialog(mnk_dialog_.get());
    renut::mnk::AttachWindow(window());
#endif
  }

  void OnLoadXexImage(std::string &xex_image) override {
#if defined(MW3_BUILD_MP)
    xex_image = "game:\\default_mp.xex";
#else
    (void)xex_image;
#endif
  }

  // Native renderer: with masseffect_renderer_native = true the graphics system
  // is the app's own (src/me, from masseffect-nx) and the emulated Xenos GPU
  // plugin is not loaded (ReXApp only loads it when config.graphics is empty).
  void OnPreSetup(rex::RuntimeConfig &config) override {
    if (REXCVAR_GET(profile) == "safe") {
      rex::cvar::SetFlagByName("banjo_cpu_enhancements", "false");
      rex::cvar::SetFlagByName("banjo_noncpu_enhancements", "false");
      rex::cvar::SetFlagByName("banjo_renut_smaa", "false");
      rex::cvar::SetFlagByName("banjo_renut_chain_reuse", "false");
      rex::cvar::SetFlagByName("mw3_bot_warfare", "false");
      rex::cvar::SetFlagByName("mw3_specops_ally_bot", "false");
      rex::cvar::SetFlagByName("mw3_gfx_depth_prepass", "Stock");
      rex::cvar::SetFlagByName("renut_lsfg_mode", "0");
      rex::cvar::SetFlagByName("log_level", "info");
      rex::cvar::SetFlagByName("log_file_writer", "true");
    }
    banjo::ApplyMasterSwitches();
#if REX_PLATFORM_SWITCH
    // Before the Vulkan device exists (the graphics system creates it after
    // this). Mesa's own disk cache (fossilize file on the SD card) duplicates
    // the renderer's pipeline cache file, and on the console its writer thread
    // held the cache lock during slow SD writes while the ring thread, in the
    // middle of a vkCreateGraphicsPipelines, waited on that lock for its lookup
    // (switch stall dumps). Same pipelines.
    if (banjo::EnhancementActive(banjo::EnhancementGroup::kNonCpu,
                                 REXCVAR_GET(banjo_mesa_disk_cache_off))) {
      setenv("MESA_SHADER_CACHE_DISABLE", "true", 1);
    }
    // banjo_gpu_zcull_greater: the driver reads NVK_ZCULL once, at its first
    // render pass.
    if (banjo::EnhancementActive(banjo::EnhancementGroup::kNonCpu,
                                 REXCVAR_GET(banjo_gpu_zcull_greater))) {
      setenv("NVK_ZCULL", "greater", 1);
    }
    // Per-stage shader cache keys in NVK (the patched driver reads it at
    // vkCreateDevice; an unpatched one ignores it): a vertex or pixel shader
    // already compiled for another pipeline is not compiled again. In this
    // driver the linked compile only drops vertex outputs the pixel shader does
    // not read, so the image is the same.
    bool per_stage_cache =
        banjo::EnhancementActive(banjo::EnhancementGroup::kNonCpu,
                                 REXCVAR_GET(masseffect_nvk_cache_per_stage));
#if BANJO_RENUT_RENDERER
    // banjo_renut_linked_stages (package 26): not with Renut's renderer.
    // Per-stage keys compile each stage without the other (disable_lto), which
    // banjo-nx's translator allows for by pruning the vertex outputs itself;
    // Renut's vertex shaders write every output (zeros for the unused ones),
    // and only the linked compile drops the ones the pixel shader does not
    // read.
    if (per_stage_cache && banjo::renut_gpu::Active() &&
        banjo::EnhancementActive(banjo::EnhancementGroup::kNonCpu,
                                 REXCVAR_GET(banjo_renut_linked_stages))) {
      per_stage_cache = false;
    }
#endif
    if (per_stage_cache) {
      setenv("NVK_SWITCH_STAGE_CACHE", "1", 1);
    }
    // banjo_gpu_boost (from sa2-nx): the official handheld GPU profile;
    // switch_apm.cpp logs what it did on stderr (rex_stderr.log) and requests
    // nothing when docked.
    if (banjo::EnhancementActive(banjo::EnhancementGroup::kNonCpu,
                                 REXCVAR_GET(banjo_gpu_boost))) {
      RexSwitchApmRequestGpuMhz(460);
      RexSwitchApmApply();
    }
#endif
#if BANJO_RENUT_RENDERER
    if (banjo::renut_gpu::Active()) {
      // No SDK graphics system and no GPU plugin: the renderer is the app's
      // (detached mode).
      renut::gpu::ConfigureRuntime(config);
      banjo::profiler::SetRendererInfo("Renut native (Direct3D level, plume)",
                                       "");
      return;
    }
#endif
    if (me::native::Enabled()) {
      config.graphics = me::native::CreateGraphicsSystem();
      banjo::profiler::SetRendererInfo("Native Vulkan (PM4 ring)", "");
    }
  }

#if BANJO_RENUT_RENDERER
  // Renut's renderer draws the SDK's ImGui through its own plume drawer, and
  // resizes its swapchain itself.
  std::unique_ptr<rex::ui::ImmediateDrawer> OnCreateImmediateDrawer() override {
    if (banjo::renut_gpu::Active())
      return renut::gpu::CreateOverlayDrawer();
    return rex::ReXApp::OnCreateImmediateDrawer();
  }
  void OnWindowPixelSizeChanged(uint32_t pixel_width,
                                uint32_t pixel_height) override {
    rex::ReXApp::OnWindowPixelSizeChanged(pixel_width, pixel_height);
    if (banjo::renut_gpu::Active())
      renut::gpu::OnWindowResized();
  }
  // The window exists here (the path wizard is drawn before the game starts):
  // Renut's renderer comes up first.
  void StartRenutRenderer() {
    if (banjo::renut_gpu::Active())
      renut::gpu::StartRenderer(app_context(),
                                [this] { return imgui_drawer(); });
  }
#else
  void StartRenutRenderer() {}
#endif

  void OnPostSetup() override {
    REXLOG_INFO(
        "[build] {}",
        RexAppBuildStamp()); // port 193 (TFU-nx's): ties this log to its build
    REXLOG_INFO("[profile] active: {}", REXCVAR_GET(profile));
    Mw3SetGuestBase(runtime() ? runtime()->virtual_membase() : nullptr);
#if REX_PLATFORM_SWITCH
    rex::input::nx::SetGameplayModeProbe(&Mw3IsInGameplay);
#endif
    if (auto *rt = runtime(); rt && rt->kernel_state() &&
                              rt->kernel_state()->user_profile()) {
      rt->kernel_state()->user_profile()->set_name(REXCVAR_GET(mw3_username));
      REXLOG_WARN("[profile] Player name: '{}'",
                  rt->kernel_state()->user_profile()->name());
    }
    // blur-nx (2026-11-17, #220; renut-ultimate port 151): the small-block
    // arena, blur_small_alloc_mb (32 MB by default, Blur's size; 0 in a game's
    // toml turns it off). Before the DLC install, as Blur has it.
    blur::small_alloc::Enable();
    // katamari-nx (2026-10-31): DLC packages in the "dlc" folder next to the
    // NRO / exe installed before the game starts (reNut upstream's installer,
    // renut_engine/dlc_install.cpp, as banjo-nx does).
    renut::dlc::InstallPackages(runtime());
    // One log line with every enhancement and whether it is active
    // (src/cpu/banjo_enhancements.h).
    banjo::LogEnhancements();
    // PC: function-level CPU profile (banjo_pc_profile_s = N seconds per
    // report; 0 = off; from futari-nx).
    banjo::pc_profiler::Start();
    // Switch: per-thread CPU accounting, the optional sampler and the stall
    // watchdog.
    banjo::profiler::Start();
#if REX_PLATFORM_SWITCH
    RexSwitchPerfReapplyNamedPriorities();
    REXLOG_INFO("[threads] named priorities/cores applied: {}",
                RexSwitchNamedPrioritiesApplied());
#endif
    // PNG captures of the game image for testing (nfsmw_captura_cada_s = N
    // seconds; 0 = off). Taken from the presenter, so no overlay or window can
    // cover them.
#if BANJO_RENUT_RENDERER
    // Renut's renderer has no SDK presenter: its own Present reads the frame
    // back (banjo_renut_capture.h).
    if (banjo::renut_gpu::Active()) {
      nfsmw::captura::Arrancar(
          nfsmw::captura::Capturador([](rex::ui::RawImage &image) {
            return renut::gpu::CaptureFrame(image);
          }));
    } else
#endif
      nfsmw::captura::Arrancar([this]() -> rex::ui::Presenter * {
        const auto *rt = runtime();
        const auto *graphics = rt ? rt->graphics_system() : nullptr;
        return graphics ? graphics->presenter() : nullptr;
      });
#if !REX_PLATFORM_SWITCH
    // Sampling CPU profiler for PC tests (nfsmw_perfil_pc_desde_s; off by
    // default).
    nfsmw::perfil_pc::Arrancar();
#endif
    // The PGO-instrumented build (BANJO_PGO=generate) saves its counts to pgo/
    // every 2 minutes (nothing otherwise).
    banjo::pgo::Start();
  }

  // The PGO-instrumented build saves its counts when the game loses focus (HOME
  // menu): it may be closed from there.
  void OnWindowFocusChanged(bool focused) override {
    if (!focused)
      banjo::pgo::DumpNow();
  }

  void OnShutdown() override {
#if REX_PLATFORM_SWITCH
    rex::input::nx::SetGameplayModeProbe(nullptr);
#endif
    Mw3SetGuestBase(nullptr);
    // Port 269 (2026-11-24, the Peggle 2 session's finding): the app's own
    // dialogs go first, while the SDK's ImGuiDrawer still exists.
    // ReXApp::OnDestroy frees the drawer right after OnShutdown, and these
    // members were destroyed only later, in the app's destructor: each
    // ImGuiDialog destructor calls the freed drawer's RemoveDialog, and Peggle
    // 1's normal quit (the game ending its title) faulted at 0x0 in
    // ImGui::IsAnyMouseDown (~GameMenuDialog -> ~ImGuiDialog ->
    // ImGuiDrawer::ClearInput). The game menu first, as Peggle's fix; the
    // overlays the same way. OnDestroy runs this on the UI thread, where the
    // overlay pump records them (app_integration.cpp); port 159's close path
    // runs it on a worker while the UI thread waits for it.
    if (startup_dialog_) {
      startup_dialog_->Stop();
      startup_dialog_.reset();
    }
    game_menu_.reset();
    profiler_dialog_.reset();
    fps_dialog_.reset();
#if !REX_PLATFORM_SWITCH
    mnk_dialog_.reset();
#endif
#if BANJO_RENUT_RENDERER
    if (banjo::renut_gpu::Active())
      renut::gpu::ShutdownRenderer();
#endif
    banjo::pc_profiler::Stop();
    nfsmw::captura::Parar();
#if !REX_PLATFORM_SWITCH
    nfsmw::perfil_pc::Parar();
#endif
    renut::mnk::DetachWindow();
    banjo::pgo::Stop();
  }

  // A game / game_root folder next to the executable is used when no path was
  // given. On the Switch that is sdmc:/switch/mw3-nx/game (the extracted disc).
  void OnConfigurePaths(rex::PathConfig &paths) override {
    auto sanitize_switch_path = [](std::filesystem::path p) {
#if REX_PLATFORM_SWITCH
      std::string s = rex::path_to_utf8(p);
      if (s.rfind("sdmc:/", 0) == 0) {
        std::filesystem::path rooted = rex::to_path(s.substr(5));
        std::error_code rec;
        if (std::filesystem::exists(rooted, rec)) {
          return rooted;
        }
      }
#endif
      return p;
    };

    const auto folder =
        sanitize_switch_path(rex::filesystem::GetExecutableFolder());
    std::error_code ec;
#if defined(MW3_BUILTIN_CONFIG)
    if (!folder.empty()) {
      paths.config_path = folder / "COD_MW3.toml";
    }
#endif
    if (!paths.game_data_root.empty()) {
      paths.game_data_root = sanitize_switch_path(paths.game_data_root);
    }
    if (paths.game_data_root.empty()) {
      const std::filesystem::path game_candidates[] = {
          folder.empty() ? std::filesystem::path() : (folder / "game"),
          folder.empty() ? std::filesystem::path() : (folder / "game_root"),
#if REX_PLATFORM_SWITCH
          std::filesystem::path("/switch/mw3-nx/game"),
          std::filesystem::path("/switch/mw3-nx/game_root"),
#endif
      };
      for (const auto &candidate : game_candidates) {
        if (candidate.empty()) {
          continue;
        }
        ec.clear();
        if (std::filesystem::is_directory(candidate, ec)) {
          paths.game_data_root = candidate;
          break;
        }
      }
    }
    if (!paths.user_data_root.empty()) {
      paths.user_data_root = sanitize_switch_path(paths.user_data_root);
    }
    if (!paths.update_data_root.empty()) {
      paths.update_data_root = sanitize_switch_path(paths.update_data_root);
    }
    banjo::title_update::ConfigurePaths(paths);
    if (paths.update_data_root.empty()) {
      const std::filesystem::path update_candidates[] = {
          folder.empty() ? std::filesystem::path() : (folder / "Update"),
          folder.empty() ? std::filesystem::path() : (folder / "update"),
          paths.game_data_root.empty() ? std::filesystem::path()
                                       : (paths.game_data_root / "Update"),
          paths.game_data_root.empty() ? std::filesystem::path()
                                       : (paths.game_data_root / "update"),
#if REX_PLATFORM_SWITCH
          std::filesystem::path("/switch/mw3-nx/Update"),
          std::filesystem::path("/switch/mw3-nx/update"),
#endif
      };
      auto has_xexp = [&ec](const std::filesystem::path &dir) {
        ec.clear();
#if defined(MW3_BUILD_MP)
        return std::filesystem::is_regular_file(dir / "default_mp.xexp", ec) ||
               std::filesystem::is_regular_file(dir / "DEFAULT_MP.XEXP", ec);
#else
        return std::filesystem::is_regular_file(dir / "default.xexp", ec) ||
               std::filesystem::is_regular_file(dir / "DEFAULT.XEXP", ec);
#endif
      };
      for (const auto &candidate : update_candidates) {
        if (!candidate.empty() &&
            std::filesystem::is_directory(candidate, ec) &&
            has_xexp(candidate)) {
          paths.update_data_root = candidate;
          break;
        }
        ec.clear();
      }
    }
    renut::dlc::SetUserDataRoot(
        paths.user_data_root); // the folder the DLC installer checks for
                               // installed ones
  }

#if !REX_PLATFORM_SWITCH
  std::optional<rex::PathConfig>
  OnFinalizePaths(const rex::PathConfig &defaults,
                  std::function<void(rex::PathConfig)> resume) override {
    StartRenutRenderer();
    // renut-ultimate (port 69, 2026-11-10, blur-nx): with no saved paths, a
    // game folder given on the command line or in the toml (or the game_root
    // next to the executable) that holds default.xex is used as given, with no
    // wizard. Before, a new port's first PC run waited for a click on the path
    // dialog, which looked like a hang right after the swapchain was made.
    // Saved paths still come first, as the wizard takes them (a player's own
    // folders).
    std::error_code given_ec;
#if defined(MW3_BUILD_MP)
    const auto main_xex = defaults.game_data_root / "default_mp.xex";
#else
    const auto main_xex = defaults.game_data_root / "default.xex";
#endif
    const bool given = !defaults.game_data_root.empty() &&
                       std::filesystem::is_regular_file(main_xex, given_ec) &&
                       !PathConfigStore::TryLoad(app_name_);
    if (!path_wizard_ || given) {
      // katamari-nx (2026-11-01): banjo_renderer = "emulated" creates no app
      // dialogs (OnCreateDialogs), so no wizard: the paths as given (the
      // command line / the toml).
      renut::dlc::SetUserDataRoot(defaults.user_data_root);
      return rex::ReXApp::OnFinalizePaths(defaults, std::move(resume));
    }
    path_wizard_->Init(app_name_, defaults, [resume](rex::PathConfig resolved) {
      renut::dlc::SetUserDataRoot(resolved.user_data_root);
      resume(resolved);
    });
    return std::nullopt;
  }
#else
  std::optional<rex::PathConfig>
  OnFinalizePaths(const rex::PathConfig &defaults,
                  std::function<void(rex::PathConfig)> resume) override {
    StartRenutRenderer();
    if (startup_dialog_) {
      startup_dialog_->Begin(
          defaults,
          [this, resume](rex::PathConfig resolved) {
            renut::dlc::SetUserDataRoot(resolved.user_data_root);
            app_context().CallInUIThreadDeferred(
                [resume, resolved = std::move(resolved)]() mutable {
                  resume(std::move(resolved));
                });
          },
          [this]() {
            app_context().CallInUIThreadDeferred(
                [this]() { app_context().QuitFromUIThread(); });
          });
      return std::nullopt;
    }
    return rex::ReXApp::OnFinalizePaths(defaults, std::move(resume));
  }
#endif

private:
  std::string app_name_;
#if !REX_PLATFORM_SWITCH
  PathSetupWizard *path_wizard_ = nullptr;
  std::unique_ptr<MnkControlsDialog> mnk_dialog_;
#endif
  std::unique_ptr<FpsOverlayDialog> fps_dialog_;
  std::unique_ptr<ProfilerOverlayDialog> profiler_dialog_;
  std::unique_ptr<blur::GameMenuDialog> game_menu_; // blur-nx (2026-11-18)
  std::unique_ptr<mw3::MW3StartupDialog> startup_dialog_;
};
