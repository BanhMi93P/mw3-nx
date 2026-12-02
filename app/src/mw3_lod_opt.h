#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

namespace mw3::lod {

struct PresetEntry {
  const char *cvar_key;
  const char *value;
};

void RefreshFromCvars() noexcept;
bool SkipDepthPrepassOn() noexcept;

int32_t ChooseModelLod(const uint8_t *base, uint32_t model_va, float ramp_dist,
                       float plain_dist, uint32_t caller_lr) noexcept;

const std::vector<PresetEntry> &EntriesForPreset(std::string_view preset_name);
bool IsPresetManagedKey(std::string_view key) noexcept;

}  // namespace mw3::lod
