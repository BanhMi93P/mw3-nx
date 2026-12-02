// Shared IW5 GSC .gscbin override loader & guest memory helpers for MW3 (SP
// Spec Ops & MP Bot Warfare). Follows the GSCBinHeader / ScriptFile format of
// codxenon/codxe (MIT/GPLv3 reference ABI).
#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>

#include <rex/filesystem.h>
#include <rex/logging.h>
#include <rex/memory/utils.h>
#include <rex/ppc.h>
#include <rex/system/xmemory.h>

namespace mw3::mod {

inline constexpr uint32_t kAssetTypeScriptFile = 0x25;
inline constexpr uint32_t kPmemSourceScript = 3;
inline constexpr uint32_t kGscArenaSize = 384u * 1024u;
inline constexpr size_t kMaxLoadedScripts = 128;

struct GSCBinHeader {
  char magic[4];
  uint32_t compressed_len;
  uint32_t len;
  uint32_t bytecode_len;
};
static_assert(sizeof(GSCBinHeader) == 16);

inline const uint8_t *GuestRaw(const uint8_t *base, uint32_t va) {
  return base + va + rex::memory::detail::PhysicalHostOffset(va);
}

inline uint8_t *GuestRaw(uint8_t *base, uint32_t va) {
  return base + va + rex::memory::detail::PhysicalHostOffset(va);
}

template <typename T> inline T GuestRead(const uint8_t *base, uint32_t va) {
  return rex::memory::load_and_swap<T>(GuestRaw(base, va));
}

template <typename T>
inline void GuestWrite(uint8_t *base, uint32_t va, T val) {
  rex::memory::store_and_swap<T>(GuestRaw(base, va), val);
  rex::memory::MarkStoreCardsAt(base, va, static_cast<uint32_t>(sizeof(T)));
}

inline std::string ReadGuestCString(const uint8_t *base, uint32_t va,
                                    size_t max_len = 512) {
  if (va < 0x10000u)
    return {};
  const char *p = reinterpret_cast<const char *>(GuestRaw(base, va));
  size_t len = 0;
  while (len < max_len && p[len] != '\0')
    ++len;
  return std::string(p, len);
}

inline void WriteGuestCString(uint8_t *base, uint32_t va, std::string_view s,
                              size_t cap) {
  if (va < 0x10000u || cap == 0)
    return;
  const size_t n = (std::min)(s.size(), cap - 1);
  uint8_t *dst = GuestRaw(base, va);
  if (n > 0)
    std::memcpy(dst, s.data(), n);
  dst[n] = 0;
  rex::memory::MarkStoreCardsAt(base, va, static_cast<uint32_t>(n + 1));
}

inline int CaseInsensitiveCompare(const char *a, const char *b) {
  if (!a || !b)
    return a == b ? 0 : (a ? 1 : -1);
  while (*a && *b) {
    const int ca = std::tolower(static_cast<unsigned char>(*a++));
    const int cb = std::tolower(static_cast<unsigned char>(*b++));
    if (ca != cb)
      return ca - cb;
  }
  return std::tolower(static_cast<unsigned char>(*a)) -
         std::tolower(static_cast<unsigned char>(*b));
}

struct GuestStackFrame {
  PPCContext &ctx;
  uint32_t saved_r1;
  uint64_t saved_lr;
  uint32_t frame_r1;
  uint32_t scratch_cursor;

  GuestStackFrame(PPCContext &c, uint32_t bytes = 4608)
      : ctx(c), saved_r1(c.r1.u32), saved_lr(c.lr) {
    frame_r1 = (saved_r1 - bytes) & ~15u;
    ctx.r1.u32 = frame_r1;
    scratch_cursor = frame_r1 + 128;
  }

  ~GuestStackFrame() {
    ctx.r1.u32 = saved_r1;
    ctx.lr = saved_lr;
  }

  uint32_t Alloc(uint32_t size, uint32_t align = 8) {
    scratch_cursor = (scratch_cursor + align - 1) & ~(align - 1);
    const uint32_t va = scratch_cursor;
    scratch_cursor += size;
    return va;
  }

  uint32_t PushString(uint8_t *base, std::string_view s) {
    const uint32_t len = static_cast<uint32_t>(s.size()) + 1u;
    const uint32_t va = Alloc(len, 4);
    WriteGuestCString(base, va, s, len);
    return va;
  }
};

inline std::filesystem::path ResolveModDir(std::string_view mod_name) {
  auto sanitize = [](std::filesystem::path p) -> std::filesystem::path {
#ifdef __SWITCH__
    std::string s = p.generic_string();
    if (s.rfind("sdmc:", 0) == 0) {
      s.erase(0, 5);
      return std::filesystem::path(s);
    }
#endif
    return p;
  };

  std::error_code ec;
  const std::filesystem::path exe_dir =
      sanitize(rex::filesystem::GetExecutableFolder());
  if (!exe_dir.empty()) {
    const auto cand = exe_dir / "mods" / mod_name;
    if (std::filesystem::is_directory(cand, ec))
      return cand;
    ec.clear();
  }
#ifdef __SWITCH__
  const std::filesystem::path fallback =
      std::filesystem::path("/switch/mw3-nx/mods") / mod_name;
  if (std::filesystem::is_directory(fallback, ec))
    return fallback;
#endif
  return exe_dir.empty() ? std::filesystem::path("mods") / mod_name
                         : (exe_dir / "mods" / mod_name);
}

class GscOverrideStore {
public:
  using PMemAllocFn = void (*)(PPCContext &ctx, uint8_t *base);
  using EmbeddedLookupFn = bool (*)(std::string_view rel_path,
                                    const uint8_t *&out_data, size_t &out_size);

