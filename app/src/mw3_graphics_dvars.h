#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct PPCContext;

namespace mw3::gfx {

struct DvarOption {
  std::string label;
  std::string value;
};

struct DvarSpec {
  const char *cvar_key;
  const char *menu_label;
  const char *dvar_name;
  const char *help;
  uint8_t expected_type;  // 0 = bool, 1 = float, 5 = int/enum
  std::vector<DvarOption> options;
};

const std::vector<DvarSpec> &AllDvarSpecs();
void NotifyChanged();
bool AnyOverrideConfigured();
void ApplyPending(PPCContext &ctx, uint8_t *base);

}  // namespace mw3::gfx
