# Call of Duty: Modern Warfare 3 — Nintendo Switch (deko3d)

## SD Card Layout
Copy the contents of `mw3-nx/` to `sdmc:/switch/mw3-nx/`:

- `COD_MW3.nro` — Singleplayer Campaign & Special Ops (`default.xex`)
- `COD_MW3_MP.nro` — Offline Multiplayer + embedded Bot Warfare v2.4.1 (`default_mp.xex`)
- `COD_MW3.toml` — Release settings (`Very Low` preset default; all logging & profiling OFF for max FPS)
- `deko3d_glsl.bin` — Pre-translated Deko3D shader GLSL package (36,520 shaders)
- `deko3d_shaders.bin` — Precompiled Maxwell DKSH shader cache
- `game/` — Your extracted Xbox 360 **`Call of Duty: Modern Warfare 3 (USA, Europe)`** Base game files (`Title ID: 415608CB`, `Media ID: 30775D59`, Region Free `0xFFFFFFFF`, Base `0.0.0.2`: `default.xex`, `default_mp.xex`, `.ff`, `.iwd`, `bink/`, etc.)
- `Update/` — Place TU24 (`tu00000002_00000000` for `415608CB / 30775D59` raw STFS OR extracted `default.xexp`, `default_mp.xexp`, `patch*.ff`, `*.pak`)
- `dlc/` — Optional: place raw MW3 STFS DLC packages here; auto-extracted & verified with progress bar on first launch
- `mods/` — Optional: external Bot Warfare overrides (`mods/bot_warfare/scriptdata/botnames.txt`, `waypoints/*.csv`)
- `lsfg/` — Optional: place your own `Lossless.dll` here to enable LSFG 2x Frame Generation (not included)

## IMPORTANT: Create TWO Sphaira 39-Bit NSP Forwarders (4-Core Mode)
Album applet mode will run out of memory. Use **Sphaira -> Options -> Install Forwarder** with **39-bit address space** enabled to create **BOTH** forwarders:
1. `sdmc:/switch/mw3-nx/COD_MW3.nro` (Singleplayer & Spec Ops)
2. `sdmc:/switch/mw3-nx/COD_MW3_MP.nro` (Multiplayer & Bot Warfare)

- **4-Core Unlock:** On the 1st launch of each forwarder, the app writes `sdmc:/atmosphere/contents/<ForwarderTitleID>/exefs/main.npdm`. Close and relaunch once so Atmosphere unlocks CPU Cores 0-3 (Core 3 capped <= 30% for Horizon stability).

## Recommended Switch Overclock
- **CPU:** `1428 MHz` | **GPU:** `460 MHz` | **RAM:** `1330 MHz`

## Switch Controls & Menus
- **Menus:** Nintendo `A` Confirm / `B` Back / `X` / `Y`
- **Combat (Default Shooter):** `B` Jump | `A` Crouch/Prone | `Y` Reload/Use | `X` Swap Weapon | `ZL`/`ZR` Aim/Fire | `L`/`R` Grenades
- **`PLUS + MINUS` (`+` + `-`):** Open/Close In-Game Settings & Graphics Menu (`Very Low` preset, `VSync Mode` 30/40/60 fps, `LSFG Frame Gen`, `MP Bot Count`, `Player Name`, `Show FPS`, `Perf Logs`).
- **Multiplayer Bot Warfare (`COD_MW3_MP.nro`):**
  - Open **System Link -> Create Match -> Start Match** (11 bots auto-fill for 6v6 by default; change live in `+` + `-` -> `Settings` -> `MP Bot Count`).
  - Press **`D-Pad Down`** in-game to open the advanced **Bot Warfare v2.4.1** menu (`ZL`/`ZR` scroll, `B` select, `D-Pad Down` back/close) to configure bot difficulty, fill mode, teams, killstreaks, loadouts, and behavior.