  explicit GscOverrideStore(std::string mod_name, PMemAllocFn pmem_alloc,
                            EmbeddedLookupFn embedded_lookup = nullptr)
      : mod_name_(std::move(mod_name)), pmem_alloc_(pmem_alloc),
        embedded_lookup_(embedded_lookup) {}

  void Reset(bool free_scripts) {
    if (!free_scripts)
      return;
    loaded_count_ = 0;
    arena_va_ = 0;
    arena_used_ = 0;
  }

  static std::string NormalizeScriptName(std::string_view name) {
    std::string out;
    out.reserve(name.size());
    for (unsigned char c : name) {
      char ch = (c == '\\') ? '/' : static_cast<char>(std::tolower(c));
      if (ch == '/' && !out.empty() && out.back() == '/')
        continue;
      out.push_back(ch);
    }
    while (!out.empty() && out.front() == '/')
      out.erase(out.begin());
    if (out.size() > 4 && out.compare(out.size() - 4, 4, ".gsc") == 0)
      out.erase(out.size() - 4);
    return out;
  }

  uint32_t FindLoaded(std::string_view name) const {
    if (name.empty())
      return 0;
    const std::string key = NormalizeScriptName(name);
    for (size_t i = 0; i < loaded_count_; ++i) {
      if (loaded_[i].name == key)
        return loaded_[i].script_file_va;
    }
    return 0;
  }

