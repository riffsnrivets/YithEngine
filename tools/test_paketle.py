#!/usr/bin/env python3
"""Tests for paketle.check: what must not be in a release is found, the two pending files only warn."""
import hashlib
from pathlib import Path
import tempfile
import unittest

import idscan
import paketle

PISTOL = (paketle.EXAMPLE / 'models/v_pistol.png').read_bytes()


class Check(unittest.TestCase):
    def check(self, files):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'x.zip'
            paketle.write_zip(path, files)
            return paketle.check(path)

    def test_clean(self):
        self.assertEqual(self.check({'qzero/models/v_pistol.png': PISTOL, 'zbase/pak0.pak':
                                     paketle.make_pak({'progs/soldier.mdl': b'free'})}), ([], []))

    def test_derived_model_by_name(self):
        for files in ({'qzero/progs/dog_lod1.mdl': b'x'}, {'zbase/pak0.pak': paketle.make_pak({'progs/ogre_lod2.mdl': b'x'})}):
            self.assertEqual(len(self.check(files)[0]), 1, files)

    def test_other_pistol(self):
        self.assertEqual(len(self.check({'qzero/models/v_pistol.png': PISTOL + b'x'})[0]), 1)
        self.assertEqual(len(self.check({'qzero/models/v_pistol.mdl': b'x'})[0]), 1)

    def test_by_content(self):
        """Every entry of both lists is a hash the scan looks for, also after a rename and inside a pak."""
        lists = [idscan.load_list(paketle.TOOLS / n) for n in idscan.LISTS]
        self.assertEqual(len(lists[1]), 22)     # 20 models, the old pistol's texture and .mdl
        self.assertTrue(all(kind == 'file' for kind, _ in lists[1]))
        data = b'stands for a listed file'
        key = ('file', hashlib.sha256(data).hexdigest())
        load = idscan.load_list
        idscan.load_list = lambda path: {**load(path), key: 'listed'}
        try:
            for files in ({'a/renamed.bin': data}, {'zbase/pak0.pak': paketle.make_pak({'x/y.lmp': data})}):
                self.assertEqual(len(self.check(files)[0]), 1)
            pending, paketle.PENDING = paketle.PENDING, {key[1]: 'listed'}
            try:
                problems, waiting = self.check({'a/renamed.bin': data})
            finally:
                paketle.PENDING = pending
            self.assertEqual((problems, len(waiting)), ([], 1))
        finally:
            idscan.load_list = load

    def test_pending_is_two_known_files(self):
        known = idscan.load_list(paketle.TOOLS / idscan.LISTS[0])
        self.assertEqual({known[('file', h)] for h in paketle.PENDING}, {'gfx/palette.lmp', 'gfx/pop.lmp'})

    def test_same_input_same_zip(self):
        with tempfile.TemporaryDirectory() as tmp:
            for name in 'ab':
                paketle.write_zip(Path(tmp) / name, {'b': b'2', 'a': b'1'})
            self.assertEqual((Path(tmp) / 'a').read_bytes(), (Path(tmp) / 'b').read_bytes())


if __name__ == '__main__':
    unittest.main()
