// Fast MW3 Xbox 360 FastFile (.ff) + XEX image Xenos shader container extractor.
// Supports both unsigned IWffu100 and signed IWff0100 (IWffs100 + interleaved 0x2000 hash blocks),
// XMemCompress LZX decompression via libmspack, and Xenos 0x102A11xx container extraction -> {vs,ps}_<xxh3>.bin.

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include "lzx.h"
#include "mspack.h"
#include "system.h"
#include "xxhash.h"

namespace fs = std::filesystem;

namespace {

inline uint32_t Be32(const uint8_t *p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
         (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}
inline uint16_t Be16(const uint8_t *p) {
  return (uint16_t(p[0]) << 8) | uint16_t(p[1]);
}

struct MemReader {
  const uint8_t *data;
  size_t size;
  size_t pos;
};

struct MemWriter {
  uint8_t *data;
  size_t capacity;
  size_t pos;
};

struct MemFile {
  bool is_write;
  MemReader r;
  MemWriter w;
};

struct mspack_file *MemOpen(struct mspack_system *, const char *, int) { return nullptr; }
void MemClose(struct mspack_file *) {}

int MemRead(struct mspack_file *file, void *buffer, int bytes) {
  auto *mf = reinterpret_cast<MemFile *>(file);
  if (!mf || mf->is_write || bytes < 0) return -1;
  size_t avail = (mf->r.pos < mf->r.size) ? (mf->r.size - mf->r.pos) : 0;
  size_t n = std::min<size_t>(static_cast<size_t>(bytes), avail);
  if (n > 0) {
    std::memcpy(buffer, mf->r.data + mf->r.pos, n);
    mf->r.pos += n;
  }
  return static_cast<int>(n);
}

int MemWrite(struct mspack_file *file, void *buffer, int bytes) {
  auto *mf = reinterpret_cast<MemFile *>(file);
  if (!mf || !mf->is_write || bytes < 0) return -1;
  size_t n = static_cast<size_t>(bytes);
  if (mf->w.pos + n > mf->w.capacity) return -1;
  if (n > 0) {
    std::memcpy(mf->w.data + mf->w.pos, buffer, n);
    mf->w.pos += n;
  }
  return static_cast<int>(n);
}

int MemSeek(struct mspack_file *file, off_t offset, int mode) {
  auto *mf = reinterpret_cast<MemFile *>(file);
  if (!mf) return -1;
  size_t sz = mf->is_write ? mf->w.capacity : mf->r.size;
  size_t cur = mf->is_write ? mf->w.pos : mf->r.pos;
  int64_t next = 0;
  if (mode == MSPACK_SYS_SEEK_START) next = offset;
  else if (mode == MSPACK_SYS_SEEK_CUR) next = static_cast<int64_t>(cur) + offset;
  else if (mode == MSPACK_SYS_SEEK_END) next = static_cast<int64_t>(sz) + offset;
  else return -1;
  if (next < 0 || static_cast<size_t>(next) > sz) return -1;
  if (mf->is_write) mf->w.pos = static_cast<size_t>(next);
  else mf->r.pos = static_cast<size_t>(next);
  return 0;
}

off_t MemTell(struct mspack_file *file) {
  auto *mf = reinterpret_cast<MemFile *>(file);
  if (!mf) return 0;
  return static_cast<off_t>(mf->is_write ? mf->w.pos : mf->r.pos);
}

void MemMessage(struct mspack_file *, const char *, ...) {}
void *MemAlloc(struct mspack_system *, size_t bytes) { return std::calloc(1, bytes); }
void MemFree(void *ptr) { std::free(ptr); }
void MemCopy(void *src, void *dest, size_t bytes) { std::memcpy(dest, src, bytes); }

struct mspack_system g_mem_sys = {
    MemOpen, MemClose, MemRead, MemWrite, MemSeek, MemTell,
    MemMessage, MemAlloc, MemFree, MemCopy, nullptr,
};

struct Stats {
  uint64_t vs_new = 0;
  uint64_t ps_new = 0;
  uint64_t hits_total = 0;
  uint64_t ff_ok = 0;
  uint64_t ff_fail = 0;
  uint64_t raw_ok = 0;
  uint64_t split_oob = 0;
  uint64_t split_nonzero_prefix = 0;
};

struct SyncState {
  std::mutex mtx;
  std::unordered_set<uint64_t> seen_hashes;
  Stats st{};
};

void EmitContainer(const uint8_t *container, size_t blob_sz, bool is_vs,
                   const fs::path &out_dir, SyncState &sync) {
  uint64_t h = XXH3_64bits(container, blob_sz);
  uint64_t key = h ^ (is_vs ? 0x9E3779B97F4A7C15ull : 0ull);
  bool do_write = false;
  {
    std::lock_guard<std::mutex> lock(sync.mtx);
    sync.st.hits_total++;
    if (sync.seen_hashes.insert(key).second) {
      do_write = true;
      if (is_vs) sync.st.vs_new++;
      else sync.st.ps_new++;
    }
  }
  if (do_write) {
    char name[64];
    std::snprintf(name, sizeof(name), "%s_%016llx.bin", is_vs ? "vs" : "ps",
                  static_cast<unsigned long long>(h));
    fs::path dst = out_dir / name;
    if (!fs::exists(dst)) {
      FILE *fp = std::fopen(dst.string().c_str(), "wb");
      if (fp) {
        std::fwrite(container, 1, blob_sz, fp);
        std::fclose(fp);
      }
    }
  }
}

void ScanRawBuffer(const uint8_t *buf, size_t len, const fs::path &out_dir,
                   SyncState &sync) {
  if (len < 0x24) return;
  for (size_t i = 0; i + 0x24 <= len; ++i) {
    if (buf[i] != 0x10 || buf[i + 1] != 0x2A || buf[i + 2] != 0x11)
      continue;
    uint32_t flags = Be32(buf + i);
    uint32_t virt = Be32(buf + i + 4);
    uint32_t phys = Be32(buf + i + 8);
    uint32_t ct = Be32(buf + i + 0x10);
    uint32_t dt = Be32(buf + i + 0x14);
    uint32_t so = Be32(buf + i + 0x18);
    if (virt < 0x24 || virt >= 0x10000 || phys == 0 || phys >= 0x100000)
      continue;
    if (i + size_t(virt) + size_t(phys) > len)
      continue;
    if (ct >= virt || dt >= virt || so < 0x24 || so + 8 > virt)
      continue;
    uint32_t poff = Be32(buf + i + so);
    uint32_t psize = Be32(buf + i + so + 4);
    if (poff + psize != phys)
      continue;

    bool is_vs = (flags & 1u) != 0;
    size_t blob_sz = size_t(virt) + size_t(phys);
    EmitContainer(buf + i, blob_sz, is_vs, out_dir, sync);
    i += blob_sz - 1;
  }
}

void ScanFastFileBuffer(const uint8_t *buf, size_t len, const fs::path &out_dir,
                        SyncState &sync, const char *ff_name, bool verbose) {
  // IW5 Load_MaterialVertexShaderLoadDef / Load_MaterialPixelShaderLoadDef serialize:
  //   [physical microcode (phys B)] [D3D struct prefix (0x368 B VS / 0x28 B PS)] [virtual ShaderContainer (virt B)]
  // Reassemble contiguous XDK container: [virtual][physical] matching RegisterGuestShader().
  if (len < 0x24) return;
  std::vector<uint8_t> container;
  for (size_t i = 0; i + 0x24 <= len; ++i) {
    if (buf[i] != 0x10 || buf[i + 1] != 0x2A || buf[i + 2] != 0x11)
      continue;
    uint32_t flags = Be32(buf + i);
    if (flags != 0x102A1100u && flags != 0x102A1101u)
      continue;
    uint32_t virt = Be32(buf + i + 4);
    uint32_t phys = Be32(buf + i + 8);
    uint32_t ct = Be32(buf + i + 0x10);
    uint32_t dt = Be32(buf + i + 0x14);
    uint32_t so = Be32(buf + i + 0x18);
    if (virt < 0x24 || virt >= 0x10000 || phys == 0 || phys >= 0x100000)
      continue;
    if (i + size_t(virt) > len)
      continue;
    if (ct >= virt || dt >= virt || so < 0x24 || so + 8 > virt)
      continue;
    uint32_t poff = Be32(buf + i + so);
    uint32_t psize = Be32(buf + i + so + 4);
    if (poff + psize != phys)
      continue;

    bool is_vs = (flags & 1u) != 0;
    size_t prefix = is_vs ? 0x368u : 0x28u;
    if (i < prefix + size_t(phys)) {
      std::lock_guard<std::mutex> lock(sync.mtx);
      sync.st.split_oob++;
      if (verbose) {
        std::fprintf(stderr, "WARN split_oob (%s off=0x%zx prefix=0x%zx phys=0x%x)\n",
                     ff_name, i, prefix, phys);
      }
      continue;
    }

    bool prefix_all_zero = true;
    for (size_t p = 0; p < prefix; ++p) {
      if (buf[i - prefix + p] != 0) {
        prefix_all_zero = false;
        break;
      }
    }
    if (!prefix_all_zero) {
      std::lock_guard<std::mutex> lock(sync.mtx);
      sync.st.split_nonzero_prefix++;
      if (verbose) {
        std::fprintf(stderr, "WARN split_nonzero_prefix (%s off=0x%zx %s virt=0x%x phys=0x%x)\n",
                     ff_name, i, is_vs ? "VS" : "PS", virt, phys);
      }
    }

    size_t blob_sz = size_t(virt) + size_t(phys);
    container.resize(blob_sz);
    std::memcpy(container.data(), buf + i, virt);
    std::memcpy(container.data() + virt, buf + i - prefix - phys, phys);
    EmitContainer(container.data(), blob_sz, is_vs, out_dir, sync);
    i += virt - 1;
  }
}

bool ReadFileBytes(const fs::path &path, std::vector<uint8_t> &out) {
  FILE *fp = std::fopen(path.string().c_str(), "rb");
  if (!fp) return false;
  std::fseek(fp, 0, SEEK_END);
  long long fsz = _ftelli64(fp);
  std::fseek(fp, 0, SEEK_SET);
  if (fsz <= 0) {
    std::fclose(fp);
    return false;
  }
  out.resize(static_cast<size_t>(fsz));
  bool ok = (std::fread(out.data(), 1, out.size(), fp) == out.size());
  std::fclose(fp);
  return ok;
}

bool TryLzxDecompress(const uint8_t *comp, size_t comp_sz, size_t uncomp_sz,
                      int wbits, int reset_interval, std::vector<uint8_t> &out) {
  out.resize(uncomp_sz);
  MemFile fin{};
  fin.is_write = false;
  fin.r = {comp, comp_sz, 0};
  MemFile fout{};
  fout.is_write = true;
  fout.w = {out.data(), out.size(), 0};
  struct lzxd_stream *lzx =
      lzxd_init(&g_mem_sys, reinterpret_cast<struct mspack_file *>(&fin),
                reinterpret_cast<struct mspack_file *>(&fout), wbits, reset_interval,
                0x8000, static_cast<off_t>(uncomp_sz), 0);
  if (!lzx) return false;
  int err = lzxd_decompress(lzx, static_cast<off_t>(uncomp_sz));
  lzxd_free(lzx);
  return (err == MSPACK_ERR_OK) && (fout.w.pos == uncomp_sz);
}

bool ProcessFastFile(const fs::path &path, const fs::path &out_dir,
                     SyncState &sync, bool verbose) {
  std::vector<uint8_t> raw;
  if (!ReadFileBytes(path, raw) || raw.size() < 0x27) {
    std::lock_guard<std::mutex> lock(sync.mtx);
    std::fprintf(stderr, "FAIL read/short: %s\n", path.string().c_str());
    sync.st.ff_fail++;
    return false;
  }
  bool is_signed = false;
  if (std::memcmp(raw.data(), "IWffu100", 8) == 0) {
    is_signed = false;
  } else if (std::memcmp(raw.data(), "IWff0100", 8) == 0) {
    is_signed = true;
  } else {
    std::lock_guard<std::mutex> lock(sync.mtx);
    std::fprintf(stderr, "FAIL magic: %s\n", path.string().c_str());
    sync.st.ff_fail++;
    return false;
  }

  uint8_t b18 = raw[0x18];
  uint32_t n = Be32(raw.data() + 0x19);
  size_t mul = (b18 == 0xFF) ? 9 : 1;
  size_t ss = 0x25 + 12ull * size_t(n) * mul;
  if (ss >= raw.size()) {
    std::lock_guard<std::mutex> lock(sync.mtx);
    std::fprintf(stderr, "FAIL stream_start OOB (%zu >= %zu): %s\n", ss, raw.size(), path.string().c_str());
    sync.st.ff_fail++;
    return false;
  }

  std::vector<uint8_t> signed_stripped;
  const uint8_t *lzx_stream = raw.data() + ss;
  size_t lzx_len = raw.size() - ss;
  if (is_signed) {
    if (ss + 0x4000 > raw.size() || std::memcmp(raw.data() + ss, "IWffs100", 8) != 0) {
      std::lock_guard<std::mutex> lock(sync.mtx);
      std::fprintf(stderr, "FAIL missing IWffs100 at 0x%zx: %s\n", ss, path.string().c_str());
      sync.st.ff_fail++;
      return false;
    }
    signed_stripped.reserve(raw.size() - ss - 0x4000);
    size_t pos = ss + 0x4000;
    while (pos < raw.size()) {
      size_t take = std::min<size_t>(0x200000, raw.size() - pos);
      signed_stripped.insert(signed_stripped.end(), raw.data() + pos, raw.data() + pos + take);
      pos += take + 0x2000;
    }
    lzx_stream = signed_stripped.data();
    lzx_len = signed_stripped.size();
  }

  // Strip Xbox 360 XMemCompress LZX frame headers into one contiguous compressed bitstream.
  std::vector<uint8_t> stripped;
  stripped.reserve(lzx_len);
  size_t off = 0;
  size_t total_uncomp = 0;
  size_t chunks = 0;
  bool reached_eof = false;
  while (off + 2 <= lzx_len) {
    uint16_t w = Be16(lzx_stream + off);
    if (w == 0) {
      reached_eof = true;
      break;
    }
    uint32_t sub_u = 0x8000;
    uint32_t sub_c = 0;
    if (lzx_stream[off] == 0xFF) {
      if (off + 5 > lzx_len) break;
      sub_u = Be16(lzx_stream + off + 1);
      sub_c = Be16(lzx_stream + off + 3);
      off += 5;
    } else {
      sub_c = w;
      off += 2;
    }
    if (sub_c == 0 || off + sub_c > lzx_len) break;
    stripped.insert(stripped.end(), lzx_stream + off, lzx_stream + off + sub_c);
    off += sub_c;
    total_uncomp += sub_u;
    chunks++;
  }
  if (!reached_eof || total_uncomp == 0) {
    std::lock_guard<std::mutex> lock(sync.mtx);
    std::fprintf(stderr, "FAIL LZX framing (eof=%d, unc=%zu, chunks=%zu): %s\n",
                 int(reached_eof), total_uncomp, chunks, path.string().c_str());
    sync.st.ff_fail++;
    return false;
  }

  std::vector<uint8_t> uncomp;
  int used_wbits = 0;
  for (int ri : {0, 16, 32}) {
    for (int wb : {19, 17, 15, 16, 18, 20, 21}) {
      if (TryLzxDecompress(stripped.data(), stripped.size(), total_uncomp, wb, ri, uncomp)) {
        used_wbits = wb;
        break;
      }
    }
    if (used_wbits) break;
  }
  if (!used_wbits) {
    std::lock_guard<std::mutex> lock(sync.mtx);
    std::fprintf(stderr, "FAIL lzxd_decompress (unc=%zu, comp=%zu, chunks=%zu): %s\n",
                 total_uncomp, stripped.size(), chunks, path.string().c_str());
    sync.st.ff_fail++;
    return false;
  }

  uint64_t before_total = 0;
  {
    std::lock_guard<std::mutex> lock(sync.mtx);
    before_total = sync.st.vs_new + sync.st.ps_new;
  }
  std::string fname = path.filename().string();
  ScanFastFileBuffer(uncomp.data(), uncomp.size(), out_dir, sync, fname.c_str(), verbose);
  {
    std::lock_guard<std::mutex> lock(sync.mtx);
    sync.st.ff_ok++;
    if (verbose) {
      std::printf("OK [w%d %s] %s: %zu -> %zu B, %zu chunks (+%llu new shaders)\n",
                  used_wbits, is_signed ? "signed" : "unsigned",
                  fname.c_str(), raw.size(), uncomp.size(), chunks,
                  static_cast<unsigned long long>((sync.st.vs_new + sync.st.ps_new) - before_total));
    }
  }
  return true;
}

}  // namespace

int main(int argc, char **argv) {
  fs::path out_dir;
  std::vector<fs::path> raw_files;
  std::vector<fs::path> ff_files;
  std::vector<fs::path> ff_dirs;
  unsigned threads = 0;
  bool verbose = false;

  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--out" && i + 1 < argc) out_dir = argv[++i];
    else if (a == "--raw" && i + 1 < argc) raw_files.emplace_back(argv[++i]);
    else if (a == "--ff" && i + 1 < argc) ff_files.emplace_back(argv[++i]);
    else if (a == "--ff-dir" && i + 1 < argc) ff_dirs.emplace_back(argv[++i]);
    else if ((a == "-j" || a == "--threads") && i + 1 < argc) threads = static_cast<unsigned>(std::atoi(argv[++i]));
    else if (a == "--verbose") verbose = true;
    else {
      std::fprintf(stderr, "Unknown arg: %s\n", a.c_str());
      return 1;
    }
  }
  if (out_dir.empty()) {
    std::fprintf(stderr, "Usage: %s --out <dir> [--raw <file> ...] [--ff <file> ...] [--ff-dir <dir> ...] [-j N] [--verbose]\n", argv[0]);
    return 1;
  }
  fs::create_directories(out_dir);

