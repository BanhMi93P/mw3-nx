// Copyright 2026 StevensND / nfsmw-nx contributors, PalindromicBreadLoaf, Bánh Mì
// SPDX-License-Identifier: GPL-3.0-or-later
//
// LSFG (Lossless Scaling Frame Generation) runtime for MW3 / reNut on deko3d.
// - No fallback when Lossless.dll is missing: stays OFF and surfaces a red error in the game menu.
// - Compiles shaders on plume's existing 8 MB compileWorker thread (via lsfg_prepare_renut.cpp).
// - Presents generated + real frames asynchronously via a 4-slice PresentWorker using dkCmdBufBlitImage
//   (RGBA8_Unorm -> BGRA8_Unorm swizzle + linear scaling in one 2D-engine blit).
#include "renut_engine/gpu/backend/lsfg_present.h"

#if defined(RENUT_LSFG)

#include "renut_engine/gpu/backend/lsfg_order.h"
#include "renut_engine/gpu/backend/video.h"
#include "renut_engine/gpu/backend/video_internal.h"

#include <deko3d.h>
#include <lsfg/backend/binding.hpp>
#include <lsfg/backend/cache_load.hpp>
#include <lsfg/backend/layout.hpp>
#include <lsfg/backend/schedule.hpp>
#include <lsfg/common/cache_format.hpp>
#include <lsfg/common/cache_store.hpp>
#include <lsfg/common/dksh.hpp>
#include <lsfg/common/error.hpp>
#include <lsfg/common/image_graph.hpp>
#include <lsfg/common/prepare.hpp>
#include <plume_deko3d.h>
#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/logging.h>
#include <switch.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <vector>

REXCVAR_DEFINE_INT32(renut_lsfg_mode, 0, "Banjo/Enhancements",
                     "LSFG Frame Generation mode: 0=Off, 1=30->60, 2=25->50, 3=20->40");
REXCVAR_DEFINE_BOOL(renut_lsfg_performance, true, "Banjo/Enhancements",
                    "LSFG shader variant: true=Performance (faster), false=Quality");
REXCVAR_DEFINE_INT32(renut_lsfg_flow, 3, "Banjo/Enhancements",
                     "LSFG optical flow scale: 1=Full (1/1), 2=Half (1/2), 3=Quarter (1/4)");
REXCVAR_DEFINE_INT32(renut_lsfg_height_handheld, 540, "Banjo/Enhancements",
                     "LSFG processing height in handheld mode (360-720)");
REXCVAR_DEFINE_INT32(renut_lsfg_height_docked, 720, "Banjo/Enhancements",
                     "LSFG processing height in docked mode (360-1080)");

int Mw3VsyncTargetFps();

