# Modern Warfare 3 (415608CB) Port Notes

- **Title ID:** `415608CB`
- **Media ID:** `30775D59`
- **Target Version:** TU24 (`tu00000002_00000000`) + 25 MW3 DLCs
- **XDK / Static Libraries:** `2.0.20500.0` (`D3D9LTCG`, `XGRAPHC`, `XAPILIB`, `XBOXKRNL`, `XNET`, `XONLINE`, `XPARTY`, `X3DAUDL`), `XAUD` / `XHV` `2.0.8276.0`, `LIBCMT` `2.0.11886.0`.

## Executables (TU24 Patched)
- **Single Player + Special Ops:** `out/tu24_xex/default.xex` + `default.xexp` (`iw5sp_ship.exe`) -> `COD_MW3.nro`
  - ImageBase: `0x82000000`, EntryPoint: `0x82459E58`
  - Base ImageSize: `0x2330000` (36,896,768 B) -> TU24 Patched ImageSize: `0x23E0000` (37,617,664 B)
  - Imports: `xam.xex` (196 records), `xboxkrnl.exe` (333 records)
- **Multiplayer + Bot Warfare:** `out/tu24_xex/default_mp.xex` + `default_mp.xexp` (`iw5mp_ship.exe`) -> `COD_MW3_MP.nro`
  - ImageBase: `0x82000000`, EntryPoint: `0x824DBAE0`
  - Base ImageSize: `0x1FA0000` (33,161,216 B) -> TU24 Patched ImageSize: `0x20A0000` (34,209,792 B)
  - Imports: `xam.xex` (202 records), `xboxkrnl.exe` (335 records)

## Phase 2A Verification Summary

### 1. ReXGlue Codegen & Audits
- **SP (`default.xex` + `default.xexp`):** **25,385 functions**, 75 recomp files; `built_ptr_scan = 0`, `switch_check`, `cc_entry_census`, `cc_exit_census`, and `post_codegen.py` completed cleanly (`0` errors).
- **MP (`default_mp.xex` + `default_mp.xexp`):** **26,644 functions** (including `0x823359E0` in `overrides_mp.toml`), 83 recomp files; `built_ptr_scan = 0`, `cc_exit_census = 0`, `cc_entry_census` (`824A7190` harmless `v0` false positive only), and `post_codegen.py` completed cleanly.

### 2. Xenos Shader Extraction (`tools/mw3_ff_shader_scan.cpp`)
- **XMemCompress LZX quirk:** Xbox 360 `XMemCompress` omits CAB's 1-byte alignment pad after an odd-sized `LZX_BLOCKTYPE_UNCOMPRESSED` block (caused `lzxd_decompress` failures on 8+ MW3 `.ff` files including `so_coop_vlad_ep01.ff`, `castle.ff`, `dubai.ff`, `hijack.ff`, `mp_carbon.ff`). Using `(lzx->block_length & 1) -> 0` decompresses 100% cleanly (`so_coop_vlad_ep01.ff`: `42,984,635 / 42,984,635 B`, `err=0`).
- **IW5 FastFile split shader serialization:** Verified from `Load_MaterialVertexShaderLoadDef` (`0x8214A6F0`) and `Load_MaterialPixelShaderLoadDef` (`0x8214A970`) + byte inspection of `code_post_gfx.ff`: FastFiles store `[physical microcode (phys B)][zeroed D3D struct prefix (0x368 B VS / 0x28 B PS)][virtual ShaderContainer 0x102A110x (virt B)]`. Reassembling `[virtual][physical]` matches `RegisterGuestShader` (`hooks/shader.cpp:792-795`) and `HashShaderContainer` (`XXH3_64bits`) byte-for-byte.
- **Full Extraction Totals (multi-threaded `-j 8`):**
  - `raw_ok = 2` (`renut_image.bin` +2, `renut_mp_image.bin` +3)
  - `ff_ok = 277`, **`ff_fail = 0`** (100 base + 42 TU24 + 135 DLC)
  - `hits_total = 401,964`, `split_oob = 0`, `split_nonzero_prefix = 0`
  - **Unique containers:** **`2,168` VS + `34,353` PS = `36,521` total** (`75.4 MB` in `out/renut_shader_dump/`)

### 3. D3D9LTCG (`XDK 2.0.20500.0`), CRT & Game Symbols
- Full verified SP & MP maps stored in `tools/renut_hook_map_mw3_sp.txt` and `tools/renut_hook_map_mw3_mp.txt`:
  - **98 core hooks**, **101 RenderStates** (`0..100`, 100% default parity SP<->MP), **20 SamplerStates** (`0..19`, 100% default parity SP<->MP), **4 CRT** (`memset`, `memcpy`, `setjmp`, `longjmp`), `D3DDevice` layout (`0x5F80`), `0` missing entries vs `PPCFuncMappings[]`.
  - **9 LTCG calling-convention gotchas documented in `[arg_audit]`:** `CreateTexture`, `CreateSurface`, `CreateVertexShader`, `CreatePixelShader`, `CreateVertexDeclaration`, and `IsFencePending` omit `pDevice`; `GetDeviceCaps` takes `(ignored, Adapter==1, pCaps)`; `SetGammaRamp`/`SetPWLGamma` signatures; `DrawIndexedVerticesUP` 9th arg stride on caller stack `+0x54(r1)`; `Resolve` `ClearStencil`/`pParameters` at `+0xDC(r1)`/`+0xE4(r1)`.
  - **Globals verified:**
    - SP: `kVdGlobalDeviceImportSlot = 0x820009A0` (type2 `0x8200099C`), `kGlobalQwordVa = 0x8252EE98`, `GuestGetCurrentThreadId = 0x82462B30`, `kDeviceCapsVa = 0x820689D0`
    - MP: `kVdGlobalDeviceImportSlot = 0x820009CC` (type2 `0x820009C8`), `kGlobalQwordVa = 0x825C9588`, `GuestGetCurrentThreadId = 0x824EEB78`, `kDeviceCapsVa = 0x82079900`
  - **Spec Ops Co-op Findings (`default.xex`):** Zero `testclient`/`SV_Bot`/`sv_maxclients` strings in SP; Spec Ops uses `specialops` (`0x82372CB0`), `g_coop` (`0x8202BE48`), `splitscreen`, `actor_` (`0x8230E500`), confirming the 2-tier AI partner architecture for Phase 2B.