  for (const auto &d : ff_dirs) {
    if (!fs::exists(d)) continue;
    for (const auto &e : fs::recursive_directory_iterator(d)) {
      if (e.is_regular_file() && e.path().extension() == ".ff") {
        ff_files.push_back(e.path());
      }
    }
  }
  std::sort(ff_files.begin(), ff_files.end());
  ff_files.erase(std::unique(ff_files.begin(), ff_files.end()), ff_files.end());

  SyncState sync;

  for (const auto &rf : raw_files) {
    std::vector<uint8_t> buf;
    if (!ReadFileBytes(rf, buf)) {
      std::fprintf(stderr, "FAIL raw read: %s\n", rf.string().c_str());
      return 2;
    }
    uint64_t before = sync.st.vs_new + sync.st.ps_new;
    ScanRawBuffer(buf.data(), buf.size(), out_dir, sync);
    sync.st.raw_ok++;
    std::printf("RAW %s: %zu B (+%llu new shaders)\n",
                rf.filename().string().c_str(), buf.size(),
                static_cast<unsigned long long>((sync.st.vs_new + sync.st.ps_new) - before));
  }

  if (threads == 0) {
    unsigned hw = std::thread::hardware_concurrency();
    threads = hw ? std::min(8u, hw) : 4u;
  }
  threads = std::max(1u, std::min<unsigned>(threads, static_cast<unsigned>(ff_files.size())));

