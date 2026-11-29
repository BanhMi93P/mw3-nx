/**
 * @file    gpu/d3d/hooks/state.cpp
 * @brief   N&B's D3D state calls, hooked with the native ports (d3d_native.h).
 *
 * The render and sampler state setters are the ones N&B's state tables name
 * (D3D::InitializeApiState puts them into every device's dispatch table,
 * which the game's inline SetRenderState / SetSamplerState call through).
 * The rest are D3DDevice_Set* and the CDevice internals that write the ring.
 */
#include <cstring>

#include <rex/hook.h>

#include "renut_engine/gpu/banjo_renut_select.h"
#include <rex/types.h>

#include "renut_engine/gpu/banjo_renut_tuning.h" // blur-nx (2026-11-10, port 76; its key 213): OcclusionQueriesOn
#include "renut_engine/gpu/d3d/d3d_native.h"
#include "renut_engine/gpu/guest/guest_memory.h"
#include "renut_engine/gpu/log.h"
#include "renut_engine/gpu/render/surfaces.h" // blur-nx (2026-11-10, port 76; its key 215): NoteSurfaceHeader
#include <algorithm>
#include <bit>
#include <chrono>

#include <rex/cvar.h>

// katamari-nx (2026-11-24, the collection screen's columns 2 and 4): the game's
// viewport and scissor calls as given, and what the device holds after each,
// for a short window.
REXCVAR_DEFINE_INT32(
    katamari_diag_viewport_log_s, 0, "Katamari/Debug",
    "Diagnostic: this many seconds after the first SetViewport, log the next "
    "katamari_diag_viewport_log_count SetViewport / SetScissorRect calls with "
    "their arguments and the "
    "device's viewport and window scissor after each ([vplog]; 0 = off)");
REXCVAR_DEFINE_INT32(
    katamari_diag_viewport_log_count, 400, "Katamari/Debug",
    "Diagnostic: how many calls katamari_diag_viewport_log_s logs");

using namespace renut::gpu;

