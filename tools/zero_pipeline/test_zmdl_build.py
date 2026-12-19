"""Python-only pipeline tests. Temporary files remain under F_codex."""
import copy
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

import numpy as np
from PIL import Image

import zmdl_build as b
import mdl2zmesh as m2z
from zmdl_lod import HEADER, read_mdl, read_pak, assert_metadata

ROOT = Path(__file__).resolve().parent


def cube_fixture(folder):
    folder.mkdir(parents=True, exist_ok=True)
    points = [[-8,-8,-8], [8,-8,-8], [8,8,-8], [-8,8,-8],
              [-8,-8,8], [8,-8,8], [8,8,8], [-8,8,8]]
    animated = copy.deepcopy(points)
    for p in animated[4:]:
        p[2] += 3
    faces = ((0,3,2,1), (4,5,6,7), (0,1,5,4), (1,2,6,5), (2,3,7,6), (3,0,4,7))
    triangles = []
    for face in faces:
        triangles.extend([[[face[i], i] for i in order] for order in ((0,1,2), (0,2,3))])
    rgba = np.full((4,5,4), (70,80,90,255), np.uint8)
    rgba[0,0] = (255,0,0,200)     # explicit emission
    rgba[0,1] = (0,0,0,0)       # cutout
    rgba[0,2] = (250,250,250,255)
    Image.fromarray(rgba).save(folder / 'skin.png')
    Image.fromarray(np.roll(rgba, 1, axis=0)).save(folder / 'skin2.png')
    doc = dict(format='zmesh', version=1, name='cube', skin='skin.png', extra_skins=['skin2.png'],
               flags=8, synctype=1, uv=[[0,0], [1,0], [1,1], [0,1]], triangles=triangles,
               frames=[dict(name='stand1', positions=points), dict(name='stand2', positions=animated)])
    path = folder / 'cube.json'
    path.write_text(json.dumps(doc, indent=2), encoding='utf-8')
    return path, doc


def check_geometry_uv(source_doc, model):
    """Independent per-corner geometry + effective texture texel comparison."""
    output = model.positions()
    fields = HEADER.unpack(model.header)
    width, height = fields[13:15]
    # For a converter input source UVs are already texel centers.
    errors = [[] for _ in source_doc['frames']]
    uv_error = 0
    for src, dst in zip(source_doc['triangles'], model.triangles):
        for (position, texcoord), vertex in zip((src[0], src[2], src[1]), dst[1:]):
            for frame, record in enumerate(source_doc['frames']):
                errors[frame].append(float(np.linalg.norm(
                    np.array(record['positions'][position]) - output[frame, vertex])))
            seam, s, t = model.stverts[vertex]
            if not dst[0] and seam:
                s += width // 2
            wanted = np.minimum(np.floor(np.array(source_doc['uv'][texcoord]) * (width, height)),
                                (width-1, height-1))
            uv_error = max(uv_error, float(np.max(np.abs(wanted - (s,t)))))
    return [float(np.mean(e)) for e in errors], uv_error


