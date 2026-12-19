"""Generate retained examples and verify the complete pipeline without a game.

Only reads PAK0. All outputs/install destinations are inside this script's
directory. Invoke: python validate_pipeline.py [--pak PATH]
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys

import numpy as np

import zmdl_build as b
import mdl2zmesh as m2z
from test_zmdl_build import cube_fixture, check_geometry_uv
from zmdl_lod import read_mdl, read_pak, assert_metadata, HEADER

ROOT = Path(__file__).resolve().parent


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def command(script, *args):
    result = subprocess.run([sys.executable, str(ROOT / script), *map(str, args)],
                            cwd=ROOT, capture_output=True, text=True)
    if result.returncode:
        raise RuntimeError(result.stderr)
    return result.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--pak', type=Path, default=Path(r'C:\Quake Zero\id1\PAK0.PAK'))
    parser.add_argument('--palette', type=Path)
    args = parser.parse_args()
    if not args.pak.is_file():
        print(f'SKIP: {args.pak} not found (the knight round trip needs your own id1 PAK0)')
        return
    before = digest(args.pak)
    # The palette is id Software's: take it from the user's PAK, never from the repository.
    palette = args.palette or ROOT / 'out' / 'palette.lmp'
    if not args.palette:
        palette.parent.mkdir(parents=True, exist_ok=True)
        palette.write_bytes(read_pak(args.pak, 'gfx/palette.lmp'))
    source, doc = cube_fixture(ROOT / 'examples' / 'cube')
    cube_out = ROOT / 'out' / 'cube.mdl'
    game = ROOT / 'fake_game'
    cube_report = json.loads(command('zmdl_build.py', source, '--out', cube_out, '--lod',
                                    '--install', game, '--palette', palette,
                                    '--alpha-fullbright', '--dither', '--report'))
    # Reinstall once: each backup must contain the last successfully installed file.
    old = {p.name: p.read_bytes() for p in (game / 'progs').glob('cube*.mdl')}
    command('zmdl_build.py', source, '--out', cube_out, '--lod', '--install', game,
            '--palette', palette, '--alpha-fullbright', '--dither')
    for name, raw in old.items():
        assert (game / 'progs' / (name + '.bak')).read_bytes() == raw
    # Keep a grouped two-pose example for the Blender exporter developer.
    doc['name'] = 'cube_group'
    doc['groups'] = [dict(name='idle', frames=[0,1], interval=.1)]
    grouped_json = source.with_name('cube_group.json')
    grouped_json.write_text(json.dumps(doc, indent=2) + '\n', encoding='utf-8')
    group_report = json.loads(command('zmdl_build.py', grouped_json,
                                     '--out', ROOT / 'out' / 'cube_group.mdl', '--lod', '--report'))
    knight_json = ROOT / 'examples' / 'knight' / 'knight.json'
    command('mdl2zmesh.py', '--from-pak', args.pak, 'progs/knight.mdl',
            '--out', knight_json, '--palette', palette)
    knight_out = ROOT / 'out' / 'knight.mdl'
    knight_report = json.loads(command('zmdl_build.py', knight_json, '--out', knight_out,
                                      '--lod', '--alpha-fullbright', '--palette', palette, '--report'))
    original = read_mdl(read_pak(args.pak, 'progs/knight.mdl'))
    rebuilt = read_mdl(knight_out.read_bytes())
    exported = json.loads(knight_json.read_text(encoding='utf-8'))
    corner_means, uv_error = check_geometry_uv(exported, rebuilt)
    assert max(corner_means) <= 1.0
    assert uv_error == 0
    # Independent original-MDL -> rebuilt-MDL check, without the JSON converter.
    correspondence = {}
    for source_tri, output_tri in zip(original.triangles, rebuilt.triangles):
        for sv, ov in zip(source_tri[1:], output_tri[1:]):
            correspondence.setdefault(sv, set()).add(ov)
            def texel(model, tri, v):
                seam, s, t = model.stverts[v]
                if not tri[0] and seam:
                    s += HEADER.unpack(model.header)[13] // 2
                return s, t
            assert texel(original, source_tri, sv) == texel(rebuilt, output_tri, ov)
    source_xyz, out_xyz = original.positions(), rebuilt.positions()
    errors = []
    for source_index, duplicates in sorted(correspondence.items()):
        copies = sorted(duplicates)
        for v in copies[1:]:
            np.testing.assert_array_equal(out_xyz[:, copies[0]], out_xyz[:, v])
        errors.append(np.linalg.norm(source_xyz[:, source_index] - out_xyz[:, copies[0]], axis=1))
    error = np.array(errors).T
    mean_per_pose = error.mean(axis=1)
    assert np.all(mean_per_pose <= 1)
    assert len(correspondence) == len(original.stverts)
    nm = lambda m: [p.metadata[8:24].split(b"\0")[0] for p in m.poses]
    assert nm(original) == nm(rebuilt), "frame names differ"
    assert len(original.frames) == len(rebuilt.frames)
    assert HEADER.unpack(original.header)[18:20] == HEADER.unpack(rebuilt.header)[18:20]
    for base in (cube_out, ROOT / 'out' / 'cube_group.mdl', knight_out):
        model = read_mdl(base.read_bytes())
        for level in (1,2):
            assert_metadata(model, read_mdl(base.with_name(base.stem + f'_lod{level}.mdl').read_bytes()))
    # The converter and builder must be deterministic, including PNG quantization.
    first = knight_out.read_bytes()
    command('zmdl_build.py', knight_json, '--out', knight_out, '--lod', '--alpha-fullbright', '--palette', palette)
    assert knight_out.read_bytes() == first
    after = digest(args.pak)
    assert before == after
    summary = dict(pak=str(args.pak), pak_sha256_before=before, pak_sha256_after=after,
                   cube=cube_report, cube_group=group_report, knight=knight_report,
                   knight_roundtrip=dict(poses=len(mean_per_pose),
                                         source_vertices=len(original.stverts), rebuilt_vertices=len(rebuilt.stverts),
                                         mean_error_per_pose=mean_per_pose.tolist(),
                                         worst_pose_mean=float(mean_per_pose.max()),
                                         overall_mean=float(error.mean()), max_error=float(error.max()),
                                         uv_max_error_texels=uv_error,
                                         source_sha256=hashlib.sha256(original.to_bytes()).hexdigest(),
                                         rebuilt_sha256=hashlib.sha256(first).hexdigest()))
    (ROOT / 'test_results.json').write_text(json.dumps(summary, indent=2) + '\n', encoding='utf-8')
    print(f'PASS: cube single/group -> MDL + LOD; install/backup only in {game}')
    print(f'PASS: knight {len(mean_per_pose)} poses; mean {error.mean():.6f}, '
          f'worst pose mean {mean_per_pose.max():.6f}, max {error.max():.6f} Quake units; UV error {uv_error} texels')
    print('PASS: names/flags/synctype, LOD metadata, seam animation tracks, deterministic rebuild, unchanged PAK hash')


if __name__ == '__main__':
    main()