namespace {

// Whether this call is in katamari_diag_viewport_log_s's window (game thread
// only): from that second for 15 s, calls that pass 'wanted' (the full-screen
// ones are thousands a frame), at most katamari_diag_viewport_log_count.
bool ViewportLogOn(bool wanted = true) {
  static const int32_t at = REXCVAR_GET(katamari_diag_viewport_log_s);
  if (at <= 0) [[likely]]
    return false;
  static const auto start = std::chrono::steady_clock::now();
  static int32_t left = REXCVAR_GET(katamari_diag_viewport_log_count);
  const auto since = std::chrono::steady_clock::now() - start;
  if (!wanted || left <= 0 || since < std::chrono::seconds(at) ||
      since > std::chrono::seconds(at + 15))
    return false;
  --left;
  return true;
}

void ViewportLogAfter(const char *what, u32 device) {
  const native::Device d = native::DeviceAt(device);
  if (!d)
    return;
  const auto f = [&](u32 o) { return std::bit_cast<float>(d.W(o)); };
  const u32 tl = d.W(native::off::WindowScissorTL),
            br = d.W(native::off::WindowScissorBR);
  RGPU_INFO("[vplog]   after {}: viewport {} {} {} {} | scissor rect {} {} {} "
            "{} test {} | window {},{} - {},{} | "
            "vport x {} + {} y {} + {}",
            what, f(0x3260), f(0x3264), f(0x3268), f(0x326C), i32(d.W(0x327C)),
            i32(d.W(0x3280)), i32(d.W(0x3284)), i32(d.W(0x3288)), d.W(0x2F80),
            tl & 0x7FFF, (tl >> 16) & 0x7FFF, br & 0x7FFF, (br >> 16) & 0x7FFF,
            f(0x2908), f(0x290C), f(0x2910), f(0x2914));
}

template <u32 State> void SetRenderStateHook(u32 device, u32 value) {
  native::SetRenderState(native::DeviceAt(device), State, value);
}

template <u32 State>
void SetSamplerStateHook(u32 device, u32 sampler, u32 value) {
  native::SetSamplerState(native::DeviceAt(device), sampler, State, value);
}

template <u32 State> u32 GetRenderStateHook(u32 device) {
  return native::GetRenderState(native::DeviceAt(device), State);
}

template <u32 State> u32 GetSamplerStateHook(u32 device, u32 sampler) {
  return native::GetSamplerState(native::DeviceAt(device), sampler, State);
}

// The device's AddRef of a resource it hands out (D3DResource_AddRef,
// resource.cpp).
u32 AddRefResource(u32 resource) { return native::AddRefResource(resource); }

// D3DSurface *GetRenderTarget(D3DDevice*, DWORD Index) [0x82636ED0]
u32 D3DDevice_GetRenderTarget_hook(u32 device, u32 index) {
  const native::Device d = native::DeviceAt(device);
  const u32 surface =
      d && index < 4 ? d.W(native::off::RenderTargets + index * 4) : 0;
  if (surface)
    AddRefResource(surface);
  return surface;
}

// D3DSurface *GetDepthStencilSurface(D3DDevice*) [0x82636F10]
u32 D3DDevice_GetDepthStencilSurface_hook(u32 device) {
  const native::Device d = native::DeviceAt(device);
  const u32 surface = d ? d.W(native::off::DepthStencil) : 0;
  if (surface)
    AddRefResource(surface);
  return surface;
}

// D3DVertexBuffer *GetStreamSource(D3DDevice*, UINT StreamNumber,
//     UINT *pOffsetInBytes, UINT *pStride) [0x82636E40]: the offset is the
// stream's fetch constant address less the buffer's.
u32 D3DDevice_GetStreamSource_hook(u32 device, u32 stream, mapped_u32 offset,
                                   mapped_u32 stride) {
  const native::Device d = native::DeviceAt(device);
  if (!d || stream >= 16)
    return 0;
  const u32 buffer = d.W(native::off::StreamSources + stream * 4);
  u32 bytes = 0;
  if (buffer) {
    const u32 fetch = d.W(native::off::TextureFetch + (95 - stream) * 8);
    bytes = fetch - native::GpuAddress(GuestPtr<const be_u32>(buffer)[6]);
    AddRefResource(buffer);
  }
  if (offset)
    *offset = bytes;
  if (stride)
    *stride = u32(d.B(native::off::StreamStrides + stream)) << 2;
  return buffer;
}

// void D3DDevice_GetViewport(D3DDevice*, D3DVIEWPORT9*) [0x82244B18]
void D3DDevice_GetViewport_hook(u32 device, mapped_u32 viewport) {
  const native::Device d = native::DeviceAt(device);
  if (!d || !viewport)
    return;
  for (u32 i = 0; i < 4; ++i) // fctidz, the low word
    viewport[i] = u32(native::TruncateToI64(d.F(0x3260 + i * 4)));
  viewport[4] = d.W(0x3270);
  viewport[5] = d.W(0x3274);
}

// void D3DDevice_SetClipPlane(D3DDevice*, DWORD Index, const float *pPlane)
// [0x826370E8]
void D3DDevice_SetClipPlane_hook(u32 device, u32 index, mapped_u32 plane) {
  native::Device d = native::DeviceAt(device);
  if (!d || !plane || index >= 6)
    return;
  for (u32 i = 0; i < 4; ++i)
    d.SetW(0x2820 + index * 16 + i * 4, plane[i]);
  d.Dirty(4, u64(1) << (54 - index));
}

// void D3DDevice_SetVertexFetchConstant(D3DDevice*, UINT VertexFetchRegister,
//     D3DVertexBuffer*, UINT Offset) [0x82637138]: a vertex fetch slot of the
// 3 in a fetch constant, made a vertex fetch constant first.
void D3DDevice_SetVertexFetchConstant_hook(u32 device, u32 reg,
                                           u32 vertex_buffer, u32 offset) {
  native::Device d = native::DeviceAt(device);
  const auto *vb =
      vertex_buffer ? GuestPtr<const be_u32>(vertex_buffer) : nullptr;
  if (!d || !vb || reg > 0x5F)
    return;
  const u32 slot = (0x5F - reg) / 3;
  const u32 part = (0x5F - reg) - slot * 3;
  const u32 constant = native::off::TextureFetch + slot * 24;
  const u32 type = d.W(constant) & 3;
  if (type == 0 || type == 2)
    std::memset(d.bytes + constant, 0, 24);
  d.TouchRange(constant, 24); // banjo-nx (2026-10-26, banjo_renut_tags)
  d.SetW(constant, native::Insert(d.W(constant), 1, 0, 2));
  d.Dirty(3, u64(1) << (31 - slot));
  d.SetW(constant + part * 8, native::GpuAddress(u32(vb[6]) + offset));
  d.SetW(constant + part * 8 + 4,
         native::Insert(u32(vb[7]) - offset, 1, 28, 2));
}

// The boolean and integer shader constants (D3DDevice_Set{Vertex,Pixel}
// ShaderConstant{B,I}): bits from 0x2780 (vertex) / 0x2790 (pixel), a word
// of x, y, z bytes each from 0x27A0 / 0x27E0.
void SetShaderConstantsB(u32 device, u32 base, u32 start, mapped_u32 data,
                         u32 count) {
  native::Device d = native::DeviceAt(device);
  if (!d || !data)
    return;
  for (u32 i = 0; i < count; ++i, ++start) {
    const u32 word = base + (start >> 5) * 4;
    const u32 bit = 1u << (start & 31);
    d.SetW(word, (d.W(word) & ~bit) | ((u32(data[i]) & 1) << (start & 31)));
  }
  d.Dirty(4, u64(1) << 56);
}

void SetShaderConstantsI(u32 device, u32 base, u32 start, mapped_u32 data,
                         u32 count) {
  native::Device d = native::DeviceAt(device);
  if (!d || !data)
    return;
  for (u32 i = 0; i < count; ++i) {
    const u32 x = u32(data[i * 4]) & 0xFF, y = u32(data[i * 4 + 1]) & 0xFF;
    const u32 z = u32(data[i * 4 + 2]) & 0xFF;
    d.SetW(base + (start + i) * 4, (z << 16) | (y << 8) | x);
  }
  d.Dirty(4, u64(1) << 56);
}

// void D3DDevice_SetVertexShaderConstantB(D3DDevice*, UINT StartRegister,
//     const BOOL*, UINT BoolCount) [0x821F0B40], and the others alike.
void D3DDevice_SetVertexShaderConstantB_hook(u32 device, u32 start,
                                             mapped_u32 data, u32 count) {
  SetShaderConstantsB(device, 0x2780, start, data, count);
}
void D3DDevice_SetPixelShaderConstantB_hook(u32 device, u32 start,
                                            mapped_u32 data, u32 count) {
  SetShaderConstantsB(device, 0x2790, start, data, count);
}
void D3DDevice_SetVertexShaderConstantI_hook(u32 device, u32 start,
                                             mapped_u32 data, u32 count) {
  SetShaderConstantsI(device, 0x27A0, start, data, count);
}
void D3DDevice_SetPixelShaderConstantI_hook(u32 device, u32 start,
                                            mapped_u32 data, u32 count) {
  SetShaderConstantsI(device, 0x27E0, start, data, count);
}

// void D3DDevice_SetBlendState(D3DDevice*, DWORD RenderTargetIndex,
// D3DBLENDSTATE State) [0x82095E68]
void D3DDevice_SetBlendState_hook(u32 device_va, u32 rt_index, u32 state) {
  native::Device d = native::DeviceAt(device_va);
  if (!d || rt_index > 3)
    return;
  const u32 idx = rt_index == 0 ? 0 : rt_index + 7;
  d.SetW(native::off::BlendControl0 + idx * 4, state);
  d.Dirty(2, (u64(1) << (10 - idx)) | u64(0x20000));
}

// float4* D3DDevice_GpuBeginShaderConstantF4(D3DDevice*, DWORD Stage, UINT
// StartRegister, UINT Vector4fCount) [0x82097E18]
u32 D3DDevice_GpuBeginShaderConstantF4_hook(u32 device_va, u32 stage,
                                            u32 start_reg, u32 count) {
  native::Device d = native::DeviceAt(device_va);
  if (!d)
    return 0;
  const u32 reg = (start_reg - (stage << 8)) & 0x1FFu;
  constexpr u32 kVertexShaderF = u32(offsetof(d3d::Device, m_Constants) +
                                     offsetof(d3d::Constants, VertexShaderF));
  const u32 max_count = 256u - (reg & 0xFFu);
  const u32 clamped = count < max_count ? count : max_count;
  const u32 word_idx = (reg >> 8) & 1u;
  u64 dirty = 0;
  for (u32 i = 0; i < clamped; ++i) {
    const u32 group = ((reg + i) & 0xFFu) >> 2;
    dirty |= u64(1) << (63 - group);
  }
  if (dirty)
    d.Dirty(word_idx, dirty);
  return device_va + kVertexShaderF + reg * 16u;
}

// void D3DDevice_EndIndexedVertices(D3DDevice*) [0x8263ED90]: the inline end
// of BeginIndexedVertices, back to the ring pointer it saved.
void D3DDevice_EndIndexedVertices_hook(u32 device) {
  native::Device d = native::DeviceAt(device);
  if (d)
    d.SetW(native::off::Ring, d.W(0x3594));
}

// void D3DDevice_SetTexture(D3DDevice*, DWORD Sampler, D3DBaseTexture*,
//     UINT64 PendingMask3) [0x821FE558]; the mask is the sampler's fetch
// constant bit, which the port derives from Sampler.
void D3DDevice_SetTexture_hook(u32 device, u32 sampler, u32 texture) {
  native::SetTexture(native::DeviceAt(device), sampler, texture);
}

// void D3DDevice_SetStreamSource(D3DDevice*, UINT StreamNumber,
// D3DVertexBuffer*,
//     UINT OffsetInBytes, UINT Stride, UINT64 PendingMask3) [0x821F9438]
void D3DDevice_SetStreamSource_hook(u32 device, u32 stream, u32 vertex_buffer,
                                    u32 offset, u32 stride) {
  native::SetStreamSource(native::DeviceAt(device), stream, vertex_buffer,
                          offset, stride);
}

// void D3DDevice_SetIndices(D3DDevice*, D3DIndexBuffer*) [0x821DE438]
void D3DDevice_SetIndices_hook(u32 device, u32 index_buffer) {
  native::SetIndices(native::DeviceAt(device), index_buffer);
}

// void D3DDevice_SetVertexDeclaration(D3DDevice*, D3DVertexDeclaration*)
// [0x821D5060]
void D3DDevice_SetVertexDeclaration_hook(u32 device, u32 declaration) {
  native::SetVertexDeclaration(native::DeviceAt(device), declaration);
}

// void D3DDevice_SetViewport(D3DDevice*, const D3DVIEWPORT9*) [0x821F2090]
void D3DDevice_SetViewport_hook(u32 device, u32 viewport) {
  static const bool vplog = REXCVAR_GET(katamari_diag_viewport_log_s) > 0;
  const auto *v = vplog ? GuestPtr<const be_u32>(viewport) : nullptr;
  if (v && ViewportLogOn(u32(v[2]) <= 300 || u32(v[3]) <= 300)) [[unlikely]] {
    RGPU_INFO("[vplog] SetViewport(struct {:08X}): {} {} {} {} z {} {}",
              viewport, u32(v[0]), u32(v[1]), u32(v[2]), u32(v[3]),
              std::bit_cast<float>(u32(v[4])), std::bit_cast<float>(u32(v[5])));
    native::SetViewport(native::DeviceAt(device), viewport);
    ViewportLogAfter("SetViewport", device);
    return;
  }
  native::SetViewport(native::DeviceAt(device), viewport);
}

// void D3D::SetViewport(D3DDevice*, float X, float Y, float Width, float
// Height,
//     float MinZ, float MaxZ) [0x821F2110]
void D3D_SetViewport_hook(u32 device, float x, float y, float width,
                          float height, float min_z, float max_z) {
  static const bool vplog = REXCVAR_GET(katamari_diag_viewport_log_s) > 0;
  if (vplog && ViewportLogOn(width <= 300.0f || height <= 300.0f))
      [[unlikely]] {
    RGPU_INFO("[vplog] D3D::SetViewport(floats): {} {} {} {} z {} {}", x, y,
              width, height, min_z, max_z);
    native::SetViewport(native::DeviceAt(device), x, y, width, height, min_z,
                        max_z);
    ViewportLogAfter("D3D::SetViewport", device);
    return;
  }
  native::SetViewport(native::DeviceAt(device), x, y, width, height, min_z,
                      max_z);
}

// void D3DDevice_SetScissorRect(D3DDevice*, const RECT*) [0x821F2368]
void D3DDevice_SetScissorRect_hook(u32 device, mapped_u32 rect) {
  if (!rect)
    return;
  static const bool vplog = REXCVAR_GET(katamari_diag_viewport_log_s) > 0;
  const bool log =
      vplog &&
      ViewportLogOn(!(u32(rect[0]) == 0 && u32(rect[1]) == 0 &&
                      ((u32(rect[2]) == 65535 && u32(rect[3]) == 65535) ||
                       (u32(rect[2]) == 1280 && u32(rect[3]) == 720))));
  if (log) [[unlikely]]
    RGPU_INFO("[vplog] SetScissorRect: {} {} {} {}", i32(u32(rect[0])),
              i32(u32(rect[1])), i32(u32(rect[2])), i32(u32(rect[3])));
  native::SetScissorRect(native::DeviceAt(device), i32(u32(rect[0])),
                         i32(u32(rect[1])), i32(u32(rect[2])),
                         i32(u32(rect[3])));
  if (log) [[unlikely]]
    ViewportLogAfter("SetScissorRect", device);
}

// void D3D::SetSurfaceClip(CDevice*, int, int, int, int) [0x821F2460]: the
// window scissor and per-tile clip packets, nothing else.
void D3D_SetSurfaceClip_hook(u32 /*device*/, u32, u32, u32, u32) {}

// void D3DDevice_SetRenderTarget(D3DDevice*, DWORD Index, D3DSurface*)
// [0x82248BD0]
void D3DDevice_SetRenderTarget_hook(u32 device, u32 index, u32 surface) {
  NoteSurfaceHeader(surface); // blur-nx (2026-11-10, port 76; its key 215:
                              // blur_renut_stack_surface_headers)
  native::SetRenderTarget(native::DeviceAt(device), index, surface);
}

// void D3DDevice_SetDepthStencilSurface(D3DDevice*, D3DSurface*) [0x82248FB0]
void D3DDevice_SetDepthStencilSurface_hook(u32 device, u32 surface) {
  NoteSurfaceHeader(surface); // blur-nx (2026-11-10, port 76; its key 215:
                              // blur_renut_stack_surface_headers)
  native::SetDepthStencilSurface(native::DeviceAt(device), surface);
}

// void D3D::SetSurfaceInfo(CDevice*, D3DSurface*) [0x82248F20]
void D3D_SetSurfaceInfo_hook(u32 device, u32 surface) {
  NoteSurfaceHeader(surface);
  native::SetSurfaceInfo(native::DeviceAt(device), surface);
}

// void D3DDevice_SetPredication(D3DDevice*, DWORD PredicationMask) [0x821F9A48]
void D3DDevice_SetPredication_hook(u32 device, u32 mask) {
  native::SetPredication(native::DeviceAt(device), mask);
}

// void D3DDevice_SetCommandBufferPredication(D3DDevice*, DWORD TilePredication,
//     DWORD RunPredication) [0x826411C0]
void D3DDevice_SetCommandBufferPredication_hook(u32 device,
                                                u32 tile_predication,
                                                u32 run_predication) {
  native::SetCommandBufferPredication(native::DeviceAt(device),
                                      tile_predication, run_predication);
}

// void D3DDevice_SetShaderGPRAllocation(D3DDevice*, DWORD Flags,
//     DWORD VertexShaderCount, DWORD PixelShaderCount) [0x821EFD38]
void D3DDevice_SetShaderGPRAllocation_hook(u32 device, u32 flags,
                                           u32 vertex_count, u32 pixel_count) {
  native::SetShaderGPRAllocation(native::DeviceAt(device), flags, vertex_count,
                                 pixel_count);
}

// void D3D::CleanupGprAllocationSetup(CDevice*) [0x82637208]
void D3D_CleanupGprAllocationSetup_hook(u32 device) {
  native::CleanupGprAllocationSetup(native::DeviceAt(device));
}

// void D3DDevice_SetScreenExtentQueryMode(D3DDevice*, D3DSCREENEXTENTQUERYMODE)
// [0x826414C0]
void D3DDevice_SetScreenExtentQueryMode_hook(u32 device, u32 mode) {
  native::SetScreenExtentQueryMode(native::DeviceAt(device), mode);
}

// void D3DDevice_UnsetAll(D3DDevice*) [0x82634C10]
void D3DDevice_UnsetAll_hook(u32 device) {
  native::UnsetAll(native::DeviceAt(device));
}

// void D3D::ResetAllState(CDevice*, BOOL) [0x82255C98]
void D3D_ResetAllState_hook(u32 device, u32 /*skip_packets*/) {
  native::ResetAllState(native::DeviceAt(device));
}

// void D3D::InvalidateConstants(D3DDevice*) [0x82634B90]
void D3D_InvalidateConstants_hook(u32 device) {
  native::InvalidateConstants(native::DeviceAt(device));
}

// void D3DDevice_BlockUntilIdle(D3DDevice*) [0x82640010] (IDA: the second
// D3D::InvalidateConstants): waits for the device's current fence (N&B calls
// it before releasing a device).
void D3DDevice_BlockUntilIdle_hook(u32 device) {
  native::InvalidateConstantsAndWait(native::DeviceAt(device));
}

} // namespace

