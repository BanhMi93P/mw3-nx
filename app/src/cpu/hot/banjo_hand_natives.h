// mw3-nx: hand-written native versions of hot guest functions (populating app/src/cpu/hot/hand.txt later).
#pragma once

#include <cstdint>
#include <rex/ppc/context.h>
#include "cpu/banjo_hot_common.h"

namespace banjo::hand {

enum : uint32_t {
  kMemcpy = 0,
  kMemset = 1,
  kConstants = 2,
  kFlush = 3,
  kAudioFilter = 4,
  kXAudioMix = 5,
  kNatives = 6
};

extern uint8_t g_state[kNatives];
uint8_t Init(uint32_t which);

[[gnu::always_inline]] inline bool On(uint32_t which) {
  const uint8_t state = g_state[which];
  if (state == 2) [[likely]] return true;
  return state == 0 && Init(which) == 2;
}

template <typename Store, typename Size>
inline void RecordSize(uint32_t which, Size n);

}  // namespace banjo::hand
