<p align="center">
  <a href="https://ko-fi.com/banhmi93p"><img src="https://ko-fi.com/img/githubbutton_sm.svg" alt="Support me on Ko-fi"></a>
</p>

<div align=center>

<img src="app/icon/mw3_icon.jpg" alt="Call of Duty: Modern Warfare 3" width="30%">

</div>

<h1 align=center>Call of Duty: Modern Warfare 3 — Nintendo Switch (deko3d)</h1>

<p align=center>Static recompilation of <b>Call of Duty: Modern Warfare 3 (Xbox 360, TU24)</b> running natively on Nintendo Switch via <b>ReXGlue</b> and <b>reNut's deko3d backend</b> — covering both <b>Singleplayer / Spec Ops</b> (<code>COD_MW3.nro</code>) and <b>Offline Multiplayer with Bot Warfare v2.4.1</b> (<code>COD_MW3_MP.nro</code>).</p>

> [!NOTE]
> **You need your own copy of the game.** This repository contains no game files, no shaders, and no recompiled code generated from the game. Everything derived from your copy is generated on your own PC when building.

---

## Table of Contents

1. [How to Install](#how-to-install)
2. [Sphaira 39-Bit NSP Forwarder & 4-Core Unlock](#sphaira-39-bit-nsp-forwarder--4-core-unlock)
3. [Title Update (TU24) & Optional DLC Installer](#title-update-tu24--optional-dlc-installer)
4. [Verified Release File Sizes & Checksums](#verified-release-file-sizes--checksums)
5. [Controls (Optimized for Nintendo Switch)](#controls-optimized-for-nintendo-switch)
6. [Multiplayer Offline Bots (Bot Warfare) & Advanced Setup](#multiplayer-offline-bots-bot-warfare--advanced-setup)
7. [In-Game Settings Menu & Graphics Presets](#in-game-settings-menu--graphics-presets)
8. [Performance, Clocks & Recommended Overclock](#performance-clocks--recommended-overclock)
9. [How It Works](#how-it-works)
10. [Build](#build)
11. [Contributors](#contributors)
12. [Legal](#legal)

---

## How to Install

Copy the release package contents to `sdmc:/switch/mw3-nx/`, then copy your extracted Xbox 360 **Call of Duty: Modern Warfare 3** game files into `sdmc:/switch/mw3-nx/game/`:

```text
sdmc:/switch/mw3-nx/
  COD_MW3.nro                <- Singleplayer Campaign & Special Ops
  COD_MW3_MP.nro             <- Offline Multiplayer + embedded Bot Warfare v2.4.1
  COD_MW3.toml               <- Release settings (Very Low preset, logging & profiling OFF)
  deko3d_glsl.bin            <- Pre-translated GLSL shader package (36,520 shaders)
  deko3d_shaders.bin         <- Precompiled Maxwell DKSH shader cache
  game/                      <- Your Xbox 360 MW3 dump (default.xex, default_mp.xex, *.ff, *.iwd, bink/, ...)
  Update/                    <- Place raw TU24 STFS package (e.g. tu00000002_00000000) or extracted TU24 files
  dlc/                       <- Optional: place raw MW3 Xbox 360 STFS DLC packages here
  mods/                      <- Optional: custom Bot Warfare overrides (botnames.txt / waypoint .csv) or Spec Ops .gscbin mods
```

> [!NOTE]
> The release `COD_MW3.toml` disables all file logging and CPU/GPU/stack profiling (`log_level = "off"`, `log_file_writer = false`, `switch_profile_stacks = false`) and removes `stacks_profile.flag` so there is zero SD card logging overhead during gameplay. You can toggle overlays or diagnostics anytime in the in-game menu (`+` + `−`).

---

## Sphaira 39-Bit NSP Forwarder & 4-Core Unlock

**Album applet mode does not have enough memory.** Launch the port via a **39-bit NSP forwarder created with Sphaira** (recommended — unlocks 4-core CPU mode) or full-RAM Title Takeover (`R` + launch any installed game -> hbmenu, 3 cores).

> [!IMPORTANT]
> **You MUST create TWO separate NSP forwarders in Sphaira** — one for **Singleplayer / Special Ops** and one for **Multiplayer**:
> 1. **Singleplayer / Spec Ops Forwarder** -> `sdmc:/switch/mw3-nx/COD_MW3.nro`
> 2. **Multiplayer + Bot Warfare Forwarder** -> `sdmc:/switch/mw3-nx/COD_MW3_MP.nro`
>
> Both executables share the same `game/`, `Update/`, `dlc/`, `COD_MW3.toml`, and `deko3d_*.bin` folder on your SD card, but each needs its own Home Menu forwarder NSP with **39-bit address space** enabled.

### Step-by-Step Sphaira Setup (39-Bit + 4-Core Unlock)

1. Open **Sphaira** on your Nintendo Switch (via Title Takeover or Homebrew Menu).
2. Navigate to `sdmc:/switch/mw3-nx/` and select `COD_MW3.nro`.
3. Open **Options -> Install Forwarder** (NSP forwarder creator):
   - Make sure **39-bit address space** is enabled (default in current Sphaira forwarder builder; required for Xbox 360 memory mapping).
   - Set a clear title name (e.g. `Call of Duty: MW3` for SP, `Call of Duty: MW3 MP` for MP) and install to your Home Menu.
4. Repeat Steps 2–3 for `COD_MW3_MP.nro` using a distinct forwarder Title ID / name so both modes appear cleanly on your Home Menu.
5. **Activate 4-Core Mode (Two-Launch Flow per Forwarder):**
   - `COD_MW3.toml` ships with `four_core_mode = true`, `banjo_system_core = 1`, and `banjo_system_core_max_pct = 30`.
   - **1st launch:** Start the forwarder from the Home Menu. The runtime detects its forwarder Title ID and automatically writes `sdmc:/atmosphere/contents/<ForwarderTitleID>/exefs/main.npdm` granting access to CPU Cores `0–3`.
   - **Close and relaunch once:** Exit the app and launch the forwarder a **2nd time** so Atmosphère loads the newly written `main.npdm`.
   - All launches from the 2nd launch onward run across **4 CPU cores** (Cores 0–2 handle Main Game, Server/Database/Streaming, and Render threads; Core 3 runs Audio/XMA workers capped at `<= 30%` for Horizon OS stability).
   - *Note:* If you run through standard hbmenu / Title Takeover instead of a Sphaira forwarder, the port still boots cleanly in 3-core mode.

---

## Title Update (TU24) & Optional DLC Installer

- **Required Title Update:** **Title Update 24 (TU24, `0.0.24.2`, Title ID `415608CB`)** — required for Campaign fixes, Multiplayer compatibility, and embedded Bot Warfare offsets.
- **How to install TU24:** Copy either the raw Xbox 360 TU24 STFS package (`tu00000002_00000000` / `tu00000024_00000000`) OR already-extracted TU24 files (`default.xexp`, `default_mp.xexp`, `patch*.ff`, `*.pak`) into `sdmc:/switch/mw3-nx/Update/`.
- **Optional DLC:** Drop raw Xbox 360 MW3 STFS DLC packages (Content Packs / Map Packs) into `sdmc:/switch/mw3-nx/dlc/`.
- **Automatic on first boot:** When you launch `COD_MW3.nro` or `COD_MW3_MP.nro`, a startup splash and progress screen automatically unpacks and verifies `Update/` and `dlc/`, then deletes the processed raw STFS source packages once verified so your SD card space isn't wasted.

---

## Verified Release File Sizes & Checksums

Verify your SD card files against the current release build:

<div align="center">

| File | Size | SHA-256 | MD5 |
| --- | --- | --- | --- |
| `COD_MW3.nro` (SP + Spec Ops) | `66,584,623` B (`63.50 MiB`) | `a6189a0e1bf42700f365cfefc84573648e75e6a3d0f1002a1b8345351e4267b9` | `eba7c65cd2e4063791a6bb52d18b5279` |
| `COD_MW3_MP.nro` (MP + Bot Warfare) | `68,227,119` B (`65.07 MiB`) | `4405c63bbed2063a6a647d65ae1178ea028ffdbe4e87d73b420b917532f344cf` | `5b28b11b128f794fa1355e980db6e2d2` |
| `COD_MW3.toml` (Release, logs OFF) | `2,164` B | `cf7f0c6ae3cc8d83bb25689e7cc1700ff9a99d19ea565b5573ac9522788136d8` | `2e9f36b5fbf6d3de87e418d6120402d8` |
| `deko3d_glsl.bin` (`36,520` shaders) | `164,764,336` B (`157.13 MiB`) | `004fa178b5f1ef1b2898d854aea1693fc237b2e124531d18ededa24eaed3da54` | `5a9069f8c91d73859d71aacfa4a5a21c` |
| `deko3d_shaders.bin` (Maxwell DKSH) | `560,708,920` B (`534.73 MiB`) | `795bddbee336f9a892b0f2a4bbfc77a61bc473118acdd8afb30cce5bf71c5f48` | `debc4859e406d6893690c73b835da956` |

</div>

---

## Controls (Optimized for Nintendo Switch)

Controls are tuned out of the box (`input_xbox_layout = false`, `input_switch_gameplay_swap = true`) so Nintendo Switch players get **Switch A/B/X/Y in menus** and an **ergonomic shooter layout in combat**:

- **In Menus / Pause / Loadout Screens:** Printed Switch face letters (`A` right = Confirm, `B` bottom = Back, `X` top = X, `Y` left = Y).
- **In Active Gameplay (Combat):** Automatically swaps face buttons to ergonomic shooter positions (`B` bottom = Jump / Mantle, `A` right = Crouch / Prone, `Y` left = Reload / Use, `X` top = Switch Weapon), with seamless hold-masking when transitioning between menus and combat so a held button never misfires.
- Prefer Nintendo letters everywhere or Xbox positional mapping? Change `Controls Layout` / `Combat Buttons` live in `+` + `−` -> `Settings` (`input_xbox_layout` / `input_switch_gameplay_swap`), or remap any button in the `P1` tab.

<div align="center">

| Switch Input | Menu / Pause Screen | In-Game Combat (Default Shooter) |
| --- | --- | --- |
| **`A`** *(Right)* | Confirm / Select | Crouch (tap) / Prone (hold) |
| **`B`** *(Bottom)* | Back / Cancel | Jump / Mantle |
| **`Y`** *(Left)* | `X`-slot prompt | Reload / Interact / Use |
| **`X`** *(Top)* | `Y`-slot prompt | Switch Weapon |
| **`ZL`** / **`ZR`** | Page / Trigger | Aim Down Sights (ADS) / Fire |
| **`L`** / **`R`** | Tab / Bumper | Tactical Equipment / Lethal Grenade |
| **Left Stick (`LS` click)** | — | Sprint / Hold Breath |
| **Right Stick (`RS` click)** | — | Melee |
| **D-Pad** | Navigation | Killstreaks / Fire Mode / Underbarrel (`Down` opens Bot menu in MP) |
| **`+` (Plus)** | Pause / Confirm | Pause Menu |
| **`−` (Minus)** | — | Scoreboard / Mission Objectives |
| **`+` + `−`** *(Hold together)* | **Open / Close In-Game Settings & Graphics Menu** | **Open / Close In-Game Settings & Graphics Menu** |

</div>

> [!TIP]
> **Sideways single Joy-Con** is also supported (`+` + `−` -> `Settings` -> `Sideways Joy-Con`). Custom menu combo options include `(+)+(-)`, `A+B+X+Y+L+R`, `L+R+(-)`, `L+R+(+)`, `ZL+ZR+(-)`, or `L3+R3`.

---

## Multiplayer Offline Bots (Bot Warfare) & Advanced Setup

`COD_MW3_MP.nro` includes **Bot Warfare v2.4.1-xenon** (`55` embedded assets: GSC scripts, `botnames.txt`, in-game waypoint editor, and `42` MP map waypoint CSVs) compiled directly into the executable — **no external downloads needed**.

### Quick Start: Adding Bots to a Match

1. Launch **`COD_MW3_MP.nro`** (via its Multiplayer Sphaira forwarder).
2. In the MW3 Multiplayer main menu, select **System Link -> Create Match** (pick any map, mode, and match rules) -> **Start Match**.
3. By default (`mw3_bot_warfare = true`, `mw3_bot_count = 11`), **11 bots automatically fill the lobby** for a full **6v6** match as soon as you spawn in.
4. **Change Bot Count Live Mid-Match:** Hold **`+` + `−`** -> **Settings** -> **`MP Bot Count (Auto-Fill)`**:
   - `Off (Manual Menu)` (`0`) — let you spawn/kick bots manually via Bot Warfare
   - `5 Bots (3v3)`
   - `7 Bots (4v4)`
   - `11 Bots (6v6)` *(Default)*
   - `17 Bots (9v9)` — full Ground War-sized bot lobby
5. **Change Your Name:** In `+` + `−` -> **Settings** -> **`Player Name (Username)`**, press `A` to open the on-screen keyboard (`mw3_username`).

### Advanced Bot Settings (In-Game Bot Warfare Menu)

While spawned in a System Link match, you can open the full **Bot Warfare v2.4.1** host menu directly on screen:

<div align="center">

| Action | Switch Control (Default Shooter Layout) | Game Binding |
| --- | --- | --- |
| **Open / Back / Close Bot Menu** | **`D-Pad Down`** | `+actionslot 2` |
| **Scroll Up / Down** | **`ZL`** / **`ZR`** | `+speed_throw` / `+attack` |
| **Select / Toggle Option** | **`B`** *(or `A` if Match Menu Layout)* | `+gostand` |

</div>

Available submenus and advanced options inside the Bot Warfare menu:

1. **Manage bots:**
   - Add `+1` / `+3` / `+7` bots, **Kick a bot**, **Kick all bots**.
   - Toggle **Auto-kick** when exceeding fill target (`bots_manage_fill_kick`).
   - Cycle **Fill mode** (`bots_manage_fill_mode`): count everyone vs bots only, adjust dynamically to map size, or use bots purely for **team balance**.
   - Adjust target **Fill count** (`bots_manage_fill`) and whether spectators count (`bots_manage_fill_spec`).
2. **Teams and difficulty:**
   - **Bot Team (`bots_team`):** `autoassign`, `allies`, `axis`, or `custom`.
   - **Axis Bot Amount / Force Team / Bot-Only Count:** (`bots_team_amount`, `bots_team_force`, `bots_team_mode`).
   - **Global Bot Skill (`bots_skill`):** `random`, `easy`, `easy-med`, `medium`, `med-hard`, `hard`, `very hard`, `hardest`, `custom`, or `complete random`.
   - **Mixed Team Skill Distribution:** Set exact counts of Hard and Medium bots independently for Axis (`bots_skill_axis_hard`, `bots_skill_axis_med`) and Allies (`bots_skill_allies_hard`, `bots_skill_allies_med`).
3. **Bot settings (Behavior & Loadouts):**
   - **Loadouts:** `bots_loadout_reasonable` (sensible classes only), `bots_loadout_allow_op` (allow overpowered/annoying setups).
   - **Combat & AI Toggles:** Move (`bots_play_move`), Knife (`bots_play_knife`), Fire (`bots_play_fire`), Grenades (`bots_play_nade`), Capture Care Packages (`bots_play_take_carepackages`), Play Objectives (`bots_play_obj`), Camping (`bots_play_camp`), Jump & Dropshot (`bots_play_jumpdrop`), Target Script Objects (`bots_play_target_other`), Use Killstreaks (`bots_play_killstreak`), Aim Down Sights (`bots_play_ads`), and Awareness Quality (`bots_main_awareness_quality`).

### Custom Bot Names & Map Waypoints (Optional)

All 55 embedded Bot Warfare files can be overridden externally from your SD card without rebuilding:

- Custom bot names: `sdmc:/switch/mw3-nx/mods/bot_warfare/scriptdata/botnames.txt`
- Custom/edited map waypoints: `sdmc:/switch/mw3-nx/mods/bot_warfare/scriptdata/waypoints/<mapname>_wp.csv`
- A built-in **Waypoint Editor** (`maps/mp/bots/_wp_editor.gscbin`) is also bundled for creating paths on DLC or custom maps.

*(For **Special Ops** in `COD_MW3.nro`, optional external `.gscbin` mods can be placed in `sdmc:/switch/mw3-nx/mods/specops_bots/` when `mw3_specops_ally_bot = true`; full Bot Warfare AI runs in `COD_MW3_MP.nro`.)*

---

## In-Game Settings Menu & Graphics Presets

Hold **`+` + `−`** at any time to open the live overlay menu (saved automatically to `COD_MW3.toml`).

### Streamlined `Graphics` Tab (`Very Low` Default)

- **`Graphics Preset (CPU/GPU)`:** **`Very Low`** *(Default)*, plus `Stock`, `Medium`, `Low`, `Lowest`, and `Custom`.
- Selecting a preset tunes both **native Switch engine-level optimizations** and **IW5 graphics CVARs** together (changing any preset-controlled option individually switches the preset label to `Custom`):
  - **Native Scene & LOD Pipeline (BO2-adapted):** `Far Objects` (`Simple` keep large silhouettes / `Hide` / `Stock`), `Far Draw Distance` (`900`–`3000` / `Stock`), `Model Detail Native` (`1.0x`–`4.0x` LOD bias), `Shadow Far Cull` (`Medium` / `Aggressive`), and `Skip Depth Prepass` (eliminates non-stencil depth prepass draws and promotes opaque color Z-write).
  - **Engine Quality & Post-FX:** World/Sun/Spot Shadows, Fast Sun Shadow, Sun Shadow Resolution Scale, Depth of Field, Glow, Screen Distortion, Specular Lighting, Detail Maps, Impact Marks, FX Clouds, Shell Brass, Ragdolls & Ragdoll Max Count, and Texture Mip Bias.
- **`EXTRA OPTIONS` (Colored Divider):** Standalone toggles excluded from presets so your preferences stay intact when switching presets:
  - `FOV Scale` (`cg_fovScale`), `World Fog` (`r_fog`), `Water Effects` (`r_drawWater`), and `Cull Distant Bullets`.
- **`Reset Graphics to Default`:** Restores the `Very Low` preset and standalone defaults cleanly.

### Key `Settings` Tab Options

- **`VSync Mode`:** `Off (Stock)`, `30 fps` (2x swap interval), `40 fps`, or `60 fps` — pick `30 fps` or `40 fps` if you prefer flat frame pacing in heavy Campaign missions.
- **`Show FPS Counter`** & **`Show Profiler Overlay`:** Toggle live on-screen telemetry (`Off` by default).
- **`Perf Logs & Stack Profiler`:** Single-click toggle for `log_level = "info"`, `log_file_writer = true`, `switch_profile_stacks = true`, and `stacks_profile.flag` (requires restart; **OFF** by default in release).
- **`Capture Frame Diag`:** Dumps one frame's GPU timestamps, deko3d counters, and draw trace to `logs/`.

---

## Performance, Clocks & Recommended Overclock

- **Current Performance:** Indoor/corridor Campaign segments and Multiplayer maps run smoothly (typically **30–60 FPS** depending on scene complexity and VSync cap) using the default **`Very Low`** preset and **4-core Sphaira forwarder**. Heavy wide-view outdoor Campaign firefights remain demanding and benefit strongly from `Very Low` / `Lowest` presets, `VSync Mode = 30 fps` or `40 fps`, and the recommended overclock below.

> [!IMPORTANT]
> **Recommended Stable Overclock (Nintendo Switch):**
>
> <div align="center">
>
> | Component | Recommended Clock | Notes |
> | --- | --- | --- |
> | **CPU** | **`1428 MHz`** | Ideal stability & thermal balance for ReXGlue ARM64 main + server threads |
> | **GPU** | **`460 MHz`** | Keeps docked/handheld 720p deko3d shading & post-FX responsive |
> | **RAM** | **`1330 MHz`** | Essential memory bandwidth for XModel vertex/texture streaming |
>
> </div>
>
> *(Optional: cap frame pacing with `+` + `−` -> `Settings` -> `VSync Mode` at `30 fps` or `40 fps` for cooler temps and smoother frame times.)*

<details>
<summary>Nintendo Switch Overclocking & Voltage Safety Guide (from switch-oc-suite / EOS)</summary>

Higher GPU and RAM clocks on Switch often require **Nintendo Switch OC Suite / EOS** or **`sys-clk`**:
- **switch-oc-suite / EOS** (includes undervolt & `1330+ MHz` / `1600 MHz+` RAM & Mariko/Erista tables): [switch-oc-suite](https://github.com/hanai3Bi/Switch-OC-Suite) / [EOS Overclocking Guide](https://www.switch-eos.org/Guide/Overclocking/)
- **sys-clk:** [RetroNX/sys-clk](https://github.com/retronx-team/sys-clk)

> [!CAUTION]
> **Overclock at your own risk.** Never exceed safe voltage/frequency limits for your Switch revision (Erista vs Mariko / OLED), monitor battery/SoC temperatures, and remember modded consoles risk bans if connected online without protection.

</details>

---

## How It Works

- **Dual Static Recompilation (SP + MP):** [ReXGlue](https://github.com/rexglue/rexglue-sdk) statically recompiles both **Call of Duty: Modern Warfare 3 TU24** PowerPC executables (`default.xex` -> `COD_MW3.nro`, `default_mp.xex` -> `COD_MW3_MP.nro`) into C++ compiled with **ARM64 LTO**, paired with **`536` (SP)** and **`462` (MP)** register-localized hot bulk functions (`localized_bulk.txt` / `localized_bulk_mp.txt`) and `tools/mw3_call_diet.py` (**18,469 SP / 19,711 MP** functions localized with **69,562 SP / 77,515 MP** dead `ctx.lr` stores eliminated).
- **Hand-Written ARM64 Native Kernels (`mw3_hand_natives.h`):** Direct native/NEON replacements for LZX decompression, XMA audio / voice filtering / reverb, frustum culling, and vertex skinning.
- **Native IW5 LOD, Far-Object & Depth-Prepass Optimizer (`mw3_lod_opt.cpp`):** BO2-adapted native `XModelGetLodForDist` replacement (`Simple`/`Hide` far silhouette culling, aggressive shadow culling, and optional scene depth-prepass skipping with opaque Z-write promotion in `deko3d`).
- **Pre-Translated deko3d Shader Pipeline:** Offline shader translation produces `deko3d_glsl.bin` (`36,520` GLSL shaders) and precompiled Maxwell microcode `deko3d_shaders.bin` to avoid runtime shader compilation hitches.
- **Horizon OS Thread & 4-Core Scheduling:** Main XThread (`Core 0`), Render Backend (`Cores 0/2`), Server/Database/Streaming/Cinematic workers (`Core 2`), and Audio/XMA workers (`Core 3`, throttled `<= 30%`).

---

## Build

Requires Windows / Linux toolchain setup with LLVM Clang, [devkitPro](https://devkitpro.org) (`devkitA64`, `libnx`, `deko3d`), Python, and your own legally dumped Xbox 360 copy of Call of Duty: Modern Warfare 3 (TU24). See [docs/building.md](docs/building.md) for detailed build instructions.

<div align="center">

| Folder | Contents |
| --- | --- |
| `app/` | MW3 runtime hooks, Bot Warfare MP bridge, LOD/far-cull optimizer, startup TU/DLC installer, game menu, reNut deko3d renderer, and codegen configs |
| `sdk/` | ReXGlue SDK with the Nintendo Switch (Horizon OS) layer and PPC-to-C++ code generator |
| `tools/` | Switch LTO build scripts (`build_switch.bat`), `mw3_call_diet.py`, shader packagers (`deko3d_glsl_compress.py`, `deko3d_shader_package.py`), ISO/STFS helpers |
| `dist/` | Clean release template files (`COD_MW3.toml`, SD quick-start README) |
| `docs/` | Porting notes, build guide, and renderer references |

</div>

---

## Contributors

- **[BanhMi93P](https://github.com/BanhMi93P)**
- **[ChanseyIsTheBest](https://github.com/ChanseyIsTheBest)**
- **[aks796](https://github.com/aks796)**

### Upstream Projects & Libraries

- **[Bot Warfare (`codxenon/iw5-bot-warfare-xenon`)](https://github.com/codxenon/iw5-bot-warfare-xenon)** & **[`codxenon/codxe`](https://github.com/codxenon/codxe)** — IW5 TU24 offline multiplayer Bot Warfare GSC scripts, waypoints, and struct/ABI references.
- **[ReXGlue SDK](https://github.com/rexglue/rexglue-sdk)** (Tom Clay) & **[Xenia](https://xenia.jp)** — Xbox 360 static recompilation SDK & OS emulation foundation.
- **[reNut](https://github.com/masterspike52/reNut)** (masterspike52), **[plume](https://github.com/renderbag/plume)**, **[XenosRecomp](https://github.com/hedge-dev/XenosRecomp)** — Direct3D9/Xenos renderer & shader translation.
- **[devkitPro](https://devkitpro.org)**, **[deko3d](https://github.com/devkitPro/deko3d)**, **[uam](https://github.com/devkitPro/uam)**, **[libnx](https://github.com/switchbrew/libnx)** — Nintendo Switch toolchain & Maxwell GPU libraries.
- See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for complete license notices.

---

## Legal

This project has no affiliation with Activision, Infinity Ward, Sledgehammer Games, Microsoft, or Nintendo. This repository contains **no game files, no decrypted executables, no copyrighted assets, and no recompiled game code**. Users must supply their own legally obtained copy of Call of Duty: Modern Warfare 3 for Xbox 360 (plus TU24). Running homebrew on Nintendo Switch requires custom firmware; you are solely responsible for how you use it.

Source code is licensed under **GPL-3.0** ([LICENSE](LICENSE)); the SDK retains its **BSD-3-Clause** license and shader tools keep **MIT** licensing (see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)).