class BuilderTests(unittest.TestCase):
    def setUp(self):
        try:
            self.palette = b.load_palette()
        except FileNotFoundError as error:
            self.skipTest(str(error))
        self.temp = tempfile.TemporaryDirectory(dir=ROOT)
        self.folder = Path(self.temp.name)
        self.source, self.doc = cube_fixture(self.folder)

    def tearDown(self):
        self.temp.cleanup()

    def model(self, doc=None, **kwargs):
        return b.make_model(doc or self.doc, self.folder, self.palette, **kwargs)

    def test_header_padding_skin_flags_and_uv_seams(self):
        mdl, report = self.model(alpha_fullbright=True)
        parsed = read_mdl(mdl.to_bytes())
        self.assertEqual(parsed.to_bytes(), mdl.to_bytes())
        fields = HEADER.unpack(parsed.header)
        self.assertEqual(fields[12:15], (2,8,4))
        self.assertEqual(fields[17:20], (2,1,8 | b.MF_HOLEY))
        self.assertGreater(len(parsed.stverts), 8)
        self.assertTrue(all(st[0] == 0 for st in parsed.stverts))
        self.assertTrue(all(tri[0] == 1 for tri in parsed.triangles))
        self.assertTrue(all(0 <= st[1] <= 4 for st in parsed.stverts))  # no stretch into padded pixels
        pixels = np.frombuffer(parsed.skins[4:4+32], np.uint8).reshape(4,8)
        np.testing.assert_array_equal(pixels[:,5:], np.repeat(pixels[:,4,None], 3, axis=1))
        self.assertEqual(pixels[0,1], 255)
        self.assertTrue(224 <= pixels[0,0] < 255)
        self.assertLessEqual(report['max_error'], np.linalg.norm(fields[2:5]) / 2 + 1e-5)
        self.assertGreaterEqual(fields[8], float(np.linalg.norm(parsed.positions(), axis=2).max()))

    def test_ccw_to_clockwise_and_normal_indices(self):
        doc = copy.deepcopy(self.doc)
        doc['frames'] = [dict(name='flat', positions=[[0,0,0], [10,0,0], [0,10,0]])]
        doc['triangles'] = [[[0,0],[1,1],[2,2]]]
        mdl, _ = self.model(doc)
        xyz = mdl.positions()[0]
        a,c,d = mdl.triangles[0][1:]
        self.assertLess(np.cross(xyz[c]-xyz[a], xyz[d]-xyz[a])[2], 0)  # CW geometry
        normals = b.load_normals()[np.frombuffer(mdl.poses[0].vertices, np.uint8)[3::4]]
        np.testing.assert_allclose(normals, np.tile((0,0,1), (3,1)), atol=1e-6)
        self.assertEqual(HEADER.unpack(mdl.header)[4], 1.)  # flat Z axis has stable nonzero scale

    def test_fullbright_and_dither_do_not_leak(self):
        skin = np.full((6,8,4), (255,0,0,255), np.uint8)
        skin[:,::2,:3] = (55,60,65)
        for dither in (False, True):
            plain, _ = b.quantize_skin(skin, self.palette, dither, False)
            self.assertTrue(np.all(plain < 224))
            skin[0,0,3] = 200
            marked, _ = b.quantize_skin(skin, self.palette, dither, True)
            self.assertTrue(224 <= marked[0,0] < 255)
            self.assertTrue(np.all(marked[1:] < 224))

    def test_frame_group_layout_and_metadata(self):
        doc = copy.deepcopy(self.doc)
        doc['groups'] = [dict(name='idle', frames=[0,1], interval=.1)]
        mdl, report = self.model(doc)
        self.assertEqual(len(mdl.frames), 1)
        self.assertEqual(len(mdl.poses), 2)
        self.assertEqual(struct.unpack_from('<ii', mdl.frames[0].prefix), (1,2))
        np.testing.assert_allclose(np.frombuffer(mdl.frames[0].prefix, '<f4', offset=16), (.1,.2))
        self.assertEqual([p.metadata[8:24].rstrip(b'\0') for p in mdl.poses], [b'stand1',b'stand2'])
        self.assertEqual(report['pose_order'], [0,1])

    def test_noncontiguous_groups_and_ungrouped_order(self):
        doc = copy.deepcopy(self.doc)
        doc['frames'].append(dict(name='third', positions=doc['frames'][0]['positions']))
        doc['groups'] = [dict(name='reverse', frames=[2,0], interval=.2)]
        mdl, report = self.model(doc)
        self.assertEqual(report['pose_order'], [2,0,1])
        self.assertEqual(len(mdl.frames), 2)

    def test_invalid_inputs_fail_before_outputs(self):
        edits = [lambda d: d.update(uv=[[2,0]]),
                 lambda d: d['frames'][1]['positions'].pop(),
                 lambda d: d['frames'][0]['positions'][0].__setitem__(0, float('nan')),
                 lambda d: d.update(groups=[dict(name='x', frames=[0,0], interval=.1)]),
                 lambda d: d.update(groups=[dict(name='x', frames=[0,1], interval=0)]),
                 lambda d: d['triangles'][0][0].__setitem__(0, -1),
                 lambda d: d['frames'][0].update(name='long_frame_name_over_16'),
                 lambda d: d.update(name='../escape')]
        for edit in edits:
            doc = copy.deepcopy(self.doc)
            edit(doc)
            with self.assertRaises(ValueError):
                self.model(doc)

    def test_mismatched_skin_dimensions(self):
        Image.new('RGB', (2,2)).save(self.folder / 'skin2.png')
        with self.assertRaisesRegex(ValueError, 'identical dimensions'):
            self.model()

    def test_lod_and_fake_install_backup(self):
        game = self.folder / 'fake_game'
        dest = game / 'progs' / 'cube.mdl'
        dest.parent.mkdir(parents=True)
        dest.write_bytes(b'previous model')
        out = self.folder / 'output' / 'cube.mdl'
        report = b.build_file(self.source, out, lod=True, install=game, alpha_fullbright=True)
        base = read_mdl(out.read_bytes())
        self.assertEqual(dest.read_bytes(), out.read_bytes())
        self.assertEqual(dest.with_name('cube.mdl.bak').read_bytes(), b'previous model')
        self.assertEqual(len(report['lods']), 2)
        for level in (1,2):
            path = out.with_name(f'cube_lod{level}.mdl')
            assert_metadata(base, read_mdl(path.read_bytes()))
            self.assertEqual((dest.parent / path.name).read_bytes(), path.read_bytes())

    def test_same_output_install_destination_keeps_old_backup(self):
        game = self.folder / 'fake_game'
        out = game / 'progs' / 'cube.mdl'
        out.parent.mkdir(parents=True)
        out.write_bytes(b'old bytes')
        b.build_file(self.source, out, install=game)
        self.assertEqual(out.with_name('cube.mdl.bak').read_bytes(), b'old bytes')
        read_mdl(out.read_bytes())

    def test_atomic_failure_preserves_original(self):
        target = self.folder / 'old.mdl'
        target.write_bytes(b'old')
        with patch.object(b.os, 'replace', side_effect=OSError('simulated replace failure')):
            with self.assertRaises(OSError):
                b.atomic_write(target, b'new')
        self.assertEqual(target.read_bytes(), b'old')
        self.assertEqual(list(self.folder.glob('*.tmp')), [])

    def test_generation_failure_does_not_publish_partial_lods(self):
        doc = copy.deepcopy(self.doc)
        for frame in doc['frames']:
            frame['positions'] = [[0,0,0] for _ in frame['positions']]
        self.source.write_text(json.dumps(doc), encoding='utf-8')
        out = self.folder / 'broken.mdl'
        with self.assertRaises(ValueError):
            b.build_file(self.source, out, lod=True)
        self.assertFalse(out.exists())
        self.assertFalse(out.with_name('broken_lod1.mdl').exists())

    def test_converter_group_and_uv_roundtrip(self):
        doc = copy.deepcopy(self.doc)
        doc['groups'] = [dict(name='idle', frames=[0,1], interval=.1)]
        model, _ = self.model(doc)
        converted = self.folder / 'roundtrip.json'
        exported = m2z.convert(model.to_bytes(), 'roundtrip', converted, self.palette)
        rebuilt, _ = b.make_model(exported, self.folder, self.palette, alpha_fullbright=True)
        errors, uv_error = check_geometry_uv(exported, rebuilt)
        self.assertLess(max(errors), 1)
        self.assertEqual(uv_error, 0)
        self.assertEqual(len(rebuilt.frames), 1)
        self.assertEqual(rebuilt.frames[0].prefix[16:], model.frames[0].prefix[16:])

    def test_converter_rejects_nonuniform_groups(self):
        doc = copy.deepcopy(self.doc)
        doc['groups'] = [dict(name='idle', frames=[0,1], interval=.1)]
        model, _ = self.model(doc)
        prefix = bytearray(model.frames[0].prefix)
        struct.pack_into('<f', prefix, 20, .35)
        model.frames[0].prefix = bytes(prefix)
        out = self.folder / 'invalid.json'
        with self.assertRaisesRegex(ValueError, 'nonuniform'):
            m2z.convert(model.to_bytes(), 'invalid', out, self.palette)
        self.assertFalse(out.exists())

    def test_cli_report(self):
        result = subprocess.run([sys.executable, str(ROOT / 'zmdl_build.py'), str(self.source),
                                 '--out', str(self.folder / 'cli.mdl'), '--lod', '--dither', '--report'],
                                capture_output=True, text=True, cwd=self.folder)
        self.assertEqual(result.returncode, 0, result.stderr)
        report = json.loads(result.stdout)
        self.assertEqual(report['poses'], 2)
        self.assertEqual(len(report['outputs']), 3)


if __name__ == '__main__':
    unittest.main()
