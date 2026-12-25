# Third-party notices

This port (`mw3-nx`, Call of Duty: Modern Warfare 3 for Nintendo Switch) is built on the work of other projects.
Their licenses apply to their code and to the parts of this repository derived from it. Port work and additions are by
[BanhMi93P](https://github.com/BanhMi93P), [ChanseyIsTheBest](https://github.com/ChanseyIsTheBest), and
[aks796](https://github.com/aks796) under the license of the folder they belong to (see below).

## Projects this port is derived from

| Project | Used for | License |
|---|---|---|
| [renut-nx](https://github.com/ChanseyIsTheBest/renut-nx) (banjo-nx: Banjo-Kazooie: Nuts & Bolts) by ChanseyIsTheBest | The tree this port started from: the SDK fork, the app, the tools, the renderer's adaptation, plume's deko3d back end, the shader passes | GPL-3.0 |
| [sa2-nx](https://github.com/ChanseyIsTheBest/sa2-nx), [futari-nx](https://github.com/ChanseyIsTheBest/futari-nx), Peggle 2's and Sonic & All-Stars Racing Transformed's ports by ChanseyIsTheBest | CPU rounds, built-in settings, release shader files, fixes | GPL-3.0 |
| [masseffect-nx](https://github.com/nebadasSwifty/masseffect-nx) by NebadasSwifty | The structure of `app/`, `app/src/me` | GPL-3.0 |
| [nfsmw-nx](https://github.com/StevensND/nfsmw-nx) by StevensND | The Horizon (Switch) layer of the SDK, the profiling and PGO method, scripts and the toolchain file | GPL-3.0; the SDK parts BSD-3-Clause |
| [NFSMW Recompiled](https://github.com/madelrandel-blip/NFSMW-Recompiled) by madelrandel-blip | The recompilation project the ports above started from | GPL-3.0 |
| [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk) by Tom Clay, with portions from [Xenia](https://xenia.jp) (Ben Vanik and the Xenia contributors) | `sdk/` | BSD-3-Clause (`sdk/LICENSE`) |
| [XenosRecomp](https://github.com/hedge-dev/XenosRecomp) by hedge-dev and contributors, with the changes of the ports above and this one | `shaders/`, `app/thirdparty/reblue-XenosRecomp` | MIT |
| [culdcept-nx](https://github.com/ChanseyIsTheBest/culdcept-nx) and [culdcept-nx-installer](https://github.com/ChanseyIsTheBest/culdcept-nx-installer) by ChanseyIsTheBest | The audio and movie re-encodes' method: NAME.xmo (`sdk/include/rex/filesystem/xmo.h`, `sdk/src/filesystem/xmo.cpp`), the XMA emulation's Opus frames (`sdk/src/audio/xma_context.cpp` DecodeXmoFrame, `sdk/src/audio/xmo_opus.*`), `tools/switch/nxvideo` (base port 259) | GPL-3.0 |
| rr6-nx and rr6-nx-installer (Ridge Racer 6's Switch port), sasrt-nx (Sonic & All-Stars Racing Transformed's) | The LZ4 / ZXC block files (`sdk/src/filesystem/lz4_blocks.cpp`), the H.265 movies' container and reader (`sdk/include/rex/filesystem/sfd_hevc.h`, `sdk/src/filesystem/sfd_hevc.cpp`), NAME.opcm (`sdk/include/rex/filesystem/opus_pcm.h`, `sdk/src/filesystem/opus_pcm.cpp`), sasrt-nx's NAME.xmop (in `xmo.*`), the lookup of re-encoded files (`sdk/src/filesystem/devices/host_path_*`) (base port 259) | GPL-3.0 |
| [iw5-bot-warfare-xenon](https://github.com/codxenon/iw5-bot-warfare-xenon) and [codxe](https://github.com/codxenon/codxe) by codxenon & Bot Warfare contributors | Offline Multiplayer Bot Warfare v2.4.1-xenon GSC scripts, botnames, map waypoints (`app/src/mw3_botwarfare_embedded.*`), and IW5 TU24 runtime ABI/struct offsets (`app/src/mw3_botwarfare_mp.cpp`) | MIT / GSC mod license |

The Horizon (Switch) layer added to `sdk/` is under the SDK's BSD-3-Clause license, and the changes in `shaders/` and
`app/thirdparty/reblue-XenosRecomp` under XenosRecomp's MIT license, so they can be reused by other ports. The rest of
this repository (`app/`, `tools/`, `docs/`) is GPL-3.0 (`LICENSE`).

## The deko3d renderer (app/src/renut_engine, app/thirdparty)

- **reNut** (github.com/masterspike52/reNut, by reNut and masterspike52): the Direct3D-level renderer in
  `app/src/renut_engine/gpu`, through banjo-nx's adaptation. reNut has no licence file; its author permits the user's
  ports to reuse it.
- **plume** (`app/thirdparty/plume`): MIT; its deko3d back end (`plume_deko3d*`) is banjo-nx's, under the same licence.
- **uam** (`app/thirdparty/uam`): zlib (uam), MIT (the Mesa files it imports), MPL-2.0 (SwitchWakerHD's patches).
- **reblue-XenosRecomp** (`app/thirdparty/reblue-XenosRecomp`): MIT, with its own third-party folder (zstd, xxHash,
  smol-v, DXC) under their licences.
- **Dear ImGui** (`app/thirdparty/imgui`, the PC build's overlay): MIT.
- **The game menu's fonts** (Dear ImGui's `misc/fonts`, embedded in the build by `app/CMakeLists.txt`): ProggyTiny by
  Tristan Grimmer (free, its licence: MIT-style); Roboto by Christian Robertson (Apache License 2.0); Karla by Jonathan
  Pinhorn (SIL Open Font License 1.1); Cousine by Steve Matteson (Apache License 2.0). The default ("System") is the
  console's own shared font, read at run time, not shipped.
- **deko3d** (devkitPro): zlib, linked from devkitPro's portlibs.
- **lsfg-deko3d** (`app/thirdparty/lsfg-deko3d`, by PalindromicBreadLoaf): GPL-3.0-or-later, optional frame generation runtime. The user supplies their own `Lossless.dll` at run time; it is not shipped with this project.
- **SPIRV-Cross** (`app/thirdparty/spirv-cross`, by KhronosGroup): Apache-2.0 / MIT, used to translate LSFG SPIR-V compute shaders to GLSL for `uam`.
- **LSFG Switch integration patterns** (`app/src/renut_engine/gpu/backend/lsfg_*`): GPL-3.0-or-later, adapted from [nfsmw-nx](https://github.com/StevensND/nfsmw-nx) by StevensND and `celosia-nx`/`blacklight_reswitch` by `lemasterxar5` (with DXBC/order templates from the Megabonk Switch framegen kit).

## Libraries

Libraries used by the SDK, the NRO and the code generator, in `sdk/thirdparty`, each with its own license file:

| Library | License |
|---|---|
| [FFmpeg](https://ffmpeg.org) (libavcodec, libavutil: the XMA, WMA and WMV decoders) | LGPL-2.1-or-later |
| [libmspack](https://www.cabextract.org.uk/libmspack/) by Stuart Caie (LZX decompression) | LGPL-2.1 |
| [glslang](https://github.com/KhronosGroup/glslang) | BSD-3-Clause and others |
| [SPIRV-Tools](https://github.com/KhronosGroup/SPIRV-Tools) | Apache-2.0 |
| [SPIRV-Headers](https://github.com/KhronosGroup/SPIRV-Headers), [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers) | MIT, Apache-2.0 |
| [Vulkan Memory Allocator](https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator) | MIT |
| [fmt](https://github.com/fmtlib/fmt), [spdlog](https://github.com/gabime/spdlog) | MIT |
| [xxHash](https://github.com/Cyan4973/xxHash) | BSD-2-Clause |
| [SIMDe](https://github.com/simd-everywhere/simde) | MIT |
| [toml++](https://github.com/marzer/tomlplusplus) | MIT |
| [o1heap](https://github.com/pavel-kirienko/o1heap) | MIT |
| [utfcpp](https://github.com/nemtrif/utfcpp) | BSL-1.0 |
| [CLI11](https://github.com/CLIUtils/CLI11) | BSD-3-Clause |
| [libnx](https://github.com/switchbrew/libnx) and the devkitA64 runtime (newlib, libstdc++) | ISC; newlib and GCC runtime licenses |
| zlib and Zstandard, from devkitPro's Switch portlibs | zlib License; BSD-3-Clause |
| [LZ4](https://github.com/lz4/lz4) 1.10.0 by Yann Collet (`sdk/thirdparty/lz4/lz4.c`, stored here: the decoder of the game files packed as LZ4 blocks) | BSD-2-Clause |
| [ZXC](https://github.com/hellobertrand/zxc) 0.15.0 by Bertrand Lebonnois (`sdk/thirdparty/zxc`, stored here: the decoder of the game files packed as ZXC blocks), with [rapidhash](https://github.com/Nicoshev/rapidhash) by Nicolas De Carli | BSD-3-Clause; MIT |
| [libopus](https://opus-codec.org) 1.3 (devkitPro's `switch-libopus`, linked into the Switch build: the decoder of the sounds an installer re-encodes to Opus; a PC build loads the system's at run time) | BSD-3-Clause |
| [FFmpeg](https://ffmpeg.org) 7.1 as devkitPro's `switch-ffmpeg` builds it, with averne's nvtegra backend (`tools/switch/nxvideo`, built as the static library `renut_nxvideo` whose only global symbols are `nxv_*`, in the NRO only of a port whose movie player calls it: the H.265 movies' decoder on the Switch's NVDEC, and its software decoder) | GPL (built with `--enable-gpl`); LGPL-2.1-or-later sources |

Only for builds on a computer or for the tests, never in the Switch NRO: SDL3 (zlib), the Vulkan loader (Apache-2.0),
Catch2 (BSL-1.0).

### FFmpeg and libmspack (LGPL)

Everything needed to rebuild and relink the NRO with a modified version of either library is in this repository and in
[docs/building.md](docs/building.md).

## The installer page

The installer page is its own repository, [katamari-nx-installer](https://github.com/ChanseyIsTheBest/katamari-nx-installer).
Its WebAssembly shader translator is built from `app/thirdparty/reblue-XenosRecomp` and `tools/renut_hlsl_frontend.cpp` of
this repository (with [Emscripten](https://emscripten.org): MIT and the University of Illinois/NCSA license); its other
components are listed in its `NOTICES.md`.

## Trademarks

Call of Duty: Modern Warfare 3 is a trademark of Activision Publishing, Inc.; the cover icon (`app/icon/mw3_icon.jpg`)
is cover artwork © Activision Publishing, Inc. Nintendo Switch is a trademark of Nintendo. Xbox 360 is a trademark of
Microsoft. This project is not affiliated with or endorsed by any of them.
