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