  if (!ff_files.empty()) {
    std::atomic<size_t> next_idx{0};
    std::vector<std::thread> workers;
    workers.reserve(threads);
    for (unsigned t = 0; t < threads; ++t) {
      workers.emplace_back([&]() {
        while (true) {
          size_t idx = next_idx.fetch_add(1, std::memory_order_relaxed);
          if (idx >= ff_files.size()) break;
          ProcessFastFile(ff_files[idx], out_dir, sync, verbose);
        }
      });
    }
    for (auto &w : workers) w.join();
  }

  std::printf("SUMMARY: raw_ok=%llu ff_ok=%llu ff_fail=%llu vs_unique=%llu ps_unique=%llu total_unique=%llu hits_total=%llu split_oob=%llu split_nonzero_prefix=%llu\n",
              static_cast<unsigned long long>(sync.st.raw_ok),
              static_cast<unsigned long long>(sync.st.ff_ok),
              static_cast<unsigned long long>(sync.st.ff_fail),
              static_cast<unsigned long long>(sync.st.vs_new),
              static_cast<unsigned long long>(sync.st.ps_new),
              static_cast<unsigned long long>(sync.st.vs_new + sync.st.ps_new),
              static_cast<unsigned long long>(sync.st.hits_total),
              static_cast<unsigned long long>(sync.st.split_oob),
              static_cast<unsigned long long>(sync.st.split_nonzero_prefix));
  return sync.st.ff_fail == 0 ? 0 : 3;
}
