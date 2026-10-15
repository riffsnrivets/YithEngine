#!/usr/bin/env python3
"""Convert MDL v6 into ZMESH v1 + RGBA skins for pipeline testing.

Use zmdl_build.py --alpha-fullbright on the result to preserve the explicit
emission mask. ZMESH v1 cannot represent grouped skins or nonuniform frame
group timing: those inputs are rejected rather than silently flattened.
GPL-2.0-or-later, Zero Engine project, 2026.
"""
import argparse
import io
import json
from pathlib import Path
import sys

import numpy as np
from PIL import Image

from zmdl_lod import HEADER, Reader, read_mdl, read_pak
from zmdl_build import MF_HOLEY, atomic_write, load_palette


def convert(raw: bytes, name: str, out: Path, palette):
    if out.suffix.lower() != '.json':
        raise ValueError('--out must have .json extension')
    model = read_mdl(raw)
    fields = HEADER.unpack(model.header)
    nskins, width, height = fields[12:15]
    flags, synctype = fields[19], fields[18]
    reader = Reader(model.skins)
    images = {}
    filenames = []
    for i in range(nskins):
        if reader.integer() != 0:
            raise ValueError('grouped skin cannot be represented by ZMESH v1')
        indices = np.frombuffer(reader.take(width * height), np.uint8).reshape(height, width)
        rgba = np.empty((height, width, 4), np.uint8)
        rgba[..., :3] = palette[indices]
        rgba[..., 3] = np.where(indices >= 224, 254, 255)
        if flags & MF_HOLEY:
            rgba[..., 3][indices == 255] = 0
        stream = io.BytesIO()
        Image.fromarray(rgba).save(stream, format='PNG')
        filename = f'{out.stem}_skin{i}.png'
        images[out.parent / filename] = stream.getvalue()
        filenames.append(filename)
    uv, lookup, triangles = [], {}, []
    for tri in model.triangles:
        corners = []
        # Convert MDL CW front faces to the contract's CCW input.
        for v in (tri[1], tri[3], tri[2]):
            seam, s, t = model.stverts[v]
            if not tri[0] and seam:
                s += width // 2
            if not 0 <= s < width or not 0 <= t < height:
                raise ValueError('MDL UV outside skin cannot be represented by ZMESH v1 [0,1] UV')
            key = (s, t)
            if key not in lookup:
                lookup[key] = len(uv)
                uv.append([(s + .5) / width, (t + .5) / height])
            corners.append([v, lookup[key]])
        triangles.append(corners)
    frames, groups = [], []
    positions = model.positions()
    pose_index = 0
    for fi, frame in enumerate(model.frames):
        indices = []
        for pose in frame.poses:
            label = pose.metadata[8:24].split(b'\0', 1)[0].decode('ascii') or f'pose{pose_index}'
            frames.append(dict(name=label, positions=positions[pose_index].tolist()))
            indices.append(pose_index)
            pose_index += 1
        if frame.prefix[:4] != b'\0' * 4:
            cumulative = np.frombuffer(frame.prefix, dtype='<f4', offset=16)
            interval = float(cumulative[0])
            if not np.allclose(cumulative, np.arange(1, len(indices) + 1) * interval,
                               rtol=1e-6, atol=1e-7):
                raise ValueError('nonuniform group timing cannot be represented by ZMESH v1 interval')
            groups.append(dict(name=f'group{fi}', frames=indices, interval=interval))
    doc = dict(format='zmesh', version=1, name=name, skin=filenames[0], extra_skins=filenames[1:],
               flags=flags, synctype=synctype, uv=uv, triangles=triangles, frames=frames)
    if groups:
        doc['groups'] = groups
    # No output is written until all representability checks pass.
    for path, data in images.items():
        atomic_write(path, data)
    atomic_write(out, (json.dumps(doc, indent=2) + '\n').encode('utf-8'))
    return doc


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input', nargs='?', type=Path)
    parser.add_argument('--from-pak', nargs=2, metavar=('PAK', 'MEMBER'))
    parser.add_argument('--out', required=True, type=Path)
    parser.add_argument('--palette', type=Path)
    args = parser.parse_args(argv)
    if (args.input is None) == (args.from_pak is None):
        parser.error('choose an MDL input OR --from-pak PAK MEMBER')
    try:
        if args.from_pak:
            pak, member = args.from_pak
            raw, name = read_pak(Path(pak), member), Path(member).stem
        else:
            raw, name = args.input.read_bytes(), args.input.stem
        doc = convert(raw, name, args.out, load_palette(args.palette))
    except (OSError, ValueError) as exc:
        print(f'ERROR: {exc}', file=sys.stderr)
        return 1
    print(f'{args.out}: {len(doc["frames"])} poses; rebuild with --alpha-fullbright')
    return 0


if __name__ == '__main__':
    sys.exit(main())
