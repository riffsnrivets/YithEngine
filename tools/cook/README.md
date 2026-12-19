# zcook_tex.py: texture cooker for the power scale

Fits textures to a rung's budget. Python 3 standard library only (no Pillow,
no NumPy), no engine needed.

## Rung folders

The engine looks for cooked variants under `rung0/` .. `rung3/` in the game
directory: `rung0/models/soldier.png` overrides `models/soldier.png` on rung 0.
A rung-N file also serves the lower rungs unless a more specific one exists.

| rung | class        | longest side | default colours |
|------|--------------|--------------|-----------------|
| 0    | PS1 / Saturn | 128          | 256             |
| 1    | N64          | 128          | 256             |
| 2    | PS2          | 512          | off             |
| 3    | HD           | 2048         | off             |

The table is `RUNG_MAX_SIDE` / `RUNG_COLORS` at the top of the script; keep it
in step with `ztiers` in `Quake/zero_quality.c`. Rung 4 has no limit.

## Usage

    python3 zcook_tex.py IN OUT --max-side 128 [--colors 256] [--dither ordered] [--pow2] [--rle]
    python3 zcook_tex.py --game-dir DIR --rung R [--only GLOB] [--colors C] [--dry-run]

Batch mode walks `DIR/models`, `DIR/textures` and `DIR/progs` for .png/.tga and
writes every texture over the rung's limit to `DIR/rungR/<same path>`. Textures
within the limit are left alone (`ok ...`, no file). `--colors 0` switches the
rung's colour reduction off; `--only` matches the relative path or file name.
Exit code 1 if any file failed, 2 for a bad command line.

- Downscale: exact 2x box steps, then one area-average resample; aspect kept,
  never upscales. Colour is alpha-weighted, a 0/255 alpha mask stays 0/255.
- `--colors`: median cut, output stays truecolour; `--dither ordered` = 4x4 Bayer.
- Reads PNG (8-bit grey, grey+alpha, RGB, RGBA, palette + tRNS; not interlaced)
  and TGA (type 2 / 10, 24 or 32 bit). Writes 8-bit RGB/RGBA PNG and 24/32-bit
  TGA (RGB/24 when fully opaque), all of which `Quake/image.c` loads.

Tests: `python3 test_zcook_tex.py`

# zcook.py: cook a whole game folder for a rung

    python3 zcook.py --game-dir DIR --rung R   [--dry-run] [--force] [--no-timestamp]
    python3 zcook.py --game-dir DIR --all      (rungs 3, 2, 1, 0 in that order)

Walks `DIR/models`, `DIR/textures`, `DIR/progs` (and `DIR/sound`, listed only). Over the
limit: `.iqm` (+ `.zsk`) via `zcook_iqm.cook`, `.png`/`.tga` via `zcook_tex.cook`, output in
`DIR/rungR/<same path>`. Limits come from the two cookers' tables: models = tris, bones,
weights and the frame step (on a rung with step > 1 an animated model fits only when cooked
with it); textures = longest side. `.mdl` (header counts), `.spr`, `.pcx`, `.wav` are measured,
"not cooked (no cooker yet)". Folders `rungN`, `yedek*`, `backup*` and links are never sources.
No file when the source fits, or when the engine's next file (rung R+1..3) is a fresh zcook
output made with exactly rung R's cooker options. Every asset is checked on the file the
engine really serves (rungR, rungR+1 .. rung3, plain).

Ownership: `DIR/rungR/.zcook.json` lists every file zcook wrote (source, size, SHA-256, cooker,
options, output SHA-256), names compared case-insensitively. An output is first recorded as
pending, then replaced, then finalised, so a killed run is redone, never orphaned. A file
not in the manifest is foreign: never touched, only reported; a hand-edited one needs
`--force`. Writes never go through a link/junction or leave `DIR/rungR`; a failed write marks
the asset FAILED and rolls back its .iqm/.zsk pair. `*.zcook-tmp` is reserved for zcook.
An untrusted manifest (bad JSON, types, paths) stops the run with exit 2.

Report: `zcook_report.txt` / `.json` per rung, byte-identical for the same inputs
(`--no-timestamp` drops `generated`). `--dry-run` writes nothing. Exit 0 = everything
cookable fits, 1 = something is over budget or failed (the run goes on), 2 = usage error.

Tests: `python3 test_zcook.py`
