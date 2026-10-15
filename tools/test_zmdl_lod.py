"""Run: python -m unittest -v test_zmdl_lod (no game executable needed)."""
import copy
import hashlib
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

import numpy as np
import zmdl_lod as z

ROOT = Path(__file__).resolve().parent


def check_lod(test, base, builder, output):
    """Independent output checks: byte-preserved tracks and triangle orientation."""
    parsed = z.read_mdl(output.to_bytes())
    z.assert_metadata(base, parsed)
    test.assertEqual(parsed.to_bytes(), output.to_bytes())
    source_tracks = {
        (st, b''.join(p.vertices[4*v:4*v+4] for p in base.poses))
        for v, st in enumerate(base.stverts)
    }
    for v, st in enumerate(parsed.stverts):
        track = (st, b''.join(p.vertices[4*v:4*v+4] for p in parsed.poses))
        test.assertIn(track, source_tracks)  # no invented xyz/normal/UV in ANY pose
    xyz, old = parsed.positions(), base.positions()
    live = np.flatnonzero(builder.alive)
    test.assertEqual(len(live), len(parsed.triangles))
    seen = set()
    width = z.HEADER.unpack(base.header)[13]

    def texture_area(model, triangle):
        points = []
        for v in triangle[1:]:
            seam, s, t = model.stverts[v]
            points.append((s + (width // 2 if seam and not triangle[0] else 0), t))
        a, b, c = points
        return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])

    for tid, tri in zip(live, parsed.triangles):
        key = tuple(sorted(tri[1:]))
        test.assertEqual(len(set(tri[1:])), 3)
        test.assertNotIn(key, seen)
        seen.add(key)
        test.assertEqual(tri[0], base.triangles[tid][0])
        old_uv_area = texture_area(base, base.triangles[tid])
        if old_uv_area:
            test.assertGreater(old_uv_area * texture_area(parsed, tri), 0)
        a, b, c = tri[1:]
        aa, bb, cc = base.triangles[tid][1:]
        cross = np.cross(xyz[:, b] - xyz[:, a], xyz[:, c] - xyz[:, a])
        original = np.cross(old[:, bb] - old[:, aa], old[:, cc] - old[:, aa])
        test.assertGreater(float(cross[0] @ original[0]), 0)
        meaningful = np.linalg.norm(original, axis=1) > builder.eps
        test.assertTrue(np.all(np.linalg.norm(cross[meaningful], axis=1) > builder.eps))

    for v in range(len(base.stverts)):
        root = v
        while builder.parent[root] != root:
            root = int(builder.parent[root])
        test.assertEqual(bool(base.stverts[v][0]), bool(base.stverts[root][0]))


class MDLTests(unittest.TestCase):
    def test_roundtrip_single_and_grouped(self):
        for grouped in (False, True):
            raw = z.fixture(grouped)
            model = z.read_mdl(raw)
            self.assertEqual(model.to_bytes(), raw)
            self.assertEqual(len(model.frames), 2)
            self.assertEqual(len(model.poses), 3 if grouped else 2)
            self.assertEqual(z.HEADER.unpack(raw[:84])[0:2], (b'IDPO', 6))
            self.assertEqual(model.trailer, b'roundtrip-tail')

    def test_truncation_at_every_byte(self):
        raw = z.fixture(True)
        end = len(raw) - len(b'roundtrip-tail')
        for n in range(end):
            with self.assertRaises(z.FormatError, msg=f'cut at {n}'):
                z.read_mdl(raw[:n])

    def test_bad_header_and_index(self):
        raw = z.fixture(False)
        for offset, value in ((4, 7), (48, -1), (52, 0), (60, 2**30)):
            bad = bytearray(raw)
            struct.pack_into('<i', bad, offset, value)
            with self.assertRaises(z.FormatError):
                z.read_mdl(bytes(bad))
        m = z.read_mdl(raw)
        m.triangles[0] = (1, -1, 1, 2)
        with self.assertRaises(z.FormatError):
            z.read_mdl(m.to_bytes())

    def test_invalid_groups_and_normal(self):
        raw = bytearray(z.fixture(True))
        struct.pack_into('<f', raw, 92, float('nan'))
        with self.assertRaises(z.FormatError):
            z.read_mdl(bytes(raw))
        model = z.read_mdl(z.fixture(True))
        pose = model.poses[0]
        vertices = bytearray(pose.vertices)
        vertices[3] = 162
        pose.vertices = bytes(vertices)
        with self.assertRaises(z.FormatError):
            z.read_mdl(model.to_bytes())

    def test_lods_metadata_tracks_and_geometry(self):
        for grouped in (False, True):
            model = z.read_mdl(z.fixture(grouped))
            builder = z.Simplifier(model)
            last = len(model.triangles)
            for ratio in (.5, .25):
                lod, stats = builder.run_to(ratio)
                check_lod(self, model, builder, lod)
                self.assertLess(len(lod.triangles), last)
                self.assertLessEqual(len(lod.triangles), stats['target_triangles'])
                self.assertGreaterEqual(stats['max_deviation'], stats['mean_deviation'])
                last = len(lod.triangles)

    def test_all_animation_poses_contribute(self):
        base = z.read_mdl(z.fixture(True))
        bent = copy.deepcopy(base)
        vertices = bytearray(bent.poses[2].vertices)
        vertices[12 * 4 + 2] = 200  # change ONLY third pose (not every-fourth sample)
        bent.poses[2].vertices = bytes(vertices)
        a, b = z.Simplifier(base), z.Simplifier(bent)
        self.assertEqual(b.q.shape[1], 3)
        np.testing.assert_array_equal(a.q[:, :2], b.q[:, :2])
        self.assertFalse(np.allclose(a.q[:, 2], b.q[:, 2]))
        ac = {(k, d): cost for cost, k, d, _, _ in a.heap}
        bc = {(k, d): cost for cost, k, d, _, _ in b.heap}
        self.assertTrue(any(abs(ac[key] - bc[key]) > 1 for key in ac))

    def test_seams_are_hard_constraints(self):
        model = z.read_mdl(z.fixture(False))
        model.stverts[12] = (32, 2, 2)
        builder = z.Simplifier(model)
        self.assertFalse(any(12 in (k, d) for _, k, d, _, _ in builder.heap))

    def test_nonmanifold_edges_locked(self):
        model = z.read_mdl(z.fixture(False))
        # (1,5) has two adjacent grid triangles; add a third distinct face.
        model.triangles.append((1, 1, 5, 24))
        builder = z.Simplifier(model)
        self.assertTrue({1, 5}.issubset(builder.locked))

    def test_deterministic_bytes_and_report(self):
        model = z.read_mdl(z.fixture(True))
        a, ar = z.Simplifier(model).run_to(.25)
        b, br = z.Simplifier(model).run_to(.25)
        self.assertEqual(a.to_bytes(), b.to_bytes())
        self.assertEqual(ar, br)

    def test_report_matches_direct_correspondence_distances(self):
        model = z.read_mdl(z.fixture(True))
        builder = z.Simplifier(model)
        _, stats = builder.run_to(.25)
        xyz = model.positions()
        distances = []
        for v in range(len(model.stverts)):
            root = v
            while builder.parent[root] != root:
                root = int(builder.parent[root])
            distances.extend(np.linalg.norm(xyz[:, v] - xyz[:, root], axis=1))
        self.assertAlmostEqual(stats['mean_deviation'], float(np.mean(distances)))
        self.assertAlmostEqual(stats['max_deviation'], float(np.max(distances)))


class PakAndCLITests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(dir=ROOT)
        self.root = Path(self.temp.name)

    def tearDown(self):
        self.temp.cleanup()

    def pak(self):
        data = z.fixture(True)
        directory = struct.pack('<56sii', b'progs/test.mdl', 12, len(data))
        raw = struct.pack('<4sii', b'PACK', 12 + len(data), 64) + data + directory
        path = self.root / 'test.pak'
        path.write_bytes(raw)
        return path, data

    def command(self, *args):
        return subprocess.run([sys.executable, str(ROOT / 'zmdl_lod.py'), *map(str, args)],
                              cwd=self.root, capture_output=True, text=True)

    def test_pak_read_and_no_mutation(self):
        pak, data = self.pak()
        before = hashlib.sha256(pak.read_bytes()).digest()
        self.assertEqual(z.read_pak(pak, 'progs/test.mdl'), data)
        result = self.command('--from-pak', pak, 'progs/test.mdl', '--report')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(len(list((self.root / 'out/progs').glob('*.mdl'))), 2)
        self.assertEqual(hashlib.sha256(pak.read_bytes()).digest(), before)
        with self.assertRaises(z.FormatError):
            z.read_pak(pak, 'missing.mdl')
        with self.assertRaises(z.FormatError):
            z.read_pak(pak, '../test.mdl')

    def test_bad_pak_bounds(self):
        pak, _ = self.pak()
        raw = bytearray(pak.read_bytes())
        struct.pack_into('<i', raw, 4, len(raw) + 1)
        pak.write_bytes(raw)
        with self.assertRaises(z.FormatError):
            z.read_pak(pak, 'progs/test.mdl')

    def test_batch_skips_lods_and_preserves_sources(self):
        raw = z.fixture(False)
        (self.root / 'one.mdl').write_bytes(raw)
        (self.root / 'two.MDL').write_bytes(raw)
        (self.root / 'skip_LODwhatever.MDL').write_bytes(b'not a model')
        result = self.command('--batch', self.root, '--report')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(len(list(self.root.glob('*_lod?.mdl'))), 4)
        self.assertEqual((self.root / 'one.mdl').read_bytes(), raw)
        again = self.command('--batch', self.root)
        self.assertEqual(again.returncode, 0, again.stderr)
        self.assertEqual(len(list(self.root.glob('*_lod?.mdl'))), 4)

    def test_batch_reports_failure_but_continues(self):
        (self.root / 'bad.mdl').write_bytes(b'bad')
        (self.root / 'good.mdl').write_bytes(z.fixture(False))
        result = self.command('--batch', self.root)
        self.assertEqual(result.returncode, 1)
        self.assertIn('bad.mdl: ERROR', result.stderr)
        self.assertTrue((self.root / 'good_lod2.mdl').exists())

    def test_selftest_no_output_and_cli_validation(self):
        pak, _ = self.pak()
        result = self.command('--selftest', '--from-pak', pak, 'progs/test.mdl')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('SELFTEST PASS', result.stdout)
        self.assertFalse((self.root / 'out').exists())
        for ratios in (('nan', '.25'), ('0', '.25'), ('.25', '.5'), ('2', '.25')):
            result = self.command('--selftest', '--ratios', *ratios)
            self.assertEqual(result.returncode, 2)


if __name__ == '__main__':
    unittest.main()
