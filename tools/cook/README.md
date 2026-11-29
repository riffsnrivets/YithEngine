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