// blur-nx (2026-11-10/11, port 76; its key 213: blur_renut_occlusion_queries):
// D3DQuery_GetData's answer. Renut runs no GPU packets, so the counts an
// occlusion query waits for never come: under Renut, Issue(END) leaves the
// sample blocks as they were (zeros, then whatever the memory held) and GetData
// said "not ready" to every query for ever, so whatever a game hides by a query
// was never drawn (Blur's light glows, the tail lights' red glow).
// AnswerOcclusionQuery, called before the game's own GetData runs, writes into
// every block of an issued occlusion query what the reference's GPU writes at
// the ZPASS event (the SDK's command_processor.cpp,
// ExecutePacketType3_EVENT_WRITE_ZPD): the block zeroed, Total_A and ZPass_A =
// 1000 samples passed (little-endian, as the GPU writes them), and clears the
// issue's fence word, which GetData compares with the GPU's read pointer: the
// counts are in. The query object as XDK 2.0.11164's GetData reads it (blur-nx,
// sub_8224CD70; D3DQuery_Issue is sub_8224CAE8, the two functions holding the
// 0xFFFFFEED sentinel): type 9 (occlusion) at +4, issued (bit 0x40) in the byte
// at +20, the fence at +24, up to 30 sample-block pointers from +28 and their
// number at +148, 64-byte blocks (END counts at +0, BEGIN at +32). A game at
// another XDK checks its own GetData against this before it registers it. Not
// hooked in the base: Beautiful Katamari's XDK 2.0.5632 image links no
// D3DQuery_Issue / GetData (no instruction or data word of it holds
// 0xFFFFFEED). A game whose image has GetData adds
// RENUT_D3DQUERY_GETDATA_HOOK(sub_<address>) to the hook list below (or calls
// AnswerOcclusionQuery from a GetData hook of its own), and runs post-codegen
// again (tools/post_codegen.py: direct_calls.py --redo) so GetData's callers go
// through the hooked entry.
namespace renut::gpu::native {
namespace {
constexpr u32 kQueryFakeSamples =
    1000; // the SDK's query_occlusion_fake_sample_count
u32 QueryBe(const u8 *p) {
  return u32(p[0]) << 24 | u32(p[1]) << 16 | u32(p[2]) << 8 | u32(p[3]);
}
void QueryLe(u8 *p, u32 v) {
  p[0] = u8(v);
  p[1] = u8(v >> 8);
  p[2] = u8(v >> 16);
  p[3] = u8(v >> 24);
}
} // namespace

// blur-nx (2026-11-11, port 76; its key 213): a query block's physical address
// as the game's GetData forms it from a pointer at query +28: (p & 0x1FFFFFFF)
// + (((p >> 20) + 0x200) & 0x1000), read through the 0xC0000000 mapping. A
// pointer in the 0xE0000000 range (Blur's blocks: E6D8DFC0) is a page further
// on (the console's 4 KB offset of that range). Answers written at the
// pointer's own page were never read: GetData read the sentinel there and said
// not ready.
u32 QueryBlockPhysical(u32 p) {
  return (p & 0x1FFFFFFFu) + ((((p >> 20) + 0x200u) & 0x1000u));
}

bool AnswerOcclusionQuery(u32 query) {
  if (!banjo::renut_gpu::OcclusionQueriesOn())
    return false;
  u8 *q = GuestPtr<u8>(query);
  if (!q || QueryBe(q + 4) != 9 || !(q[20] & 0x40))
    return false;
  const u32 blocks = std::min<u32>(QueryBe(q + 148), 30);
  bool answered = false;
  for (u32 i = 0; i < blocks; ++i) {
    const u32 pointer = QueryBe(q + 28 + 4 * i);
    if (!pointer)
      continue;
    // Every issued query, not only blocks holding the sentinel (under Renut
    // they hold zeros or leftover memory): the reference's answer for every
    // query is 1000 passed.
    u8 *block = GuestPhysicalPtr<u8>(QueryBlockPhysical(pointer));
    std::memset(block, 0, 64);
    QueryLe(block + 0, kQueryFakeSamples);  // Total_A
    QueryLe(block + 16, kQueryFakeSamples); // ZPass_A
    answered = true;
  }
  if (answered) {
    std::memset(q + 24, 0, 4);
    static uint32_t logged = 0;
    if (logged++ < 4)
      RGPU_INFO("[renut] occlusion query {:08X}: {} block(s) answered with {} "
                "samples passed, as the reference's GPU "
                "does (blur_renut_occlusion_queries)",
                query, blocks, kQueryFakeSamples);
  }
  return answered;
}
} // namespace renut::gpu::native

