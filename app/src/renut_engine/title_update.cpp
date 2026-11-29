// banjo::title_update::ConfigurePaths for MW3 (auto-discovers update_data_root holding default.xexp).
#include "renut_engine/title_update.h"

#include <system_error>

#include <rex/filesystem.h>
#include <rex/logging.h>

namespace banjo::title_update {

namespace fs = std::filesystem;

void ConfigurePaths(rex::PathConfig &paths) {
  std::error_code ec;
  if (paths.update_data_root.empty()) {
    const fs::path exe = rex::filesystem::GetExecutableFolder();
    const fs::path game_parent = paths.game_data_root.empty() ? fs::path() : paths.game_data_root.parent_path();
    const fs::path candidates[] = {
        exe / "update",
        exe / "dlc-update" / "update",
        game_parent.empty() ? fs::path() : game_parent / "update",
        game_parent.empty() ? fs::path() : game_parent / "dlc-update" / "update",
        paths.game_data_root.empty() ? fs::path() : paths.game_data_root / "update",
    };
    for (const fs::path &c : candidates) {
      if (!c.empty() && fs::exists(c / "default.xexp", ec)) {
        paths.update_data_root = c;
        break;
      }
    }
  }
  if (paths.update_data_root.empty()) {
    REXLOG_WARN("[title update] no update folder (update_data_root holding default.xexp); running base XEX or unpatched assets");
  } else {
    REXLOG_INFO("[title update] update data: {}", rex::path_to_utf8(paths.update_data_root));
  }
}

}  // namespace banjo::title_update