  uint32_t FindOrLoad(PPCContext &ctx, uint8_t *base, std::string_view name) {
    if (name.empty())
      return 0;
    const std::string key = NormalizeScriptName(name);
    if (key.empty())
      return 0;
    for (size_t i = 0; i < loaded_count_; ++i) {
      if (loaded_[i].name == key)
        return loaded_[i].script_file_va;
    }
    if (loaded_count_ >= kMaxLoadedScripts) {
      REXLOG_WARN("[{}] GSC registry full ({}); skipping '{}'", mod_name_,
                  kMaxLoadedScripts, name);
      return 0;
    }

    if (mod_dir_.empty())
      mod_dir_ = ResolveModDir(mod_name_);

    const std::string rel_gscbin = key + ".gscbin";
    const std::filesystem::path file_path = mod_dir_ / rel_gscbin;

    GSCBinHeader hdr{};
    std::FILE *f = nullptr;
    const uint8_t *emb_data = nullptr;
    size_t emb_size = 0;
    const char *source = nullptr;

    std::error_code ec;
    if (std::filesystem::is_regular_file(file_path, ec)) {
      f = std::fopen(file_path.string().c_str(), "rb");
      if (f) {
        if (std::fread(&hdr, 1, sizeof(hdr), f) != sizeof(hdr)) {
          std::fclose(f);
          f = nullptr;
        } else {
          source = "disk";
        }
      }
    }

    if (!f && embedded_lookup_ &&
        embedded_lookup_(rel_gscbin, emb_data, emb_size) && emb_data &&
        emb_size >= sizeof(GSCBinHeader)) {
      std::memcpy(&hdr, emb_data, sizeof(hdr));
      if (sizeof(GSCBinHeader) + static_cast<size_t>(hdr.compressed_len) +
              static_cast<size_t>(hdr.bytecode_len) >
          emb_size) {
        REXLOG_ERROR("[{}] Truncated embedded .gscbin: {}", mod_name_,
                     rel_gscbin);
        return 0;
      }
      source = "embedded";
    }

    if (!source) {
      if (key == "308") {
        REXLOG_WARN("[{}] Missing primary hook script '{}' (checked {})",
                    mod_name_, rel_gscbin, file_path.string());
      }
      return 0;
    }

    if (std::memcmp(hdr.magic, "GSC\0", 4) != 0 || hdr.compressed_len == 0 ||
        hdr.len == 0 || hdr.bytecode_len == 0 ||
        hdr.compressed_len > kGscArenaSize ||
        hdr.bytecode_len > kGscArenaSize) {
      REXLOG_ERROR("[{}] Invalid .gscbin header ({}): {}", mod_name_, source,
                   rel_gscbin);
      if (f)
        std::fclose(f);
      return 0;
    }

    const uint32_t mark = arena_used_;
    const uint32_t sf_va = AllocArena(ctx, base, 24, 4);
    const uint32_t name_sz = static_cast<uint32_t>(name.size()) + 1u;
    const uint32_t name_va = AllocArena(ctx, base, name_sz, 1);
    const uint32_t buf_va = AllocArena(ctx, base, hdr.compressed_len, 1);
    const uint32_t bc_va = AllocArena(ctx, base, hdr.bytecode_len, 4);

    if (!sf_va || !name_va || !buf_va || !bc_va) {
      arena_used_ = mark;
      if (f)
        std::fclose(f);
      return 0;
    }

    bool read_ok = false;
    if (f) {
      read_ok = std::fread(GuestRaw(base, buf_va), 1, hdr.compressed_len, f) ==
                    hdr.compressed_len &&
                std::fread(GuestRaw(base, bc_va), 1, hdr.bytecode_len, f) ==
                    hdr.bytecode_len;
      std::fclose(f);
    } else {
      std::memcpy(GuestRaw(base, buf_va), emb_data + sizeof(GSCBinHeader),
                  hdr.compressed_len);
      std::memcpy(GuestRaw(base, bc_va),
                  emb_data + sizeof(GSCBinHeader) + hdr.compressed_len,
                  hdr.bytecode_len);
      read_ok = true;
    }

    if (!read_ok) {
      REXLOG_ERROR("[{}] Truncated .gscbin payload ({}): {}", mod_name_, source,
                   rel_gscbin);
      arena_used_ = mark;
      return 0;
    }
    rex::memory::MarkStoreCardsAt(base, buf_va, hdr.compressed_len);
    rex::memory::MarkStoreCardsAt(base, bc_va, hdr.bytecode_len);

    WriteGuestCString(base, name_va, name, name_sz);
    // Guest ScriptFile struct layout (24 bytes BE):
    // +0 name, +4 compressedLen, +8 len, +12 bytecodeLen, +16 buffer, +20
    // bytecode.
    GuestWrite<uint32_t>(base, sf_va + 0, name_va);
    GuestWrite<int32_t>(base, sf_va + 4,
                        static_cast<int32_t>(hdr.compressed_len));
    GuestWrite<int32_t>(base, sf_va + 8, static_cast<int32_t>(hdr.len));
    GuestWrite<int32_t>(base, sf_va + 12,
                        static_cast<int32_t>(hdr.bytecode_len));
    GuestWrite<uint32_t>(base, sf_va + 16, buf_va);
    GuestWrite<uint32_t>(base, sf_va + 20, bc_va);

    loaded_[loaded_count_++] = Entry{key, sf_va};
    if (key == "308") {
      REXLOG_WARN("[{}] Loaded primary GSC '{}' ({} B, source={})", mod_name_,
                  name, hdr.compressed_len + hdr.bytecode_len, source);
    } else {
      REXLOG_INFO("[{}] Loaded GSC override '{}' ({} B, source={})", mod_name_,
                  name, hdr.compressed_len + hdr.bytecode_len, source);
    }
    return sf_va;
  }

  const std::filesystem::path &ModDir() {
    if (mod_dir_.empty())
      mod_dir_ = ResolveModDir(mod_name_);
    return mod_dir_;
  }

private:
  struct Entry {
    std::string name;
    uint32_t script_file_va = 0;
  };

  uint32_t AllocArena(PPCContext &ctx, uint8_t *base, uint32_t size,
                      uint32_t align) {
    if (align == 0 || (align & (align - 1)) != 0)
      return 0;
    if (arena_va_ == 0) {
      GuestStackFrame frame(ctx, 256);
      ctx.r3.u64 = kGscArenaSize;
      ctx.r4.u64 = 4;
      ctx.r5.u64 = 0;
      ctx.r6.u64 = kPmemSourceScript;
      pmem_alloc_(ctx, base);
      arena_va_ = ctx.r3.u32;
      arena_used_ = 0;
      if (arena_va_ == 0) {
        REXLOG_ERROR("[{}] PMem_AllocFromSource_NoDebug({}) failed", mod_name_,
                     kGscArenaSize);
        return 0;
      }
    }
    const uint32_t aligned = (arena_used_ + align - 1) & ~(align - 1);
    if (aligned < arena_used_ || aligned > kGscArenaSize ||
        size > kGscArenaSize - aligned) {
      REXLOG_ERROR("[{}] GSC arena exhausted (used={} req={})", mod_name_,
                   arena_used_, size);
      return 0;
    }
    arena_used_ = aligned + size;
    return arena_va_ + aligned;
  }

  std::string mod_name_;
  PMemAllocFn pmem_alloc_ = nullptr;
  EmbeddedLookupFn embedded_lookup_ = nullptr;
  std::filesystem::path mod_dir_;
  std::array<Entry, kMaxLoadedScripts> loaded_{};
  size_t loaded_count_ = 0;
  uint32_t arena_va_ = 0;
  uint32_t arena_used_ = 0;
};

} // namespace mw3::mod