namespace renut::gpu::lsfg_present {
namespace {

namespace backend = ::lsfg::backend;
namespace graph = ::lsfg::graph;
namespace order = ::renut::gpu::lsfg_order;

constexpr uint32_t kDescSize = sizeof(DkImageDescriptor);
constexpr uint32_t kSlots = 2;
constexpr uint32_t kCmdMemBytes = 256u * 1024u;
constexpr uint32_t kPresCmdBytes = 64u * 1024u;
constexpr uint64_t kMemoryBudget = 128ull * 1024ull * 1024ull;
constexpr uint32_t kMaxScratch = 128u * 1024u;
constexpr size_t kPrepareStack = 1u * 1024u * 1024u;
constexpr size_t kPresentStack = 64u * 1024u;

static_assert(sizeof(DkImageDescriptor) == sizeof(DkSamplerDescriptor));
static_assert(backend::uniform_buffer_stride % DK_UNIFORM_BUF_ALIGNMENT == 0);
static_assert(backend::max_texture_slots <= DK_NUM_TEXTURE_BINDINGS);
static_assert(backend::max_storage_slots <= DK_NUM_IMAGE_BINDINGS);

uint64_t NowNs() { return armTicksToNs(armGetSystemTick()); }

bool FileExists(const std::string& path) {
  struct stat st{};
  return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

bool ReadFileBytes(const std::string& path, std::vector<uint8_t>& out) {
  out.clear();
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return false;
  std::fseek(f, 0, SEEK_END);
  const long sz = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  if (sz <= 0) {
    std::fclose(f);
    return false;
  }
  out.resize(static_cast<size_t>(sz));
  const size_t got = std::fread(out.data(), 1, out.size(), f);
  std::fclose(f);
  return got == out.size();
}

DkImageFormat FormatOf(graph::Format format) {
  switch (format) {
  case graph::Format::rgba8: return DkImageFormat_RGBA8_Unorm;
  case graph::Format::r8: return DkImageFormat_R8_Unorm;
  case graph::Format::rgba16f: return DkImageFormat_RGBA16_Float;
  }
  return DkImageFormat_None;
}

void DescribeSampler(uint32_t index, DkSampler* sampler) {
  dkSamplerDefaults(sampler);
  sampler->minFilter = DkFilter_Linear;
  sampler->magFilter = DkFilter_Linear;
  sampler->mipFilter = DkMipFilter_Linear;
  const bool edge = (index == uint32_t(graph::Sampler::edge) ||
                     index == backend::introduced_sampler);
  for (DkWrapMode& mode : sampler->wrapMode)
    mode = edge ? DkWrapMode_ClampToEdge : DkWrapMode_ClampToBorder;
  if (index == uint32_t(graph::Sampler::border_white))
    for (auto& ch : sampler->borderColor) ch.value_f = 1.0f;
}

int ModeToHoldFps(int mode) {
  switch (mode) {
  case 1: return 30;
  case 2: return 25;
  case 3: return 20;
  default: return 0;
  }
}

uint32_t FlowDivFromCvar(int flow) {
  return (flow >= 3) ? 4u : (flow >= 2 ? 2u : 1u);
}

uint32_t BaseSwapInterval() {
  return (Mw3VsyncTargetFps() == 30) ? 2u : 1u;
}

void ComputeWorkExtent(uint32_t sc_w, uint32_t sc_h, uint32_t& out_w, uint32_t& out_h) {
  const bool docked = (appletGetOperationMode() == AppletOperationMode_Console);
  const int target_h = docked ? REXCVAR_GET(renut_lsfg_height_docked)
                              : REXCVAR_GET(renut_lsfg_height_handheld);
  uint32_t h = static_cast<uint32_t>(std::clamp(target_h, 360, static_cast<int>(sc_h)));
  uint32_t w = (h * sc_w) / std::max<uint32_t>(sc_h, 1u);
  w = std::clamp<uint32_t>((w + 1u) & ~1u, 320u, sc_w & ~1u);
  h = std::clamp<uint32_t>((h + 1u) & ~1u, 240u, sc_h & ~1u);
  out_w = w;
  out_h = h;
}

struct MemBlock {
  DkMemBlock block = nullptr;
  void* cpu_ptr = nullptr;
  DkGpuAddr gpu_addr = 0;

  MemBlock() = default;
  ~MemBlock() {
    if (block) dkMemBlockDestroy(block);
  }
  MemBlock(const MemBlock&) = delete;
  MemBlock& operator=(const MemBlock&) = delete;

  bool init(DkDevice dev, uint32_t size, uint32_t flags) {
    const uint32_t aligned = (size + DK_MEMBLOCK_ALIGNMENT - 1u) & ~(DK_MEMBLOCK_ALIGNMENT - 1u);
    DkMemBlockMaker m;
    dkMemBlockMakerDefaults(&m, dev, aligned);
    m.flags = flags;
    block = dkMemBlockCreate(&m);
    if (!block) return false;
    if (flags & (DkMemBlockFlags_CpuUncached | DkMemBlockFlags_CpuCached))
      cpu_ptr = dkMemBlockGetCpuAddr(block);
    gpu_addr = dkMemBlockGetGpuAddr(block);
    return true;
  }
};

struct OwnImage {
  MemBlock mem;
  DkImageLayout layout{};
  DkImage image{};
  DkImageView view{};

  bool init(DkDevice dev, uint32_t w, uint32_t h, uint32_t flags) {
    DkImageLayoutMaker lm;
    dkImageLayoutMakerDefaults(&lm, dev);
    lm.type = DkImageType_2D;
    lm.flags = flags;
    lm.format = DkImageFormat_RGBA8_Unorm;
    lm.dimensions[0] = w;
    lm.dimensions[1] = h;
    lm.dimensions[2] = 1;
    dkImageLayoutInitialize(&layout, &lm);
    if (!mem.init(dev, static_cast<uint32_t>(dkImageLayoutGetSize(&layout)),
                  DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image | DkMemBlockFlags_ZeroFillInit))
      return false;
    dkImageInitialize(&image, &layout, mem.block, 0);
    dkImageViewDefaults(&view, &image);
    return true;
  }
};

class Generator {
 public:
  bool init(plume::Deko3DDevice* dk_dev, const std::string& cache_dir,
            uint32_t width, uint32_t height, bool performance, uint32_t flow_div) {
    DkDevice dev = dk_dev->dk;
    w_ = width;
    h_ = height;
    performance_ = performance;
    flow_div_ = flow_div;
    cache_dir_ = cache_dir;

    config_.performance = performance;
    config_.generated_frames = 1;
    config_.flow_numerator = 1;
    config_.flow_denominator = flow_div;

    if (const auto rc = ::lsfg::cache::read(cache_dir, cache_); !::lsfg::succeeded(rc)) {
      REXLOG_ERROR("[lsfg] cache read failed ({}): {}", ::lsfg::error_name(rc), cache_dir);
      return false;
    }
    if (const auto rc = graph::build(config_, cache_.graph); !::lsfg::succeeded(rc)) {
      REXLOG_ERROR("[lsfg] graph build failed ({})", ::lsfg::error_name(rc));
      return false;
    }
    ::lsfg::cache::describe(cache_.header, cache_.graph);
    {
      std::vector<::lsfg::cache::PassEntry> passes;
      std::vector<::lsfg::cache::SlotEntry> slots;
      for (const auto& pass : cache_.passes) {
        auto e = pass.entry;
        e.slot_first = static_cast<uint32_t>(slots.size());
        passes.push_back(e);
        slots.insert(slots.end(), pass.slots.begin(), pass.slots.end());
      }
      if (const auto rc = ::lsfg::cache::validate(cache_.header, passes, slots, cache_.graph);
          !::lsfg::succeeded(rc)) {
        REXLOG_ERROR("[lsfg] cache validate failed ({})", ::lsfg::error_name(rc));
        return false;
      }
    }
    if (const auto rc = backend::schedule(cache_.graph, schedule_);
        !::lsfg::succeeded(rc) || schedule_.cycle == 0 ||
        (schedule_.cycle % graph::history_image_count) != 0) {
      REXLOG_ERROR("[lsfg] schedule failed (cycle={})", schedule_.cycle);
      return false;
    }

    // Load DKSH compute modules into one code MemBlock.
    {
      std::vector<uint32_t> offsets;
      backend::Arena arena;
      max_scratch_ = 0;
      for (const auto& pass : cache_.passes) {
        ::lsfg::dksh::FileHeader hdr{};
        std::memcpy(&hdr, pass.dksh.data(), sizeof(hdr));
        ::lsfg::dksh::ComputeProgram prog{};
        if (!::lsfg::succeeded(::lsfg::dksh::validate(pass.dksh, prog))) {
          REXLOG_ERROR("[lsfg] dksh validate failed");
          return false;
        }
        max_scratch_ = std::max(max_scratch_, prog.per_warp_scratch_bytes);
        offsets.push_back(arena.place(hdr.code_size, DK_SHADER_CODE_ALIGNMENT));
      }
      (void)arena.place(DK_SHADER_CODE_UNUSABLE_SIZE, 1);
      if (max_scratch_ > kMaxScratch) {
        REXLOG_ERROR("[lsfg] shader scratch {} > queue max {}", max_scratch_, kMaxScratch);
        return false;
      }
      if (arena.overflowed() ||
          !code_.init(dev, static_cast<uint32_t>(arena.block_size()),
                      DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code)) {
        REXLOG_ERROR("[lsfg] code MemBlock alloc failed");
        return false;
      }
      auto* bytes = static_cast<uint8_t*>(code_.cpu_ptr);
      shaders_.assign(cache_.passes.size(), DkShader{});
      for (size_t i = 0; i < cache_.passes.size(); ++i) {
        const auto& pass = cache_.passes[i];
        ::lsfg::dksh::FileHeader hdr{};
        std::memcpy(&hdr, pass.dksh.data(), sizeof(hdr));
        std::memcpy(bytes + offsets[i], pass.dksh.data() + hdr.control_size, hdr.code_size);
        DkShaderMaker maker;
        dkShaderMakerDefaults(&maker, code_.block, offsets[i]);
        maker.control = pass.dksh.data();
        dkShaderInitialize(&shaders_[i], &maker);
        if (!dkShaderIsValid(&shaders_[i])) {
          REXLOG_ERROR("[lsfg] dkShaderInitialize failed at pass {}", i);
          return false;
        }
      }
    }

    const backend::Request req{
        .config = config_,
        .precision = ::lsfg::cache::Precision::high,
        .output = {w_, h_},
        .memory_budget_bytes = kMemoryBudget,
    };
    backend::Rejection why{};
    if (!backend::accept(cache_, req, plan_, why)) {
      REXLOG_ERROR("[lsfg] accept failed at {}x{}: {}", w_, h_, why.reason);
      return false;
    }
    if (!::lsfg::succeeded(backend::describe(cache_.graph, layout_))) return false;
    for (uint32_t d = 0; d < cache_.graph.dispatches.size(); ++d) {
      for (uint32_t p = 0; p < cache_.graph.dispatches[d].variant_count; ++p) {
        backend::DispatchBinding b;
        if (!::lsfg::succeeded(backend::bind(cache_, plan_, layout_, d, p, b))) {
          REXLOG_ERROR("[lsfg] bind check failed at dispatch {} phase {}", d, p);
          return false;
        }
      }
    }

    for (uint32_t i = 0; i < kSlots; ++i) {
      if (!history_[i].init(dev, w_, h_,
                            DkImageFlags_UsageRender | DkImageFlags_UsageLoadStore | DkImageFlags_Usage2DEngine) ||
          !disp_gen_[i].init(dev, w_, h_,
                             DkImageFlags_UsageLoadStore | DkImageFlags_Usage2DEngine)) {
        REXLOG_ERROR("[lsfg] failed to allocate history/output image {}", i);
        return false;
      }
      auto wrap = std::make_unique<plume::Deko3DTexture>(dk_dev);
      wrap->ownsMemory = false;
      wrap->valid = true;
      wrap->desc = plume::RenderTextureDesc::ColorTarget(w_, h_, plume::RenderFormat::R8G8B8A8_UNORM);
      wrap->format = DkImageFormat_RGBA8_Unorm;
      wrap->type = DkImageType_2D;
      wrap->layout = history_[i].layout;
      wrap->image = history_[i].image;
      const plume::RenderTexture* att = wrap.get();
      plume::RenderFramebufferDesc fb_desc(&att, 1);
      auto fb = dk_dev->createFramebuffer(fb_desc);
      if (!fb) {
        REXLOG_ERROR("[lsfg] failed to create history framebuffer {}", i);
        return false;
      }
      history_tex_[i] = std::move(wrap);
      history_fb_[i] = std::move(fb);
    }

    const size_t count = plan_.images.size();
    std::vector<DkImageLayout> layouts(count);
    std::vector<uint32_t> offsets(count, 0);
    std::vector<bool> owned(count, false);
    images_.assign(count, DkImage{});
    chain_.assign(count, nullptr);
    backend::Arena arena;
    uint32_t gen_idx = 0;
    for (uint32_t i = 0; i < count; ++i) {
      const auto& im = plan_.images[i];
      if (im.role == graph::ImageRole::history) {
        if (i >= graph::history_image_count) return false;
        chain_[i] = &history_[i].image;
        continue;
      }
      if (im.role == graph::ImageRole::generated) {
        if (gen_idx != 0) return false;
        chain_[i] = &disp_gen_[0].image;
        ++gen_idx;
        continue;
      }
      DkImageLayoutMaker m;
      dkImageLayoutMakerDefaults(&m, dev);
      m.flags = DkImageFlags_UsageLoadStore | (im.extent.height <= 8 ? DkImageFlags_CustomTileSize : 0u);
      m.tileSize = DkTileSize_OneGob;
      m.format = FormatOf(im.format);
      m.dimensions[0] = im.extent.width;
      m.dimensions[1] = im.extent.height;
      dkImageLayoutInitialize(&layouts[i], &m);
      offsets[i] = arena.place(static_cast<uint32_t>(dkImageLayoutGetSize(&layouts[i])),
                               dkImageLayoutGetAlignment(&layouts[i]));
      owned[i] = true;
    }
    if (gen_idx != 1 || arena.overflowed() ||
        !image_mem_.init(dev, static_cast<uint32_t>(arena.block_size()),
                         DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image | DkMemBlockFlags_ZeroFillInit)) {
      REXLOG_ERROR("[lsfg] pyramid image pool alloc failed");
      return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
      if (owned[i]) {
        dkImageInitialize(&images_[i], &layouts[i], image_mem_.block, offsets[i]);
        chain_[i] = &images_[i];
      }
    }

    image_descs_ = layout_.image_descriptors;
    if (!image_set_.init(dev, (image_descs_ + kSlots) * kDescSize,
                         DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached) ||
        !sampler_set_.init(dev, backend::sampler_descriptor_count * kDescSize,
                           DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)) {
      return false;
    }
    auto* table = static_cast<uint8_t*>(image_set_.cpu_ptr);
    std::memset(table, 0, size_t(image_descs_ + kSlots) * kDescSize);
    for (uint32_t i = 0; i < layout_.images.size(); ++i) {
      const auto& e = layout_.images[i];
      if (!chain_[i]) continue;
      DkImageView v;
      dkImageViewDefaults(&v, chain_[i]);
      if (e.sampled != backend::no_descriptor)
        dkImageDescriptorInitialize(
            reinterpret_cast<DkImageDescriptor*>(table + e.sampled * kDescSize), &v, false, false);
      if (e.storage != backend::no_descriptor)
        dkImageDescriptorInitialize(
            reinterpret_cast<DkImageDescriptor*>(table + e.storage * kDescSize), &v, true, false);
    }
    for (uint32_t k = 0; k < kSlots; ++k) {
      dkImageDescriptorInitialize(
          reinterpret_cast<DkImageDescriptor*>(table + (image_descs_ + k) * kDescSize),
          &disp_gen_[k].view, true, false);
    }
    auto* samps = static_cast<uint8_t*>(sampler_set_.cpu_ptr);
    for (uint32_t i = 0; i < backend::sampler_descriptor_count; ++i) {
      DkSampler s;
      DescribeSampler(i, &s);
      dkSamplerDescriptorInitialize(
          reinterpret_cast<DkSamplerDescriptor*>(samps + i * kDescSize), &s);
    }

    if (plan_.uniform_buffers) {
      if (!uniforms_.init(dev, plan_.uniform_buffers * backend::uniform_buffer_stride,
                          DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached))
        return false;
      auto* u = static_cast<uint8_t*>(uniforms_.cpu_ptr);
      for (uint32_t i = 0; i < plan_.uniform_buffers; ++i) {
        const graph::ConstantBuffer cb = graph::constant_buffer(i, config_);
        std::memcpy(u + i * backend::uniform_buffer_stride, &cb, sizeof(cb));
      }
    }

    if (!cmd_mem_.init(dev, kSlots * kCmdMemBytes,
                       DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached))
      return false;
    DkCmdBufMaker cm;
    dkCmdBufMakerDefaults(&cm, dev);
    cmd_ = dkCmdBufCreate(&cm);
    if (!cmd_) return false;

    hazards_.assign(cache_.graph.images.size(), 0);
    hazard_images_.reserve(cache_.graph.images.size());
    uint32_t waits_plain = 0, waits_waves = 0;
    waves_.assign(schedule_.cycle, {});
    for (uint32_t p = 0; p < schedule_.cycle; ++p) {
      std::vector<order::Step> plain;
      if (!order::Waves(cache_.graph, p, waves_[p]) ||
          !order::SameResult(cache_.graph, p, waves_[p]) ||
          !order::GraphOrder(cache_.graph, p, plain) ||
          order::Waits(waves_[p]) > order::Waits(plain)) {
        waves_.clear();
        break;
      }
      waits_plain = std::max(waits_plain, order::Waits(plain));
      waits_waves = std::max(waits_waves, order::Waits(waves_[p]));
    }

    REXLOG_INFO("[lsfg] ready {}x{} {} flow 1/{} x2: {} passes, {} dispatches, cycle {}, warmup {}, {:.1f} MiB own, scratch {}, waits {}->{}",
                w_, h_, performance ? "performance" : "quality", flow_div,
                cache_.passes.size(), cache_.graph.dispatches.size(), schedule_.cycle,
                schedule_.warmup_frames, double(arena.used()) / 1048576.0, max_scratch_,
                waits_plain, waves_.empty() ? waits_plain : waits_waves);
    return true;
  }

  ~Generator() {
    if (cmd_) dkCmdBufDestroy(cmd_);
  }

  uint32_t width() const { return w_; }
  uint32_t height() const { return h_; }
  bool performance() const { return performance_; }
  uint32_t flow_div() const { return flow_div_; }
  const std::string& cache_dir() const { return cache_dir_; }

  uint32_t input_index() const { return phase_ % graph::history_image_count; }
  const OwnImage& history(uint32_t k) const { return history_[k % kSlots]; }
  const OwnImage& generated(uint32_t k) const { return disp_gen_[k % kSlots]; }
  plume::RenderTexture* history_tex(uint32_t k) const { return history_tex_[k % kSlots].get(); }
  plume::RenderFramebuffer* history_fb(uint32_t k) const { return history_fb_[k % kSlots].get(); }
  void reset() { frames_since_reset_ = 0; }
  bool ready() const { return frames_since_reset_ > schedule_.warmup_frames; }

  bool record_and_submit(DkQueue queue, uint32_t slot, DkFence* ready_fence) {
    dkCmdBufClear(cmd_);
    dkCmdBufAddMemory(cmd_, cmd_mem_.block, slot * kCmdMemBytes, kCmdMemBytes);
    dkCmdBufBindImageDescriptorSet(cmd_, image_set_.gpu_addr, image_descs_ + kSlots);
    dkCmdBufBindSamplerDescriptorSet(cmd_, sampler_set_.gpu_addr, backend::sampler_descriptor_count);
    dkCmdBufBarrier(cmd_, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);

    for (const uint32_t img : hazard_images_) hazards_[img] = 0;
    hazard_images_.clear();

    const int direct = static_cast<int>(slot);
    if (!waves_.empty() && phase_ < waves_.size() &&
        waves_[phase_].size() == cache_.graph.dispatches.size()) {
      for (const order::Step& step : waves_[phase_]) {
        if (step.wait)
          dkCmdBufBarrier(cmd_, DkBarrier_Primitives,
                          step.invalidate ? uint32_t(DkInvalidateFlags_Image) : 0u);
        backend::DispatchBinding binding;
        if (!::lsfg::succeeded(backend::bind(cache_, plan_, layout_, step.dispatch, phase_, binding)))
          return false;
        emit(cmd_, binding, direct);
      }
    } else {
      for (uint32_t d = 0; d < cache_.graph.dispatches.size(); ++d) record_plain(cmd_, d, direct);
    }

    dkCmdBufBarrier(cmd_, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
    dkQueueSubmitCommands(queue, dkCmdBufFinishList(cmd_));
    dkQueueSignalFence(queue, ready_fence, true);
    dkQueueFlush(queue);

    phase_ = (phase_ + 1u) % schedule_.cycle;
    ++frames_since_reset_;
    return true;
  }

 private:
  void record_plain(DkCmdBuf cmd, uint32_t dispatch, int direct) {
    backend::DispatchBinding b;
    if (!::lsfg::succeeded(backend::bind(cache_, plan_, layout_, dispatch, phase_, b))) return;
    bool wait = false;
    uint32_t inv = 0;
    for (uint32_t i = 0; i < b.texture_count; ++i)
      if (hazards_[b.textures[i].image] & 2u) { wait = true; inv |= DkInvalidateFlags_Image; }
    for (uint32_t i = 0; i < b.storage_count; ++i)
      if (hazards_[b.storages[i].image] != 0) wait = true;
    if (wait) {
      dkCmdBufBarrier(cmd, DkBarrier_Primitives, inv);
      for (uint32_t img : hazard_images_) hazards_[img] = 0;
      hazard_images_.clear();
    }
    for (uint32_t i = 0; i < b.texture_count; ++i) {
      const uint32_t img = b.textures[i].image;
      if (!hazards_[img]) hazard_images_.push_back(img);
      hazards_[img] |= 1u;
    }
    for (uint32_t i = 0; i < b.storage_count; ++i) {
      const uint32_t img = b.storages[i].image;
      if (!hazards_[img]) hazard_images_.push_back(img);
      hazards_[img] |= 2u;
    }
    emit(cmd, b, direct);
  }

  void emit(DkCmdBuf cmd, const backend::DispatchBinding& b, int direct) {
    const DkShader* sh = &shaders_[b.pass];
    dkCmdBufBindShaders(cmd, DkStageFlag_Compute, &sh, 1);
    std::array<DkResHandle, backend::max_texture_slots> texs{};
    uint32_t ntex = 0;
    for (uint32_t i = 0; i < b.texture_count; ++i) {
      const auto& t = b.textures[i];
      texs[t.slot] = dkMakeTextureHandle(t.descriptor, t.sampler);
      ntex = std::max(ntex, t.slot + 1u);
    }
    if (ntex) dkCmdBufBindTextures(cmd, DkStage_Compute, 0, texs.data(), ntex);
    std::array<DkResHandle, backend::max_storage_slots> imgs{};
    uint32_t nimg = 0;
    for (uint32_t i = 0; i < b.storage_count; ++i) {
      const auto& s = b.storages[i];
      const bool out = (direct >= 0 && s.image == graph::history_image_count);
      imgs[s.slot] = dkMakeImageHandle(out ? image_descs_ + uint32_t(direct) : s.descriptor);
      nimg = std::max(nimg, s.slot + 1u);
    }
    if (nimg) dkCmdBufBindImages(cmd, DkStage_Compute, 0, imgs.data(), nimg);
    if (b.uniform_slot != backend::no_slot) {
      dkCmdBufBindUniformBuffer(cmd, DkStage_Compute, b.uniform_slot,
                                uniforms_.gpu_addr + b.uniform_buffer * backend::uniform_buffer_stride,
                                backend::uniform_buffer_stride);
    }
    dkCmdBufDispatchCompute(cmd, b.groups_x, b.groups_y, 1);
  }

  uint32_t w_ = 0, h_ = 0;
  bool performance_ = true;
  uint32_t flow_div_ = 4;
  std::string cache_dir_;
  graph::Config config_{};
  ::lsfg::cache::Loaded cache_{};
  backend::Schedule schedule_{};
  backend::Plan plan_{};
  backend::DescriptorLayout layout_{};
  MemBlock code_, image_mem_, image_set_, sampler_set_, uniforms_, cmd_mem_;
  DkCmdBuf cmd_ = nullptr;
  std::vector<DkShader> shaders_;
  std::vector<DkImage> images_;
  std::vector<const DkImage*> chain_;
  std::array<OwnImage, kSlots> history_;
  std::array<OwnImage, kSlots> disp_gen_;
  std::array<std::unique_ptr<plume::Deko3DTexture>, kSlots> history_tex_;
  std::array<std::unique_ptr<plume::RenderFramebuffer>, kSlots> history_fb_;
  std::vector<uint8_t> hazards_;
  std::vector<uint32_t> hazard_images_;
  std::vector<std::vector<order::Step>> waves_;
  uint32_t image_descs_ = 0;
  uint32_t phase_ = 0;
  uint32_t frames_since_reset_ = 0;
  uint32_t max_scratch_ = 0;
};

struct PresentJob {
  uint32_t slot = 0;
  bool emit_gen = false;
  int mode = 0;
  uint32_t src_w = 0, src_h = 0;
  uint32_t dst_w = 0, dst_h = 0;
  plume::Deko3DSwapChain* swap_chain = nullptr;
};

struct State {
  std::mutex path_mutex;
  std::string game_root = "sdmc:/switch/mw3-nx";
  std::string shared_root = "sdmc:/config/lsfg";
  std::string dll_path;
  std::string cache_dir;
  std::string write_cache_dir;
  std::string last_error;
  bool cached_perf = true;
  bool initialized = false;

  std::atomic<Status> status{Status::NotInstalled};
  std::atomic<int> compile_done{0};
  std::atomic<int> compile_total{25};
  std::atomic<bool> compile_running{false};
  bool compile_thread_created = false;
  bool compile_perf = true;
  uint32_t compile_flow_div = 4;
  std::string compile_dll_path;
  std::string compile_out_dir;
  Thread compile_thread{};

  std::unique_ptr<Generator> gen;
  uint32_t active_slot = 0;
  bool frame_active = false;
  bool swapchain_owned_by_lsfg = false;

  DkDevice present_device = nullptr;
  DkQueue present_queue = nullptr;
  DkCmdBuf present_cmd = nullptr;
  MemBlock present_cmd_mem;
  DkFence ready[kSlots]{};
  DkFence done[kSlots]{};
  bool done_used[kSlots]{false, false};
  bool busy[kSlots]{false, false};
  uint32_t interval_now = 1;
  std::deque<PresentJob> jobs;
  Mutex mutex{};
  CondVar cv{};
  bool sync_init = false;
  bool worker_started = false;
  bool worker_stop = false;
  Thread worker_thread{};

  // Rolling FPS tracking (updated at ~250 ms intervals).
  std::atomic<float> real_fps{0.0f};
  std::atomic<float> shown_fps{0.0f};
  uint64_t real_window_start = 0;
  uint32_t real_window_count = 0;
  uint64_t shown_window_start = 0;
  uint32_t shown_window_count = 0;
};

State g;

void InitSync() {
  if (!g.sync_init) {
    mutexInit(&g.mutex);
    condvarInit(&g.cv);
    g.sync_init = true;
  }
}

void RecordRealPresent() {
  const uint64_t now = NowNs();
  if (g.real_window_start == 0) {
    g.real_window_start = now;
    g.real_window_count = 1;
    return;
  }
  ++g.real_window_count;
  const uint64_t dt = now - g.real_window_start;
  if (dt >= 250000000ull) {
    g.real_fps.store(static_cast<float>(double(g.real_window_count) * 1e9 / double(dt)),
                     std::memory_order_relaxed);
    g.real_window_start = now;
    g.real_window_count = 0;
  }
}

void RecordShownPresent() {
  const uint64_t now = NowNs();
  if (g.shown_window_start == 0) {
    g.shown_window_start = now;
    g.shown_window_count = 1;
    return;
  }
  ++g.shown_window_count;
  const uint64_t dt = now - g.shown_window_start;
  if (dt >= 250000000ull) {
    g.shown_fps.store(static_cast<float>(double(g.shown_window_count) * 1e9 / double(dt)),
                      std::memory_order_relaxed);
    g.shown_window_start = now;
    g.shown_window_count = 0;
  }
}

void RefreshPathsLocked(bool perf) {
  const char* variant = perf ? "Performance" : "Quality";
  const std::string local_cache = g.game_root + "/lsfg/Cache/Deko3D/" + variant;
  const std::string shared_cache = g.shared_root + "/Cache/Deko3D/" + variant;
  const std::string local_dll = g.game_root + "/lsfg/Lossless.dll";
  const std::string shared_dll = g.shared_root + "/Lossless.dll";

  g.cached_perf = perf;
  g.cache_dir.clear();
  if (FileExists(local_cache + "/manifest.bin"))
    g.cache_dir = local_cache;
  else if (FileExists(shared_cache + "/manifest.bin"))
    g.cache_dir = shared_cache;

  g.dll_path.clear();
  if (FileExists(local_dll)) {
    g.dll_path = local_dll;
    g.write_cache_dir = local_cache;
  } else if (FileExists(shared_dll)) {
    g.dll_path = shared_dll;
    g.write_cache_dir = shared_cache;
  } else {
    g.write_cache_dir = local_cache;
  }

  if (g.compile_running.load(std::memory_order_acquire))
    return;

  if (!g.cache_dir.empty()) {
    g.last_error.clear();
    g.status.store(Status::Ready, std::memory_order_release);
  } else if (!g.dll_path.empty()) {
    g.last_error.clear();
    g.status.store(Status::ReadyDll, std::memory_order_release);
  } else {
    g.status.store(Status::NotInstalled, std::memory_order_release);
  }
}

void PrepareWorker(void*) {
  const uint64_t t0 = NowNs();
  std::string dll_path;
  std::string out_dir;
  bool perf = true;
  uint32_t flow_div = 4;
  {
    std::lock_guard<std::mutex> lock(g.path_mutex);
    dll_path = g.compile_dll_path;
    out_dir = g.compile_out_dir;
    perf = g.compile_perf;
    flow_div = g.compile_flow_div;
  }

  REXLOG_INFO("[lsfg] on-Switch prepare start ({}): {} -> {}",
              perf ? "Performance" : "Quality", dll_path, out_dir);

  std::vector<uint8_t> dll_bytes;
  if (!ReadFileBytes(dll_path, dll_bytes)) {
    REXLOG_ERROR("[lsfg] failed to read {}", dll_path);
    std::lock_guard<std::mutex> lock(g.path_mutex);
    g.last_error = "Failed to read Lossless.dll";
    g.status.store(Status::Error, std::memory_order_release);
    g.compile_running.store(false, std::memory_order_release);
    return;
  }

  ::lsfg::prepare::Options opts{};
  opts.precision = ::lsfg::shaders::Precision::high;
  opts.graph.performance = perf;
  opts.graph.hdr = false;
  opts.graph.generated_frames = 1;
  opts.graph.flow_numerator = 1;
  opts.graph.flow_denominator = flow_div;
  opts.translation.glsl_version = 450;
  opts.translation.unformatted_storage_image_format = ::lsfg::spirv::ImageFormat::rgba8;

  g.compile_done.store(0, std::memory_order_relaxed);
  g.compile_total.store(25, std::memory_order_relaxed);

  ::lsfg::prepare::Result res;
  const auto rc = ::lsfg::prepare::run(
      dll_bytes, opts, res,
      [](const ::lsfg::prepare::ModuleReport& rep) {
        const int d = g.compile_done.fetch_add(1, std::memory_order_relaxed) + 1;
        REXLOG_INFO("[lsfg] compiled {}/{} {} (id={} glsl={}B dksh={}B regs={} scratch={})",
                    d, g.compile_total.load(std::memory_order_relaxed),
                    rep.name, rep.resource_id, rep.glsl_bytes, rep.dksh_bytes,
                    rep.registers, rep.scratch_bytes);
      });

  if (!::lsfg::succeeded(rc)) {
    const std::string name(::lsfg::error_name(rc));
    REXLOG_ERROR("[lsfg] prepare failed: {}", name);
    std::lock_guard<std::mutex> lock(g.path_mutex);
    g.last_error = "LSFG compile error: " + name;
    g.status.store(Status::Error, std::memory_order_release);
    g.compile_running.store(false, std::memory_order_release);
    return;
  }

  const auto wrc = ::lsfg::cache::write(out_dir, res.contents);
  fsdevCommitDevice("sdmc");
  if (!::lsfg::succeeded(wrc)) {
    const std::string name(::lsfg::error_name(wrc));
    REXLOG_ERROR("[lsfg] cache write failed: {} ({})", name, out_dir);
    std::lock_guard<std::mutex> lock(g.path_mutex);
    g.last_error = "LSFG cache write failed: " + name;
    g.status.store(Status::Error, std::memory_order_release);
    g.compile_running.store(false, std::memory_order_release);
    return;
  }

  {
    std::lock_guard<std::mutex> lock(g.path_mutex);
    g.cache_dir = out_dir;
    g.cached_perf = perf;
    g.last_error.clear();
  }
  REXLOG_INFO("[lsfg] prepare OK in {:.2f} s: {} modules written to {}",
              double(NowNs() - t0) / 1e9, res.modules.size(), out_dir);
  g.status.store(Status::Ready, std::memory_order_release);
  g.compile_running.store(false, std::memory_order_release);
}

void JoinFinishedPrepareLocked() {
  if (g.compile_thread_created && !g.compile_running.load(std::memory_order_acquire)) {
    threadWaitForExit(&g.compile_thread);
    threadClose(&g.compile_thread);
    g.compile_thread_created = false;
  }
}

void PresentWorker(void*) {
  for (;;) {
    PresentJob job{};
    mutexLock(&g.mutex);
    while (g.jobs.empty() && !g.worker_stop) condvarWait(&g.cv, &g.mutex);
    if (g.jobs.empty() && g.worker_stop) {
      mutexUnlock(&g.mutex);
      break;
    }
    job = g.jobs.front();
    mutexUnlock(&g.mutex);

    const uint32_t k = job.slot;
    dkQueueWaitFence(g.present_queue, &g.ready[k]);

    plume::Deko3DSwapChain* dk_sc = job.swap_chain;
    const DkImageRect src_rect{0, 0, 0, job.src_w, job.src_h, 1};
    const DkImageRect dst_rect{0, 0, 0, job.dst_w, job.dst_h, 1};

    auto present_one = [&](const OwnImage& src, uint32_t sub) {
      if (!dk_sc || !dk_sc->swapchain || dk_sc->textures.empty()) return;
      const int target = dkQueueAcquireImage(g.present_queue, dk_sc->swapchain);
      if (target < 0 || size_t(target) >= dk_sc->textures.size()) return;
      DkImageView sc_view = dk_sc->textures[size_t(target)]->defaultView();

      dkCmdBufClear(g.present_cmd);
      dkCmdBufAddMemory(g.present_cmd, g.present_cmd_mem.block,
                        (k * 2u + sub) * kPresCmdBytes, kPresCmdBytes);
      dkCmdBufBarrier(g.present_cmd, DkBarrier_Full, DkInvalidateFlags_Image);
      dkCmdBufBlitImage(g.present_cmd, &src.view, &src_rect, &sc_view, &dst_rect,
                        DkBlitFlag_FilterLinear, 0);
      dkCmdBufBarrier(g.present_cmd, DkBarrier_Full, DkInvalidateFlags_Image);
      dkQueueSubmitCommands(g.present_queue, dkCmdBufFinishList(g.present_cmd));
      if (g.interval_now != 1u) {
        dkSwapchainSetSwapInterval(dk_sc->swapchain, 1u);
        g.interval_now = 1u;
      }
      dkQueuePresentImage(g.present_queue, dk_sc->swapchain, target);
      dkQueueFlush(g.present_queue);
      RecordShownPresent();
    };

    if (job.emit_gen && g.gen) {
      present_one(g.gen->generated(k), 0u);
      const uint64_t step_ns =
          (job.mode == 2) ? 20000000ull :
          (job.mode == 3) ? 25000000ull : 0ull;
      if (step_ns > 2000000ull) {
        const uint64_t until = NowNs() + (step_ns - 2000000ull);
        while (NowNs() < until)
          svcSleepThread(static_cast<int64_t>(std::min<uint64_t>(until - NowNs(), 1000000ull)));
      }
    }

    if (g.gen) present_one(g.gen->history(k), 1u);

    dkQueueSignalFence(g.present_queue, &g.done[k], true);
    dkQueueFlush(g.present_queue);

    mutexLock(&g.mutex);
    if (!g.jobs.empty()) g.jobs.pop_front();
    g.busy[k] = false;
    g.done_used[k] = true;
    condvarWakeAll(&g.cv);
    mutexUnlock(&g.mutex);
  }
}

bool EnsurePresentWorker(DkDevice dev) {
  if (g.worker_started) return true;
  InitSync();
  g.present_device = dev;
  DkQueueMaker qm;
  dkQueueMakerDefaults(&qm, dev);
  qm.flags = DkQueueFlags_Graphics;
  qm.commandMemorySize = DK_QUEUE_MIN_CMDMEM_SIZE;
  qm.flushThreshold = DK_QUEUE_MIN_CMDMEM_SIZE / 8;
  g.present_queue = dkQueueCreate(&qm);
  if (!g.present_queue) return false;
  DkCmdBufMaker cm;
  dkCmdBufMakerDefaults(&cm, dev);
  g.present_cmd = dkCmdBufCreate(&cm);
  if (!g.present_cmd ||
      !g.present_cmd_mem.init(dev, kSlots * 2u * kPresCmdBytes,
                              DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached))
    return false;
  g.worker_stop = false;
  if (R_FAILED(threadCreate(&g.worker_thread, PresentWorker, nullptr, nullptr,
                            kPresentStack, 0x2C, -2)))
    return false;
  g.worker_started = true;
  threadStart(&g.worker_thread);
  return true;
}

}  // namespace

void Init() {
  InitSync();
  std::lock_guard<std::mutex> lock(g.path_mutex);
  const auto exe_dir = rex::filesystem::GetExecutableFolder();
  if (!exe_dir.empty()) {
    g.game_root = exe_dir.generic_string();
    while (g.game_root.size() > 1 && g.game_root.back() == '/')
      g.game_root.pop_back();
  }
  const bool perf = REXCVAR_GET(renut_lsfg_performance);
  RefreshPathsLocked(perf);
  g.initialized = true;
  REXLOG_INFO("[lsfg] init root={} status={} mode={} perf={} flow=1/{} cache={} dll={}",
              g.game_root, int(g.status.load(std::memory_order_relaxed)),
              REXCVAR_GET(renut_lsfg_mode), perf ? 1 : 0,
              FlowDivFromCvar(REXCVAR_GET(renut_lsfg_flow)),
              g.cache_dir.empty() ? "(none)" : g.cache_dir,
              g.dll_path.empty() ? "(none)" : g.dll_path);
  if (REXCVAR_GET(renut_lsfg_mode) > 0 &&
      g.status.load(std::memory_order_acquire) == Status::ReadyDll) {
    // Wait until KickPrepareIfNeeded() once compile worker is up (or kick right away;
    // plume::Deko3DCompileCompute waits for compileWorker's compilerReady safely).
    g.compile_perf = perf;
    g.compile_flow_div = FlowDivFromCvar(REXCVAR_GET(renut_lsfg_flow));
    g.compile_dll_path = g.dll_path;
    g.compile_out_dir = g.write_cache_dir;
    g.compile_running.store(true, std::memory_order_release);
    g.status.store(Status::Compiling, std::memory_order_release);
    if (R_SUCCEEDED(threadCreate(&g.compile_thread, PrepareWorker, nullptr, nullptr,
                                 kPrepareStack, 0x3B, -2))) {
      g.compile_thread_created = true;
      threadStart(&g.compile_thread);
    } else {
      g.compile_running.store(false, std::memory_order_release);
      g.last_error = "Failed to start LSFG prepare thread";
      g.status.store(Status::Error, std::memory_order_release);
    }
  }
}

void KickPrepareIfNeeded() {
  if (!g.initialized) Init();
  const int mode = REXCVAR_GET(renut_lsfg_mode);
  const bool perf = REXCVAR_GET(renut_lsfg_performance);
  std::lock_guard<std::mutex> lock(g.path_mutex);
  JoinFinishedPrepareLocked();
  if (g.compile_running.load(std::memory_order_acquire))
    return;
  RefreshPathsLocked(perf);
  const Status st = g.status.load(std::memory_order_acquire);
  if (st == Status::NotInstalled) {
    g_renut_lsfg_hold_fps.store(0, std::memory_order_relaxed);
    return;
  }
  if (mode <= 0 || st != Status::ReadyDll)
    return;

  g.compile_perf = perf;
  g.compile_flow_div = FlowDivFromCvar(REXCVAR_GET(renut_lsfg_flow));
  g.compile_dll_path = g.dll_path;
  g.compile_out_dir = g.write_cache_dir;
  g.compile_running.store(true, std::memory_order_release);
  g.status.store(Status::Compiling, std::memory_order_release);
  if (R_SUCCEEDED(threadCreate(&g.compile_thread, PrepareWorker, nullptr, nullptr,
                               kPrepareStack, 0x3B, -2))) {
    g.compile_thread_created = true;
    threadStart(&g.compile_thread);
  } else {
    g.compile_running.store(false, std::memory_order_release);
    g.last_error = "Failed to start LSFG prepare thread";
    g.status.store(Status::Error, std::memory_order_release);
  }
}

bool Planned() {
  if (REXCVAR_GET(renut_lsfg_mode) <= 0) return false;
  return g.status.load(std::memory_order_acquire) == Status::Ready;
}

bool Active() {
  if (REXCVAR_GET(renut_lsfg_mode) <= 0) return false;
  if (g.status.load(std::memory_order_acquire) != Status::Ready) return false;
  const bool perf = REXCVAR_GET(renut_lsfg_performance);
  std::lock_guard<std::mutex> lock(g.path_mutex);
  if (g.cached_perf != perf) return false;
  return !g.cache_dir.empty();
}

bool BeforeDraw(VideoState& s, plume::RenderTexture** out_tex,
                plume::RenderFramebuffer** out_fb,
                uint32_t* out_w, uint32_t* out_h) {
  if (!out_tex || !out_fb || !out_w || !out_h) return false;
  const int mode = REXCVAR_GET(renut_lsfg_mode);
  if (mode <= 0) {
    if (g.swapchain_owned_by_lsfg) Drain(s);
    g_renut_lsfg_hold_fps.store(0, std::memory_order_relaxed);
    return false;
  }

  const bool perf = REXCVAR_GET(renut_lsfg_performance);
  std::string cache_dir;
  {
    std::lock_guard<std::mutex> lock(g.path_mutex);
    JoinFinishedPrepareLocked();
    if (!g.compile_running.load(std::memory_order_acquire) && g.cached_perf != perf) {
      RefreshPathsLocked(perf);
    }
    cache_dir = g.cache_dir;
  }
  const Status st = g.status.load(std::memory_order_acquire);
  if (st != Status::Ready || cache_dir.empty()) {
    if (st == Status::ReadyDll) KickPrepareIfNeeded();
    if (g.swapchain_owned_by_lsfg) Drain(s);
    g_renut_lsfg_hold_fps.store(0, std::memory_order_relaxed);
    return false;
  }

  auto* dk_dev = static_cast<plume::Deko3DDevice*>(s.device.get());
  auto* dk_sc = static_cast<plume::Deko3DSwapChain*>(s.swap_chain.get());
  if (!dk_dev || !dk_dev->dk || !dk_dev->queue || !dk_sc || !dk_sc->swapchain ||
      dk_sc->width == 0 || dk_sc->height == 0) {
    return false;
  }

  uint32_t work_w = 0, work_h = 0;
  ComputeWorkExtent(dk_sc->width, dk_sc->height, work_w, work_h);
  const uint32_t flow_div = FlowDivFromCvar(REXCVAR_GET(renut_lsfg_flow));

  if (g.gen && (g.gen->width() != work_w || g.gen->height() != work_h ||
                g.gen->performance() != perf || g.gen->flow_div() != flow_div ||
                g.gen->cache_dir() != cache_dir)) {
    Drain(s);
    dkQueueWaitIdle(dk_dev->queue);
    g.gen.reset();
  }

  if (!g.gen) {
    detail::WaitAllSubmitted(s);
    dkQueueWaitIdle(dk_dev->queue);
    auto made = std::make_unique<Generator>();
    if (!made->init(dk_dev, cache_dir, work_w, work_h, perf, flow_div)) {
      std::lock_guard<std::mutex> lock(g.path_mutex);
      g.last_error = "Failed to initialize LSFG generator";
      g.status.store(Status::Error, std::memory_order_release);
      g_renut_lsfg_hold_fps.store(0, std::memory_order_relaxed);
      return false;
    }
    if (!EnsurePresentWorker(dk_dev->dk)) {
      std::lock_guard<std::mutex> lock(g.path_mutex);
      g.last_error = "Failed to start LSFG PresentWorker";
      g.status.store(Status::Error, std::memory_order_release);
      g_renut_lsfg_hold_fps.store(0, std::memory_order_relaxed);
      return false;
    }
    g.gen = std::move(made);
    g.interval_now = BaseSwapInterval();
  }

  if (!g.swapchain_owned_by_lsfg) {
    detail::WaitAllSubmitted(s);
    dkQueueWaitIdle(dk_dev->queue);
  }

  const uint32_t k = g.gen->input_index();
  mutexLock(&g.mutex);
  while (g.busy[k]) condvarWait(&g.cv, &g.mutex);
  const bool wait_done = g.done_used[k];
  mutexUnlock(&g.mutex);
  if (wait_done) dkFenceWait(&g.done[k], 5000000000LL);

  g.active_slot = k;
  g.swapchain_owned_by_lsfg = true;
  g.frame_active = true;
  g_renut_lsfg_hold_fps.store(ModeToHoldFps(mode), std::memory_order_relaxed);

  *out_tex = g.gen->history_tex(k);
  *out_fb = g.gen->history_fb(k);
  *out_w = work_w;
  *out_h = work_h;
  return true;
}

void SubmitFrame(VideoState& s) {
  if (!g.gen || !g.frame_active) return;
  auto* dk_dev = static_cast<plume::Deko3DDevice*>(s.device.get());
  auto* dk_sc = static_cast<plume::Deko3DSwapChain*>(s.swap_chain.get());
  if (!dk_dev || !dk_dev->queue || !dk_sc || !dk_sc->swapchain) {
    g.frame_active = false;
    return;
  }

  const uint32_t k = g.active_slot;
  const bool was_ready = g.gen->ready();
  if (!g.gen->record_and_submit(dk_dev->queue, k, &g.ready[k])) {
    REXLOG_ERROR("[lsfg] dispatch record failed at slot {}", k);
    g.frame_active = false;
    return;
  }

  RecordRealPresent();
  mutexLock(&g.mutex);
  g.busy[k] = true;
  g.jobs.push_back(PresentJob{
      .slot = k,
      .emit_gen = was_ready,
      .mode = REXCVAR_GET(renut_lsfg_mode),
      .src_w = g.gen->width(),
      .src_h = g.gen->height(),
      .dst_w = dk_sc->width,
      .dst_h = dk_sc->height,
      .swap_chain = dk_sc,
  });
  condvarWakeAll(&g.cv);
  mutexUnlock(&g.mutex);

  g.frame_active = false;
}

void Drain(VideoState& s) {
  if (g.worker_started) {
    mutexLock(&g.mutex);
    while (!g.jobs.empty() || g.busy[0] || g.busy[1]) condvarWait(&g.cv, &g.mutex);
    mutexUnlock(&g.mutex);
    if (g.present_queue) dkQueueWaitIdle(g.present_queue);
  }
  if (s.swap_chain) {
    auto* dk_sc = static_cast<plume::Deko3DSwapChain*>(s.swap_chain.get());
    const uint32_t base = BaseSwapInterval();
    if (dk_sc->swapchain && g.interval_now != base) {
      dkSwapchainSetSwapInterval(dk_sc->swapchain, base);
      g.interval_now = base;
    }
  }
  if (g.gen) g.gen->reset();
  g.swapchain_owned_by_lsfg = false;
  g.frame_active = false;
  g_renut_lsfg_hold_fps.store(0, std::memory_order_relaxed);
  g.real_fps.store(0.0f, std::memory_order_relaxed);
  g.shown_fps.store(0.0f, std::memory_order_relaxed);
  g.real_window_start = 0;
  g.real_window_count = 0;
  g.shown_window_start = 0;
  g.shown_window_count = 0;
}

void Shutdown() {
  if (g.compile_thread_created) {
    threadWaitForExit(&g.compile_thread);
    threadClose(&g.compile_thread);
    g.compile_thread_created = false;
    g.compile_running.store(false, std::memory_order_release);
  }
  if (g.worker_started) {
    mutexLock(&g.mutex);
    g.worker_stop = true;
    condvarWakeAll(&g.cv);
    mutexUnlock(&g.mutex);
    threadWaitForExit(&g.worker_thread);
    threadClose(&g.worker_thread);
    g.worker_started = false;
  }
  if (g.present_queue) dkQueueWaitIdle(g.present_queue);
  g.gen.reset();
  if (g.present_cmd) {
    dkCmdBufDestroy(g.present_cmd);
    g.present_cmd = nullptr;
  }
  if (g.present_queue) {
    dkQueueDestroy(g.present_queue);
    g.present_queue = nullptr;
  }
  g.swapchain_owned_by_lsfg = false;
  g.frame_active = false;
  g_renut_lsfg_hold_fps.store(0, std::memory_order_relaxed);
}

Status GetStatus(int* out_done, int* out_total) {
  if (out_done) *out_done = g.compile_done.load(std::memory_order_relaxed);
  if (out_total) *out_total = g.compile_total.load(std::memory_order_relaxed);
  return g.status.load(std::memory_order_acquire);
}

bool StatusIsError() {
  const Status st = g.status.load(std::memory_order_acquire);
  return st == Status::NotInstalled || st == Status::Error;
}

std::string StatusText() {
  int done = 0, total = 0;
  const Status st = GetStatus(&done, &total);
  std::lock_guard<std::mutex> lock(g.path_mutex);
  if (st == Status::NotInstalled) {
    return "Lossless.dll not found! Please place Lossless.dll into " + g.game_root + "/lsfg/";
  }
  if (st == Status::Compiling) {
    return "Compiling LSFG shaders... (" + std::to_string(done) + "/" + std::to_string(total) + ")";
  }
  if (st == Status::Error) {
    return g.last_error.empty() ? "LSFG compile/init error! Check logs for details." : g.last_error;
  }
  if (st == Status::ReadyDll) {
    return "Lossless.dll found. Enable LSFG Mode to compile shaders.";
  }
  return "LSFG ready (" + std::string(g.cached_perf ? "Performance" : "Quality") + ").";
}

std::string RowStatusLabel() {
  int done = 0, total = 0;
  const Status st = GetStatus(&done, &total);
  if (st == Status::NotInstalled) return "Missing Lossless.dll";
  if (st == Status::Compiling)
    return "Compiling " + std::to_string(done) + "/" + std::to_string(total);
  if (st == Status::Error) return "Compile Error";
  return {};
}

float ShownFps() { return g.shown_fps.load(std::memory_order_relaxed); }
float RealFps() { return g.real_fps.load(std::memory_order_relaxed); }

}  // namespace renut::gpu::lsfg_present

#endif  // RENUT_LSFG
