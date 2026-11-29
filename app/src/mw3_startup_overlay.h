#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <rex/rex_app.h>
#include <rex/ui/imgui_dialog.h>

struct ImGuiIO;

namespace rex::ui {
class ImmediateDrawer;
class ImmediateTexture;
}  // namespace rex::ui

namespace mw3 {

void RequestModeSwitchNotice();

class MW3StartupDialog final : public rex::ui::ImGuiDialog {
 public:
  MW3StartupDialog(rex::ui::ImGuiDrawer* drawer,
                   std::function<rex::ui::ImmediateDrawer*()> immediate_drawer);
  ~MW3StartupDialog() override;

  void Begin(const rex::PathConfig& defaults,
             std::function<void(rex::PathConfig)> on_done,
             std::function<void()> on_cancel = nullptr,
             bool skip_intro = false);
  void SetExitCallback(std::function<void()> on_exit) { on_exit_ = std::move(on_exit); }
  void ShowModeSwitchNotice();
  void Stop();

  bool WantsFrame() const override {
    return stage_ == Stage::kInstalling || stage_ == Stage::kMissingUpdate ||
           stage_ == Stage::kIntro || mode_switch_open_.load(std::memory_order_acquire);
  }

 protected:
  void OnDraw(ImGuiIO& io) override;

 private:
  enum class Stage {
    kIdle,
    kInstalling,
    kMissingUpdate,
    kIntro,
    kDone,
  };

  struct QueuedPackage {
    std::filesystem::path src_path;
    std::string filename;
    std::string display_name;
    std::u16string display_name_u16;
    bool is_title_update = false;
    uint32_t title_id = 0;
    uint32_t content_type = 0;
    uint64_t payload_bytes = 0;
  };

  void ScanQueuedPackages();
  void InstallWorker();
  void EnterIntroStage();
  void ResolveUpdateRootOptional();
  bool HasValidTitleUpdate() const;
  void EnsureInstallerTexture();
  void FinishAndResume();

  void DrawInstalling(ImGuiIO& io);
  void DrawMissingUpdate(ImGuiIO& io);
  void DrawIntro(ImGuiIO& io);
  void DrawModeSwitch(ImGuiIO& io);

  std::function<rex::ui::ImmediateDrawer*()> immediate_drawer_;
  rex::PathConfig paths_{};
  std::function<void(rex::PathConfig)> on_done_;
  std::function<void()> on_cancel_;
  std::function<void()> on_exit_;
  bool skip_intro_ = false;
  std::atomic<bool> mode_switch_open_{false};
  bool mode_switch_timer_started_ = false;
  std::chrono::steady_clock::time_point mode_switch_opened_at_{};

  Stage stage_ = Stage::kIdle;

  // Stage 1: Two-pass STFS Title Update (TU24) & DLC installer
  std::vector<QueuedPackage> queue_;
  std::vector<std::filesystem::path> scanned_dirs_;
  std::thread installer_thread_;
  std::atomic<bool> stop_requested_{false};
  std::atomic<bool> install_finished_{false};
  std::atomic<uint64_t> bytes_done_{0};
  std::atomic<uint64_t> bytes_total_{1};
  std::atomic<int> pkg_index_{0};
  std::atomic<int> pkg_count_{0};
  std::mutex status_mtx_;
  std::string status_title_ = "Preparing Update & DLC Installer...";
  std::string status_detail_ = "Scanning Update and dlc folders...";
  std::unique_ptr<rex::ui::ImmediateTexture> installing_tex_;
  bool installing_tex_tried_ = false;

  // Stage 2: Embedded 3-second startup splash (startup.png)
  std::unique_ptr<rex::ui::ImmediateTexture> intro_tex_;
  bool intro_tex_tried_ = false;
  uint32_t intro_w_ = 1280;
  uint32_t intro_h_ = 720;
  std::chrono::steady_clock::time_point intro_start_time_{};
  bool intro_timer_started_ = false;
};

}  // namespace mw3