// blur-nx (2026-11-10/11, port 76; its key 213): D3DQuery_GetData(query, data,
// size, flags) at the game's own address: the answer above, then the game's
// GetData (its __imp__), whose result the game gets. Under the emulated
// renderer the game's GetData alone (BANJO_RENUT_HOOK). One line in the hook
// list: RENUT_D3DQUERY_GETDATA_HOOK(sub_8224CD70); (blur-nx's address; the base
// registers none, see AnswerOcclusionQuery).
#define RENUT_D3DQUERY_GETDATA_HOOK_I(subroutine)                              \
  REX_IMPORT(__imp__##subroutine, renut_query_get_data_original_##subroutine,  \
             u32(u32, u32, u32, u32));                                         \
  static u32 renut_query_get_data_##subroutine(u32 query, u32 data, u32 size,  \
                                               u32 flags) {                    \
    ::renut::gpu::native::AnswerOcclusionQuery(query);                         \
    return renut_query_get_data_original_##subroutine(query, data, size,       \
                                                      flags);                  \
  }                                                                            \
  BANJO_RENUT_HOOK(subroutine, renut_query_get_data_##subroutine)
#define RENUT_D3DQUERY_GETDATA_HOOK(subroutine)                                \
  RENUT_D3DQUERY_GETDATA_HOOK_I(subroutine)

// Render states, by their index in N&B's table (off_82E506F0).
RENUT_D3DQUERY_GETDATA_HOOK(sub_8209D9C8);
// Render states 10..100 setters
BANJO_RENUT_HOOK(sub_820936D0, SetRenderStateHook<10>);
BANJO_RENUT_HOOK(sub_82093740, SetRenderStateHook<11>);
BANJO_RENUT_HOOK(sub_82093710, SetRenderStateHook<12>);
BANJO_RENUT_HOOK(sub_82092FC8, SetRenderStateHook<13>);
BANJO_RENUT_HOOK(sub_82092F98, SetRenderStateHook<14>);
BANJO_RENUT_HOOK(sub_82093030, SetRenderStateHook<15>);
BANJO_RENUT_HOOK(sub_820933C0, SetRenderStateHook<16>);
BANJO_RENUT_HOOK(sub_820934E8, SetRenderStateHook<17>);
BANJO_RENUT_HOOK(sub_82093150, SetRenderStateHook<18>);
BANJO_RENUT_HOOK(sub_820931E0, SetRenderStateHook<19>);
BANJO_RENUT_HOOK(sub_820930C0, SetRenderStateHook<20>);
BANJO_RENUT_HOOK(sub_820932E0, SetRenderStateHook<21>);
BANJO_RENUT_HOOK(sub_82093350, SetRenderStateHook<22>);
BANJO_RENUT_HOOK(sub_82093270, SetRenderStateHook<23>);
BANJO_RENUT_HOOK(sub_82092FF8, SetRenderStateHook<24>);
BANJO_RENUT_HOOK(sub_82093458, SetRenderStateHook<25>);
BANJO_RENUT_HOOK(sub_820934B8, SetRenderStateHook<26>);
BANJO_RENUT_HOOK(sub_82093778, SetRenderStateHook<27>);
BANJO_RENUT_HOOK(sub_820937B8, SetRenderStateHook<28>);
BANJO_RENUT_HOOK(sub_82093820, SetRenderStateHook<29>);
BANJO_RENUT_HOOK(sub_82093858, SetRenderStateHook<30>);
BANJO_RENUT_HOOK(sub_82093890, SetRenderStateHook<31>);
BANJO_RENUT_HOOK(sub_820937F0, SetRenderStateHook<32>);
BANJO_RENUT_HOOK(sub_82093990, SetRenderStateHook<33>);
BANJO_RENUT_HOOK(sub_820939B0, SetRenderStateHook<34>);
BANJO_RENUT_HOOK(sub_820939D0, SetRenderStateHook<35>);
BANJO_RENUT_HOOK(sub_820938F0, SetRenderStateHook<36>);
BANJO_RENUT_HOOK(sub_82093928, SetRenderStateHook<37>);
BANJO_RENUT_HOOK(sub_82093960, SetRenderStateHook<38>);
BANJO_RENUT_HOOK(sub_820938C0, SetRenderStateHook<39>);
BANJO_RENUT_HOOK(sub_820939F0, SetRenderStateHook<40>);
BANJO_RENUT_HOOK(sub_82093A10, SetRenderStateHook<41>);
BANJO_RENUT_HOOK(sub_82093A30, SetRenderStateHook<42>);
BANJO_RENUT_HOOK(sub_82093A50, SetRenderStateHook<43>);
BANJO_RENUT_HOOK(sub_82093D98, SetRenderStateHook<44>);
BANJO_RENUT_HOOK(sub_82093DF8, SetRenderStateHook<45>);
BANJO_RENUT_HOOK(sub_82093D88, SetRenderStateHook<46>);
BANJO_RENUT_HOOK(sub_82093E50, SetRenderStateHook<47>);
BANJO_RENUT_HOOK(sub_82093C38, SetRenderStateHook<48>);
BANJO_RENUT_HOOK(sub_82093C68, SetRenderStateHook<49>);
BANJO_RENUT_HOOK(sub_82093AA8, SetRenderStateHook<50>);
BANJO_RENUT_HOOK(sub_82093AC0, SetRenderStateHook<51>);
BANJO_RENUT_HOOK(sub_82093B88, SetRenderStateHook<52>);
BANJO_RENUT_HOOK(sub_82093C88, SetRenderStateHook<53>);
BANJO_RENUT_HOOK(sub_82093CC8, SetRenderStateHook<54>);
BANJO_RENUT_HOOK(sub_82093D08, SetRenderStateHook<55>);
BANJO_RENUT_HOOK(sub_82093D48, SetRenderStateHook<56>);
BANJO_RENUT_HOOK(sub_82094528, SetRenderStateHook<57>);
BANJO_RENUT_HOOK(sub_820944B8, SetRenderStateHook<58>);
BANJO_RENUT_HOOK(sub_820944F0, SetRenderStateHook<59>);
BANJO_RENUT_HOOK(sub_82093EA8, SetRenderStateHook<60>);
BANJO_RENUT_HOOK(sub_82093EC8, SetRenderStateHook<61>);
BANJO_RENUT_HOOK(sub_82093EF0, SetRenderStateHook<62>);
BANJO_RENUT_HOOK(sub_82093F18, SetRenderStateHook<63>);
BANJO_RENUT_HOOK(sub_82093F40, SetRenderStateHook<64>);
BANJO_RENUT_HOOK(sub_82093F68, SetRenderStateHook<65>);
BANJO_RENUT_HOOK(sub_82093F90, SetRenderStateHook<66>);
BANJO_RENUT_HOOK(sub_82093FB8, SetRenderStateHook<67>);
BANJO_RENUT_HOOK(sub_82093FD8, SetRenderStateHook<68>);
BANJO_RENUT_HOOK(sub_82093FF8, SetRenderStateHook<69>);
BANJO_RENUT_HOOK(sub_82094020, SetRenderStateHook<70>);
BANJO_RENUT_HOOK(sub_82094048, SetRenderStateHook<71>);
BANJO_RENUT_HOOK(sub_82094070, SetRenderStateHook<72>);
BANJO_RENUT_HOOK(sub_82094098, SetRenderStateHook<73>);
BANJO_RENUT_HOOK(sub_820940C0, SetRenderStateHook<74>);
BANJO_RENUT_HOOK(sub_820940E8, SetRenderStateHook<75>);
BANJO_RENUT_HOOK(sub_82094208, SetRenderStateHook<76>);
BANJO_RENUT_HOOK(sub_82094258, SetRenderStateHook<77>);
BANJO_RENUT_HOOK(sub_820942F0, SetRenderStateHook<78>);
BANJO_RENUT_HOOK(sub_82094388, SetRenderStateHook<79>);
BANJO_RENUT_HOOK(sub_82094420, SetRenderStateHook<80>);
BANJO_RENUT_HOOK(sub_82094560, SetRenderStateHook<81>);
BANJO_RENUT_HOOK(sub_82094598, SetRenderStateHook<82>);
BANJO_RENUT_HOOK(sub_820945C8, SetRenderStateHook<83>);
BANJO_RENUT_HOOK(sub_820945F0, SetRenderStateHook<84>);
BANJO_RENUT_HOOK(sub_82094620, SetRenderStateHook<85>);
BANJO_RENUT_HOOK(sub_82094648, SetRenderStateHook<86>);
BANJO_RENUT_HOOK(sub_82094678, SetRenderStateHook<87>);
BANJO_RENUT_HOOK(sub_820946A8, SetRenderStateHook<88>);
BANJO_RENUT_HOOK(sub_820946D0, SetRenderStateHook<89>);
BANJO_RENUT_HOOK(sub_82094798, SetRenderStateHook<90>);
BANJO_RENUT_HOOK(sub_820947C8, SetRenderStateHook<91>);
BANJO_RENUT_HOOK(sub_820947F8, SetRenderStateHook<92>);
BANJO_RENUT_HOOK(sub_82094828, SetRenderStateHook<93>);
BANJO_RENUT_HOOK(sub_82094848, SetRenderStateHook<94>);
BANJO_RENUT_HOOK(sub_82094858, SetRenderStateHook<95>);
BANJO_RENUT_HOOK(sub_82094700, SetRenderStateHook<96>);
BANJO_RENUT_HOOK(sub_82094730, SetRenderStateHook<97>);
BANJO_RENUT_HOOK(sub_820935F0, SetRenderStateHook<98>);
BANJO_RENUT_HOOK(sub_82093628, SetRenderStateHook<99>);
BANJO_RENUT_HOOK(sub_820936A0, SetRenderStateHook<100>);

// Sampler states 0..19 setters
BANJO_RENUT_HOOK(sub_82094FF8, SetSamplerStateHook<0>);
BANJO_RENUT_HOOK(sub_82095048, SetSamplerStateHook<1>);
BANJO_RENUT_HOOK(sub_82095098, SetSamplerStateHook<2>);
BANJO_RENUT_HOOK(sub_82094F88, SetSamplerStateHook<3>);
BANJO_RENUT_HOOK(sub_82094A20, SetSamplerStateHook<4>);
BANJO_RENUT_HOOK(sub_82094878, SetSamplerStateHook<5>);
BANJO_RENUT_HOOK(sub_82094BC0, SetSamplerStateHook<6>);
BANJO_RENUT_HOOK(sub_82094DE0, SetSamplerStateHook<7>);
BANJO_RENUT_HOOK(sub_82094E88, SetSamplerStateHook<8>);
BANJO_RENUT_HOOK(sub_82094CC0, SetSamplerStateHook<9>);
BANJO_RENUT_HOOK(sub_82094B20, SetSamplerStateHook<10>);
BANJO_RENUT_HOOK(sub_82094978, SetSamplerStateHook<11>);
BANJO_RENUT_HOOK(sub_82094C18, SetSamplerStateHook<12>);
BANJO_RENUT_HOOK(sub_82094F08, SetSamplerStateHook<13>);
BANJO_RENUT_HOOK(sub_820950E8, SetSamplerStateHook<14>);
BANJO_RENUT_HOOK(sub_82094D38, SetSamplerStateHook<15>);
BANJO_RENUT_HOOK(sub_82095140, SetSamplerStateHook<16>);
BANJO_RENUT_HOOK(sub_82095198, SetSamplerStateHook<17>);
BANJO_RENUT_HOOK(sub_820951F0, SetSamplerStateHook<18>);
BANJO_RENUT_HOOK(sub_82095248, SetSamplerStateHook<19>);

// Core device state hooks (MW3 SP)
BANJO_RENUT_HOOK(sub_82097C88, D3DDevice_SetTexture_hook);
BANJO_RENUT_HOOK(sub_82095420, D3DDevice_SetStreamSource_hook);
BANJO_RENUT_HOOK(sub_820955C8, D3DDevice_SetIndices_hook);
BANJO_RENUT_HOOK(sub_82098C00, D3DDevice_SetVertexDeclaration_hook);
BANJO_RENUT_HOOK(sub_820953A0, D3DDevice_SetViewport_hook);
BANJO_RENUT_HOOK(sub_82092D38, D3D_SetViewport_hook);
BANJO_RENUT_HOOK(sub_820952A8, D3DDevice_SetScissorRect_hook);
BANJO_RENUT_HOOK(sub_82092A48, D3D_SetSurfaceClip_hook);
BANJO_RENUT_HOOK(sub_82095658, D3DDevice_SetRenderTarget_hook);
BANJO_RENUT_HOOK(sub_82095660, D3DDevice_SetRenderTarget_hook);
BANJO_RENUT_HOOK(sub_820959F0, D3DDevice_SetDepthStencilSurface_hook);
BANJO_RENUT_HOOK(sub_820929B8, D3D_SetSurfaceInfo_hook);
BANJO_RENUT_HOOK(sub_820A7840, D3DDevice_SetPredication_hook);
BANJO_RENUT_HOOK(sub_82098DC0, D3DDevice_SetShaderGPRAllocation_hook);
BANJO_RENUT_HOOK(sub_8209DE18, D3DDevice_SetScreenExtentQueryMode_hook);
BANJO_RENUT_HOOK(sub_82090770, D3DDevice_UnsetAll_hook);
BANJO_RENUT_HOOK(sub_820A5368, D3D_ResetAllState_hook);
BANJO_RENUT_HOOK(sub_8209CDA0, D3DDevice_BlockUntilIdle_hook);
BANJO_RENUT_HOOK(sub_82095540, D3DDevice_GetStreamSource_hook);
BANJO_RENUT_HOOK(sub_82095E68, D3DDevice_SetBlendState_hook);
BANJO_RENUT_HOOK(sub_82097E18, D3DDevice_GpuBeginShaderConstantF4_hook);
BANJO_RENUT_HOOK(sub_820906D8, D3D_InvalidateConstants_hook);

// Unused/unhooked helpers kept to satisfy -Wunused-function without referencing
// stale addresses
namespace {
[[maybe_unused]] const void *const kUnusedStateHooks[] = {
    (const void *)&D3DDevice_GetRenderTarget_hook,
    (const void *)&D3DDevice_GetDepthStencilSurface_hook,
    (const void *)&D3DDevice_GetViewport_hook,
    (const void *)&D3DDevice_SetClipPlane_hook,
    (const void *)&D3DDevice_SetVertexShaderConstantB_hook,
    (const void *)&D3DDevice_SetPixelShaderConstantB_hook,
    (const void *)&D3DDevice_SetVertexShaderConstantI_hook,
    (const void *)&D3DDevice_SetPixelShaderConstantI_hook,
    (const void *)&D3DDevice_SetVertexFetchConstant_hook,
    (const void *)&D3D_CleanupGprAllocationSetup_hook,
    (const void *)&D3DDevice_EndIndexedVertices_hook,
    (const void *)&D3DDevice_SetCommandBufferPredication_hook,
};
} // namespace

// Render states 10..100 getters
BANJO_RENUT_HOOK(sub_82093708, GetRenderStateHook<10>);
BANJO_RENUT_HOOK(sub_82093768, GetRenderStateHook<11>);
BANJO_RENUT_HOOK(sub_82093730, GetRenderStateHook<12>);
BANJO_RENUT_HOOK(sub_82092FE8, GetRenderStateHook<13>);
BANJO_RENUT_HOOK(sub_82092FB8, GetRenderStateHook<14>);
BANJO_RENUT_HOOK(sub_820930B0, GetRenderStateHook<15>);
BANJO_RENUT_HOOK(sub_82093448, GetRenderStateHook<16>);
BANJO_RENUT_HOOK(sub_82093580, GetRenderStateHook<17>);
BANJO_RENUT_HOOK(sub_820931D0, GetRenderStateHook<18>);
BANJO_RENUT_HOOK(sub_82093260, GetRenderStateHook<19>);
BANJO_RENUT_HOOK(sub_82093140, GetRenderStateHook<20>);
BANJO_RENUT_HOOK(sub_82093340, GetRenderStateHook<21>);
BANJO_RENUT_HOOK(sub_820933B0, GetRenderStateHook<22>);
BANJO_RENUT_HOOK(sub_820932D0, GetRenderStateHook<23>);
BANJO_RENUT_HOOK(sub_82093020, GetRenderStateHook<24>);
BANJO_RENUT_HOOK(sub_82093490, GetRenderStateHook<25>);
BANJO_RENUT_HOOK(sub_820934D8, GetRenderStateHook<26>);
BANJO_RENUT_HOOK(sub_820937B0, GetRenderStateHook<27>);
BANJO_RENUT_HOOK(sub_820937E0, GetRenderStateHook<28>);
BANJO_RENUT_HOOK(sub_82093848, GetRenderStateHook<29>);
BANJO_RENUT_HOOK(sub_82093880, GetRenderStateHook<30>);
BANJO_RENUT_HOOK(sub_820938B0, GetRenderStateHook<31>);
BANJO_RENUT_HOOK(sub_82093810, GetRenderStateHook<32>);
BANJO_RENUT_HOOK(sub_820939A8, GetRenderStateHook<33>);
BANJO_RENUT_HOOK(sub_820939C8, GetRenderStateHook<34>);
BANJO_RENUT_HOOK(sub_820939E8, GetRenderStateHook<35>);
BANJO_RENUT_HOOK(sub_82093918, GetRenderStateHook<36>);
BANJO_RENUT_HOOK(sub_82093950, GetRenderStateHook<37>);
BANJO_RENUT_HOOK(sub_82093980, GetRenderStateHook<38>);
BANJO_RENUT_HOOK(sub_820938E0, GetRenderStateHook<39>);
BANJO_RENUT_HOOK(sub_82093A08, GetRenderStateHook<40>);
BANJO_RENUT_HOOK(sub_82093A28, GetRenderStateHook<41>);
BANJO_RENUT_HOOK(sub_82093A48, GetRenderStateHook<42>);
BANJO_RENUT_HOOK(sub_82093A98, GetRenderStateHook<43>);
BANJO_RENUT_HOOK(sub_82093DE8, GetRenderStateHook<44>);
BANJO_RENUT_HOOK(sub_82093E40, GetRenderStateHook<45>);
BANJO_RENUT_HOOK(sub_82093D90, GetRenderStateHook<46>);
BANJO_RENUT_HOOK(sub_82093E98, GetRenderStateHook<47>);
BANJO_RENUT_HOOK(sub_82093C58, GetRenderStateHook<48>);
BANJO_RENUT_HOOK(sub_82093C80, GetRenderStateHook<49>);
BANJO_RENUT_HOOK(sub_82093AB8, GetRenderStateHook<50>);
BANJO_RENUT_HOOK(sub_82093B68, GetRenderStateHook<51>);
BANJO_RENUT_HOOK(sub_82093C28, GetRenderStateHook<52>);
BANJO_RENUT_HOOK(sub_82093CC0, GetRenderStateHook<53>);
BANJO_RENUT_HOOK(sub_82093D00, GetRenderStateHook<54>);
BANJO_RENUT_HOOK(sub_82093D40, GetRenderStateHook<55>);
BANJO_RENUT_HOOK(sub_82093D80, GetRenderStateHook<56>);
BANJO_RENUT_HOOK(sub_82094550, GetRenderStateHook<57>);
BANJO_RENUT_HOOK(sub_820944E0, GetRenderStateHook<58>);
BANJO_RENUT_HOOK(sub_82094518, GetRenderStateHook<59>);
BANJO_RENUT_HOOK(sub_82094108, GetRenderStateHook<60>);
BANJO_RENUT_HOOK(sub_82094118, GetRenderStateHook<61>);
BANJO_RENUT_HOOK(sub_82094128, GetRenderStateHook<62>);
BANJO_RENUT_HOOK(sub_82094138, GetRenderStateHook<63>);
BANJO_RENUT_HOOK(sub_82094148, GetRenderStateHook<64>);
BANJO_RENUT_HOOK(sub_82094158, GetRenderStateHook<65>);
BANJO_RENUT_HOOK(sub_82094168, GetRenderStateHook<66>);
BANJO_RENUT_HOOK(sub_82094178, GetRenderStateHook<67>);
BANJO_RENUT_HOOK(sub_82094188, GetRenderStateHook<68>);
BANJO_RENUT_HOOK(sub_82094198, GetRenderStateHook<69>);
BANJO_RENUT_HOOK(sub_820941A8, GetRenderStateHook<70>);
BANJO_RENUT_HOOK(sub_820941B8, GetRenderStateHook<71>);
BANJO_RENUT_HOOK(sub_820941C8, GetRenderStateHook<72>);
BANJO_RENUT_HOOK(sub_820941D8, GetRenderStateHook<73>);
BANJO_RENUT_HOOK(sub_820941E8, GetRenderStateHook<74>);
BANJO_RENUT_HOOK(sub_820941F8, GetRenderStateHook<75>);
BANJO_RENUT_HOOK(sub_82094248, GetRenderStateHook<76>);
BANJO_RENUT_HOOK(sub_820942E8, GetRenderStateHook<77>);
BANJO_RENUT_HOOK(sub_82094380, GetRenderStateHook<78>);
BANJO_RENUT_HOOK(sub_82094418, GetRenderStateHook<79>);
BANJO_RENUT_HOOK(sub_820944B0, GetRenderStateHook<80>);
BANJO_RENUT_HOOK(sub_82094588, GetRenderStateHook<81>);
BANJO_RENUT_HOOK(sub_820945B8, GetRenderStateHook<82>);
BANJO_RENUT_HOOK(sub_820945E8, GetRenderStateHook<83>);
BANJO_RENUT_HOOK(sub_82094610, GetRenderStateHook<84>);
BANJO_RENUT_HOOK(sub_82094640, GetRenderStateHook<85>);
BANJO_RENUT_HOOK(sub_82094670, GetRenderStateHook<86>);
BANJO_RENUT_HOOK(sub_820946A0, GetRenderStateHook<87>);
BANJO_RENUT_HOOK(sub_820946C8, GetRenderStateHook<88>);
BANJO_RENUT_HOOK(sub_820946F8, GetRenderStateHook<89>);
BANJO_RENUT_HOOK(sub_820947B8, GetRenderStateHook<90>);
BANJO_RENUT_HOOK(sub_820947E8, GetRenderStateHook<91>);
BANJO_RENUT_HOOK(sub_82094818, GetRenderStateHook<92>);
BANJO_RENUT_HOOK(sub_82094840, GetRenderStateHook<93>);
BANJO_RENUT_HOOK(sub_82094850, GetRenderStateHook<94>);
BANJO_RENUT_HOOK(sub_82094868, GetRenderStateHook<95>);
BANJO_RENUT_HOOK(sub_82094720, GetRenderStateHook<96>);
BANJO_RENUT_HOOK(sub_82094788, GetRenderStateHook<97>);
BANJO_RENUT_HOOK(sub_82093618, GetRenderStateHook<98>);
BANJO_RENUT_HOOK(sub_82093668, GetRenderStateHook<99>);
BANJO_RENUT_HOOK(sub_820936C0, GetRenderStateHook<100>);

// Sampler states 0..19 getters
BANJO_RENUT_HOOK(sub_82095030, GetSamplerStateHook<0>);
BANJO_RENUT_HOOK(sub_82095080, GetSamplerStateHook<1>);
BANJO_RENUT_HOOK(sub_820950D0, GetSamplerStateHook<2>);
BANJO_RENUT_HOOK(sub_82094FD0, GetSamplerStateHook<3>);
BANJO_RENUT_HOOK(sub_82094AE8, GetSamplerStateHook<4>);
BANJO_RENUT_HOOK(sub_82094940, GetSamplerStateHook<5>);
BANJO_RENUT_HOOK(sub_82094C00, GetSamplerStateHook<6>);
BANJO_RENUT_HOOK(sub_82094E40, GetSamplerStateHook<7>);
BANJO_RENUT_HOOK(sub_82094EF8, GetSamplerStateHook<8>);
BANJO_RENUT_HOOK(sub_82094D28, GetSamplerStateHook<9>);
BANJO_RENUT_HOOK(sub_82094BB0, GetSamplerStateHook<10>);
BANJO_RENUT_HOOK(sub_82094A10, GetSamplerStateHook<11>);
BANJO_RENUT_HOOK(sub_82094CB0, GetSamplerStateHook<12>);
BANJO_RENUT_HOOK(sub_82094F78, GetSamplerStateHook<13>);
BANJO_RENUT_HOOK(sub_82095128, GetSamplerStateHook<14>);
BANJO_RENUT_HOOK(sub_82094D98, GetSamplerStateHook<15>);
BANJO_RENUT_HOOK(sub_82095180, GetSamplerStateHook<16>);
BANJO_RENUT_HOOK(sub_820951D8, GetSamplerStateHook<17>);
BANJO_RENUT_HOOK(sub_82095230, GetSamplerStateHook<18>);
BANJO_RENUT_HOOK(sub_82095290, GetSamplerStateHook<19>);
