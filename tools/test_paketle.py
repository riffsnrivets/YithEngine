#!/usr/bin/env python3
"""Tests for paketle.check: what must not be in a release is found, only the listed exception passes."""
import hashlib
from pathlib import Path
import tempfile
import unittest

import idscan
import kimlik_check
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
                                     paketle.make_pak({'progs/soldier.mdl': b'free'})}), [])

    def test_derived_model_by_name(self):
        for files in ({'qzero/progs/dog_lod1.mdl': b'x'}, {'zbase/pak0.pak': paketle.make_pak({'progs/ogre_lod2.mdl': b'x'})}):
            self.assertEqual(len(self.check(files)), 1, files)

    def test_other_pistol(self):
        self.assertEqual(len(self.check({'qzero/models/v_pistol.png': PISTOL + b'x'})), 1)
        self.assertEqual(len(self.check({'qzero/models/v_pistol.mdl': b'x'})), 1)

    def test_by_content(self):
        """Every entry of both lists is a hash the scan looks for, also after a rename and inside a pak."""
        lists = [idscan.load_list(paketle.TOOLS / n) for n in idscan.LISTS]
        self.assertEqual(len(lists[1]), 22)     # 20 models, the old pistol's texture and .mdl
        self.assertTrue(all(kind == 'file' for kind, _ in lists[1]))
        data = b'stands for a listed file'
        key = ('file', hashlib.sha256(data).hexdigest())
        load = idscan.load_list
        idscan.load_list = lambda path: load(path) if path == paketle.EXCEPTIONS else {**load(path), key: 'listed'}
        try:
            for files in ({'a/renamed.bin': data}, {'zbase/pak0.pak': paketle.make_pak({'x/y.lmp': data})}):
                self.assertEqual(len(self.check(files)), 1)
            with tempfile.TemporaryDirectory() as tmp:
                real, paketle.EXCEPTIONS = paketle.EXCEPTIONS, Path(tmp) / 'list.txt'
                try:
                    paketle.EXCEPTIONS.write_text('file %s x\n' % key[1])
                    self.assertEqual(self.check({'a/renamed.bin': data}), [])
                finally:
                    paketle.EXCEPTIONS = real
        finally:
            idscan.load_list = load

    def test_palette_is_the_only_exception(self):
        known = idscan.load_list(paketle.TOOLS / idscan.LISTS[0])
        self.assertEqual([known[k] for k in idscan.load_list(paketle.EXCEPTIONS)], ['gfx/palette.lmp'])

    def test_pop_lmp_stays_out(self):
        self.assertTrue(paketle.LQ_SKIP.match('gfx/pop.lmp'))
        self.assertFalse(paketle.LQ_SKIP.match('gfx/palette.lmp'))

    def test_name_in_texts(self):
        """Only what a player can see counts: not licences, comments of a .cfg, or what the game folder replaces."""
        bad = [{'OKUBENI.txt': b'needs Quake'}, {'qzero/a.lua': b'-- QuakeSpasm'}, {'OKUBENI.txt': b'start zero.exe'},
               {'zbase/pak0.pak': paketle.make_pak({'a.cfg': b'echo LibreQuake'})}]
        good = [{'THIRD_PARTY.md': b'Quake', 'zbase/docs/CREDITS.txt': b'Quake', 'qzero/gfx/KAYNAK.md': b'Quake'},
                {'qzero/README.md': b'`quake.rc` starts it', 'OKUBENI.txt': b'https://github.com/x/ZeroEngine'},
                {'zbase/pak0.pak': paketle.make_pak({'a.cfg': b'bind a b // QuakeWorld', 'quake.rc': b'echo Quake'}),
                 'qzero/quake.rc': b'exec a.cfg'}]
        self.assertEqual([len(self.check(f)) for f in bad], [1] * len(bad))
        self.assertEqual([self.check(f) for f in good], [[]] * len(good))

    def test_name_in_pictures(self):
        for picture in kimlik_check.PICTURES:
            base = {'zbase/pak0.pak': paketle.make_pak({picture: b'theirs'})}
            self.assertEqual(len(self.check(base)), 1)
            self.assertEqual(len(self.check({**base, 'qzero/' + picture: b'theirs'})), 1)
            self.assertEqual(self.check({**base, 'qzero/' + picture: b'ours'}), [])

    def test_name_in_source(self):
        """Comments and includes are not literals; an escaped quote does not end one."""
        source = '#include "quakedef.h"\n/* "Quake" */ // "Quake"\nx = \'"\'; f ("a \\" Quake");'
        self.assertEqual(kimlik_check.literals(source), [(3, 'a \\" Quake')])

    def test_same_input_same_zip(self):
        with tempfile.TemporaryDirectory() as tmp:
            for name in 'ab':
                paketle.write_zip(Path(tmp) / name, {'b': b'2', 'a': b'1'})
            self.assertEqual((Path(tmp) / 'a').read_bytes(), (Path(tmp) / 'b').read_bytes())


if __name__ == '__main__':
    unittest.main()
