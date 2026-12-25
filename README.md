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
4. [Verified File Sizes & Checksums](#verified-file-sizes--checksums)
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

> [!IMPORTANT]
> **Required Xbox 360 Game Version:** You must use the exact matching retail release listed below — other regional editions (e.g. German, French, Italian, Spanish, Russian, Japanese) have different `Media ID` / `default.xex` / TU24 binaries and will **not** work:
> - **Release / Region:** `Call of Duty: Modern Warfare 3 (USA, Europe)` — Xbox 360 Retail, **Region Free (`0xFFFFFFFF`)**, English
> - **Title ID:** `415608CB`
> - **Media ID:** `30775D59`
> - **Base Executables:** `default.xex` & `default_mp.xex` (Base `0.0.0.2`)
> - **Required Title Update:** **Title Update 24 (TU24)** — `tu00000002_00000000` (`415608CB` / `30775D59`)
>
> Verify your files against [Verified File Sizes & Checksums](#verified-file-sizes--checksums) below.

Copy the release package contents to `sdmc:/switch/mw3-nx/`, then copy your extracted Xbox 360 **Call of Duty: Modern Warfare 3 (USA, Europe)** game files into `sdmc:/switch/mw3-nx/game/`:

```text
sdmc:/switch/mw3-nx/
  COD_MW3.nro                <- Singleplayer Campaign & Special Ops
  COD_MW3_MP.nro             <- Offline Multiplayer + embedded Bot Warfare v2.4.1
  COD_MW3.toml               <- Release settings (v1.0.1 tuned graphics, logging & profiling OFF)
  deko3d_glsl.bin            <- Pre-translated GLSL shader package (36,520 shaders)
  deko3d_shaders.bin         <- Precompiled Maxwell DKSH shader cache
  game/                      <- Your Xbox 360 MW3 dump (default.xex, default_mp.xex, *.ff, *.iwd, bink/, ...)
  Update/                    <- Place raw TU24 STFS package (e.g. tu00000002_00000000) or extracted TU24 files
  dlc/                       <- Optional: place raw MW3 Xbox 360 STFS DLC packages here
  mods/                      <- Optional: custom Bot Warfare overrides (botnames.txt / waypoint .csv) or Spec Ops .gscbin mods
  lsfg/                      <- Optional: place your own Lossless.dll here for LSFG 2x Frame Generation (not included)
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

## Verified File Sizes & Checksums

Use the tables below to verify that your release files and Xbox 360 inputs match the tested build.

### Release Distribution Files (`switch/mw3-nx/`)

<div align="center">

| File | Size | SHA-256 | MD5 |
| --- | --- | --- | --- |
| `mw3-nx-v1.0.2.zip` | `391,922,873 B` (`373.77 MiB`) | `e24994c91d56c665ed8399740ef090952091087a6630c0d3e686e43fc0482069` | `21683d03ca3dc2d69d2439d946919710` |
| `COD_MW3.nro` (SP + Spec Ops, LSFG + PGO) | `68,202,543 B` (`65.04 MiB`) | `531154b72824e507daafda8f56834ff49b4fb6794ab06755c9e9a3f05ae1669f` | `7228405492e9eaea13c0349af9300289` |
| `COD_MW3_MP.nro` (MP + Bot Warfare, LSFG + PGO) | `70,295,599 B` (`67.04 MiB`) | `0f0991230f8f1716a735143bb34c4b2fb9e00afe4b136944dbdae4b575ecb6c1` | `d82b14a5ccfb5feaf9b16f095684a5bc` |
| `COD_MW3.toml` (v1.0.1, Better Default Graphics, logs OFF) | `2,430 B` | `5be09ecd2b8e1c9f7209d95a21b0f18ad092264192a84ab29ce066ab1391baff` | `5cb492d03fe7e22c46652be05b110eb3` |
| `deko3d_glsl.bin` (`36,520` shaders) | `164,764,336 B` (`157.13 MiB`) | `004fa178b5f1ef1b2898d854aea1693fc237b2e124531d18ededa24eaed3da54` | `5a9069f8c91d73859d71aacfa4a5a21c` |
| `deko3d_shaders.bin` (Maxwell DKSH) | `560,708,920 B` (`534.73 MiB`) | `795bddbee336f9a892b0f2a4bbfc77a61bc473118acdd8afb30cce5bf71c5f48` | `debc4859e406d6893690c73b835da956` |

</div>

### Tested Base Executables (`game/`) & Required Title Update (`Update/`)

<div align="center">

| File | Version / ID | Size | SHA-256 | MD5 |
| --- | --- | --- | --- | --- |
| `game/default.xex` | Base `0.0.0.2` (`415608CB` / `30775D59`) | `6,082,560 B` (`5.80 MiB`) | `e94de720373d668a2bd592dfc74339bfbbc98cca993176fcd055b1449633bcd1` | `6f524f8bb7d9bd25dcf8978aaa732a90` |
| `game/default_mp.xex` | Base `0.0.0.2` (`415608CB` / `30775D59`) | `6,705,152 B` (`6.39 MiB`) | `0d7669844122b8f94e29ec87baf6bf0a7b84ab4abad8a82b43aa444682f90f7c` | `38e171c0e942525f8c6b31a04fa9fac4` |
| `Update/tu00000002_00000000` | Title Update 24 (`415608CB` / `30775D59`) | `11,919,360 B` (`11.37 MiB`) | `7f922d41a90a7c2640eca1363a5be2a2003cc3e29f990e6ac09db3f109203c37` | `d2c0a13bcb36edf2b32e44a9d12549a3` |

</div>

<details>
<summary><b>Tested Optional DLC (<code>dlc/</code>) Packages — All 25 Packs</b></summary>

<div align="center">

| File Name | Content Name | Size | SHA-256 | MD5 |
| --- | --- | --- | --- | --- |
| `dlc/0B335CBB87AD8382757573CE6513DB843245B08341` | Elite Drop 15: U-Turn/Vortex | `78,446,592 B` (`74.81 MiB`) | `8d5bcb34f46b022833196ef6f5230da23d8acfd6ad60b8ff36a172ff2471b838` | `71515ec646ebb6ce6de1bb053667927a` |
| `dlc/10193000C2AF94AFD4C987BAD6D7F633497E51BB41` | Elite Drop 7: Sanctuary | `91,287,552 B` (`87.06 MiB`) | `6ac13a8a819494373e403dabfde75fc789223fa6bdcfb83e383e376127926d63` | `c8f192d66f917cdb9383a51215c45602` |
| `dlc/11DA2EEFDCA16A0BAC1C2969E1B30F7C64813C6841` | Elite Drop 24: Parish | `104,484,864 B` (`99.64 MiB`) | `300c137e63a95b00f8ff4a3627f87d3d75a36d3ffce3299daa94521ff51c3291` | `d237d1c483147e44ed983906004055c3` |
| `dlc/209039E222C3711BEF8E262E6102A6AB0F9DFCD341` | Elite Drop 2: Liberation | `105,259,008 B` (`100.38 MiB`) | `e290f57827289c6ffe0af10e63c1f0becc7413b6c95567b81f9034120a497898` | `92d2cc5876814aeb681e1f23cf782883` |
| `dlc/2826E38CC7D8BD26B8BE9821EAE658088D186A5241` | Free to Public - Erosion/Aground | `165,130,240 B` (`157.48 MiB`) | `5b18da500c88ccd054e03416d7051fe1b8aed4100e0017735c25d77bf4e0982b` | `a3baaa53511b2e7e834e04220f134a4e` |
| `dlc/486487FDB9D2B02EF3109BDC8AAD3C2F8233C01F41` | Map Pack 03 Subscribers | `93,384,704 B` (`89.06 MiB`) | `674254bf3bab7ec56ecc128fe5616a0f0415a17a20a5fca235aebb36d1015e0a` | `7f85e79b897a5763c478dc36d3d2743b` |
| `dlc/5194C68CBE34BE0B775ADEE4485C4694D676F66A41` | Elite Drop 16: Decommission | `128,765,952 B` (`122.80 MiB`) | `43c895cff9d45091e04ab68a9829da2e611a421d05e463f6325b07852af43bf1` | `a5b0c08c2f2ad5354009f6d4fa74ca55` |
| `dlc/5D7BA77451F8E29CD75AC07953246296B87CC06F41` | Elite Drop 18: Vertigo | `102,715,392 B` (`97.96 MiB`) | `ab600b9dce68984cc02489cf4cd2cef6ac4f17174109cebbff8d225112d2a96a` | `9ad5fcbeeb3820d7b2768a832157d504` |
| `dlc/75D4D29CF2101626B194A6A0A8EA323C5049298641` | Elite Drop 13: Arctic Recon | `203,247,616 B` (`193.83 MiB`) | `a27a077f7a42300ed4f355ac5dbf5889b6fff7421e5f5add3904c07b5b4c0eed` | `43efc7f5b917a6f7d72f654295f497c6` |
| `dlc/773307702800E26F20C2C92B885CD354ADC2496541` | Elite Drop 21: Survival Chaos | `57,344 B` (`0.05 MiB`) | `7797ce24e51dfcb1bc9a94aa9319664803a209be3910ec1029f252be61843233` | `ea38ba612453519285526c8ea1287b30` |
| `dlc/7A8DF595A5916B24BCB61EE74B139CC444220D3D41` | Elite Drop 6: Negotiator | `7,852,032 B` (`7.49 MiB`) | `05968147af2a3a0272540a9a680210e932d94fb3538932647028f9a7aa0eca4e` | `58d797007c18072abeb16aac4f8f73a3` |
| `dlc/80828E01E4B0DF7A093A041BEC5D0F9BF067337F41` | Elite Drop 23: Boardwalk | `107,302,912 B` (`102.33 MiB`) | `5977be9912a9f0a1749f597e8003de522f92e4553f1dfe9d6aea1acf74fc2038` | `8a012301d1335b6ac67f11a7c2e9df3e` |
| `dlc/8FE6C897F8CD8DA3FA1110A3E212C4B9C44A6F2C41` | Elite Drop 14: Intersection | `154,181,632 B` (`147.04 MiB`) | `9a3122d7f606d71678fee509fbdfe11688ee75c7773b18ca49671ff1201347d6` | `859db60948aa5fe2ef272301c7a7e924` |
| `dlc/96019D18D5E77AA2F47E5B3E20A8DA05545C824D41` | Elite Drop 1: Piazza Map | `77,000,704 B` (`73.43 MiB`) | `967d9f1e837f2b58af1e3991b149fdd1ec010a6e468ce7b66a2d67222ed08a19` | `a8adf85c55123d57d3f3a29ce0b79033` |
| `dlc/9CA80B673A96AAC0F0BBA5DE87EA02D096758D2341` | Elite Drop 17: Offshore | `130,764,800 B` (`124.71 MiB`) | `8b8b9a7f1ce448c98bc2711000e232cffd8247e752c31dd1f312b6c28e5a6d11` | `ac5b8350bd22da451c4fe81d2e6d6c16` |
| `dlc/A329D8F543387A81C5AE371A3EDE303BF431F5FD41` | Elite Drop 8: Foundation | `119,537,664 B` (`114.00 MiB`) | `443918ccf120ef9e1e496111a03ba64e16d873a2ef021ff3d66cfc3fddc0e620` | `11655feceb37dcb6152fe3f70dceca6c` |
| `dlc/B023A9AFF51648BF1FF3917030EBBC602D26D19C41` | Elite Drop 10: Kill Switch | `154,144,768 B` (`147.00 MiB`) | `e505533c73d12fdc417042a483384af8cc9ef10ab2ea4be0457b24d5a06593c0` | `3dbc40779fc19616e6824c4bc6c4f1c1` |
| `dlc/B4A4BB06ED01B3DDCF3CFFC1D4CA7089688A4F1941` | Elite Drop 9: Oasis | `99,577,856 B` (`94.96 MiB`) | `a0dd4b9460dc2028c53558fd7a6c75c90e36094830294c72c7aca43d1bd07406` | `904adcb283ffbbcd8b6b141c3262958b` |
| `dlc/B6380C99FC9D672CD8686BA655349223DF83D6D941` | Elite Drop 5: Black Ice | `141,025,280 B` (`134.49 MiB`) | `8c1cb486d1aed9ef88b00b83ddac9815de53e76fb2bcae0eb23c008f7db6d69f` | `02df168988de1928f9745939d3bdceb1` |
| `dlc/BCCE07B6313C010DBE8A69F8B50FD0368A2DE92141` | Elite Drop 12: Getaway/Lookout | `144,896,000 B` (`138.18 MiB`) | `01024ea0a9a8263eb2a65ad08116075369f3a7be310b03bb32e9267120bd0e1a` | `97f36bf6bb5278663372725b74822c40` |
| `dlc/C7E3BD098A1AEE665C590A4DE6DE4905284263A341` | Elite Drop 20: Special Delivery | `178,180,096 B` (`169.93 MiB`) | `38f6bd86d446c8e94c137e3956092461cf15b386bf5f7a4753428ff5814f4ddd` | `853737aa5631d4a691d3952fb0bceedf` |
| `dlc/D90FE8BFDE793F5D9C0BF3CDA556E63DED4205BA41` | Elite Drop 19: Light Em Up | `25,051,136 B` (`23.89 MiB`) | `a044ef6ae4d6c06d7ce94fbed5c320cd0492d5c7117de6cbad3ca9a0dc9a6ec8` | `bf2263ae68cce5516d60bd2ac7fd2cb8` |
| `dlc/DBE84F6D087491C7CC33527E0BD3B624877640DC41` | Free to Public - Terminal | `68,177,920 B` (`65.02 MiB`) | `d4c61d3accf0d2bf9049cc44a3d50572c0ae801209fb7d9c0a157a6a3fd42e58` | `c1de9dc47f0591cead4c90e91444651e` |
| `dlc/EC093B1015ACA2AAA461A8FA10D31F2E2E25ECA941` | Elite Drop 4: Black Box | `84,721,664 B` (`80.80 MiB`) | `83cef880926fae1598528a75f651c809b75b45fb3dae35246dc4a01a5480c3da` | `2649582c6ba40cd33354b18f6691317b` |
| `dlc/F5AB640991C261532EBD6A878D704AF8FA2A15AD41` | Elite Drop 11: Iron Clad | `18,669,568 B` (`17.80 MiB`) | `c6ee2e0b9dc90920f8f2c2155885386b22837d15fef6207db0ac15734a75bbb9` | `86ea76e6b0e6fb27808499169bc4bb75` |

</div>

</details>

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

- **`COD_MW3.toml` (v1.0.1 Optimized Default Graphics):** Release `COD_MW3.toml` ships pre-tuned for balanced Switch visuals and performance (`banjo_renut_dynamic_resolution_handheld = true`, `Far Objects = Simple`, `Far Distance = 900`, `Model Detail = Stock`, `Shadow Far Cull = Aggressive`, `Skip Depth Prepass = On`, `Sun Shadow Scale = 0.25`, `FX Clouds / Ragdoll = Off`, `Mip Bias = 1.0`, `DOF / Glow / Distortion / Detail Map = Stock`, `7` MP bots for `4v4`).
- **`Graphics Preset (CPU/GPU)`:** **`Very Low`** *(Built-in Reset Default)*, plus `Stock`, `Medium`, `Low`, `Lowest`, and `Custom` (shipped in v1.0.1 `COD_MW3.toml`).
- Selecting a preset tunes both **native Switch engine-level optimizations** and **IW5 graphics CVARs** together (changing any preset-controlled option individually switches the preset label to `Custom`):
  - **Native Scene & LOD Pipeline (BO2-adapted):** `Far Objects` (`Simple` keep large silhouettes / `Hide` / `Stock`), `Far Draw Distance` (`900`–`3000` / `Stock`), `Model Detail Native` (`1.0x`–`4.0x` LOD bias), `Shadow Far Cull` (`Medium` / `Aggressive`), and `Skip Depth Prepass` (eliminates non-stencil depth prepass draws and promotes opaque color Z-write).
  - **Engine Quality & Post-FX:** World/Sun/Spot Shadows, Fast Sun Shadow, Sun Shadow Resolution Scale, Depth of Field, Glow, Screen Distortion, Specular Lighting, Detail Maps, Impact Marks, FX Clouds, Shell Brass, Ragdolls & Ragdoll Max Count, and Texture Mip Bias.
- **`EXTRA OPTIONS` (Colored Divider):** Standalone toggles excluded from presets so your preferences stay intact when switching presets:
  - `FOV Scale` (`cg_fovScale`), `World Fog` (`r_fog`), `Water Effects` (`r_drawWater`), and `Cull Distant Bullets`.
- **`Reset Graphics to Default`:** Restores the `Very Low` preset and standalone defaults cleanly.

### Key `Settings` Tab Options

- **`VSync Mode`:** `Off (Stock)`, `30 fps` (2x swap interval), `40 fps`, or `60 fps` — pick `30 fps` or `40 fps` if you prefer flat frame pacing in heavy Campaign missions.
- **`LSFG Frame Gen`:** `Off`, `30 -> 60`, `25 -> 50`, or `20 -> 40` — optional 2x Frame Generation (requires your own `Lossless.dll` placed in `sdmc:/switch/mw3-nx/lsfg/` or `sdmc:/config/lsfg/`).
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
