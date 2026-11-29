# Call of Duty: Modern Warfare 3 — Nintendo Switch (deko3d)

## SD Card Layout
Copy the contents of `mw3-nx/` to `sdmc:/switch/mw3-nx/`:

- `COD_MW3.nro` — Single Player & Special Ops
- `COD_MW3.toml` — User settings (delete to regenerate defaults; set `profile = "safe"` if troubleshooting)
- `deko3d_glsl.bin` — Pre-translated Deko3D shader GLSL package (required for Switch visuals)
- `game/` — Copy your extracted Xbox 360 MW3 Base game files here (`default.xex`, `.ff`, `.iwd`, `bink/`, etc.)
- `Update/` — Place TU24 (`tu00000024_00000000` raw STFS OR already extracted `default.xexp`, `default_mp.xexp`, `patch*.ff`, `*.pak`)
- `dlc/` — Place raw MW3 STFS DLC packages here; auto-extracted on startup with progress bar and raw files removed after verification
- `logs/archive/` — Save diagnostic/crash logs (`logs/rex/rex_crash.log`, `logs/rex/rex_stderr.log`)

## Controls & Settings Menu
- Hold `PLUS + MINUS` (`(+)+(-)`) anytime in-game to open the Settings / Debug Menu (FPS overlay, Profiler HUD, resolution, VSync, button remapping).
- Hold `A + B + X + Y + L + R` if you changed menu combo away from `PLUS+MINUS`.
