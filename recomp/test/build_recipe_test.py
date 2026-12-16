"""Synthetic recompiler and build recipe checks. Run with python -B."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time
from types import SimpleNamespace
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'recomp'), str(ROOT / 'android/tools')]

from build_device_common import BuildError
from build_device_game import compile_jobs
from discover import Discovery
from elfload import Image, Segment
from main import apply_patches, emit_variant

LEAF = bytes.fromhex('00 48 70 47 11 22 33 44')
PATCHES = [
    dict(id='literal', addr='0x1004', orig='11223344', new='55667788', stage=1, kind='thumb_insn'),
    dict(id='overlap', addr='0x1005', orig='6677', new='99aa', stage=1, kind='literal'),
    dict(id='data', addr='0x2000', orig='01000000', new='02000000', stage=2, kind='data32'),
]


def make_image(n=1):
    im = Image.__new__(Image)
    im.segs = [Segment(0x1000, LEAF * n, len(LEAF) * n, 5),
               Segment(0x2000, bytes.fromhex('01000000'), 4, 6)]
    im.text = im.segs[0]
    im.text_start = im.text.vaddr
    im.text_end = im.text.end
    im.imports = []
    return im


def emit(im, meta, out, applied, *, no_report):
    disc = Discovery(im, verbose=False, meta_dir=meta)
    disc.funcs = dict.fromkeys(range(im.text_start, im.text_end, len(LEAF)), True)
    args = SimpleNamespace(only=None, test_mode=False, per_file=1, no_patch_site_report=no_report)
    emit_variant(args, disc, disc.funcs, out, applied, time.monotonic())


class BuildRecipeTest(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.meta = self.root / 'meta'
        self.meta.mkdir()

    def manifest(self, patches, name='patches.json'):
        path = self.root / name
        path.write_text(json.dumps(dict(patches=patches, rejected=[])))
        return path

    def test_patch_stages_and_folded_literal(self):
        manifest = self.manifest(PATCHES)
        for stage in (1, 2):
            with self.subTest(stage=stage):
                im = make_image()
                text = im.text
                applied = apply_patches(im, manifest, stage)
                self.assertIs(im.text, text)
                self.assertEqual(im.read(0x1004, 4), bytes.fromhex('5599aa88'))
                self.assertEqual(im.u32(0x2000), stage)
                out = self.root / f'stage{stage}'
                emit(im, self.meta, out, applied, no_report=True)
                self.assertIn('0x88aa9955', (out / 'gen_000.c').read_text())
                table = (out / 'data_patches.c').read_text()
                if stage == 1:
                    self.assertNotIn('0x00002000u', table)
                else:
                    self.assertIn('{0x00002000u, 0x00000002u}', table)

    def test_rejects_bad_originals(self):
        for patches in ([dict(PATCHES[0], orig='ffffffff')],
                        [PATCHES[0], dict(PATCHES[1], orig='2233')]):
            with self.subTest(patches=patches):
                with self.assertRaisesRegex(SystemExit, 'original bytes mismatch'):
                    apply_patches(make_image(), self.manifest(patches), 1)

    def test_patches_are_visible_to_next_manifest(self):
        im = make_image()
        apply_patches(im, self.manifest(PATCHES[:1]), 1)
        apply_patches(im, self.manifest(PATCHES[1:2], 'next.json'), 1)
        self.assertEqual(im.read(0x1004, 4), bytes.fromhex('5599aa88'))

    def test_report_does_not_change_generated_output(self):
        manifest = self.manifest(PATCHES)
        with_report, without_report = self.root / 'report', self.root / 'no-report'
        for out, no_report in ((with_report, False), (without_report, True)):
            im = make_image()
            emit(im, self.meta, out, apply_patches(im, manifest, 2), no_report=no_report)
        report = with_report / 'patch_sites.txt'
        report_bytes = report.read_bytes()
        self.assertIn(b'not decoded as code', report_bytes)
        self.assertFalse((without_report / report.name).exists())

        def generated(out):
            return {p.name: p.read_bytes() for p in out.iterdir() if p.suffix in ('.c', '.h')}

        def stats(out):
            doc = json.loads((out / 'recomp_stats.json').read_text())
            del doc['stats']['time']
            return doc

        self.assertEqual(generated(with_report), generated(without_report))
        self.assertEqual(stats(with_report), stats(without_report))
        im = make_image()
        emit(im, self.meta, with_report, apply_patches(im, manifest, 2), no_report=True)
        self.assertEqual(report.read_bytes(), report_bytes)

    def test_recipe_worker_count(self):
        self.assertEqual(compile_jobs({}), 2)
        for n in (1, 4, 8):
            with self.subTest(n=n):
                self.assertEqual(compile_jobs({'GR_PC_COMPILE_JOBS': str(n)}), n)
        for value in ('0', '9', 'invalid'):
            with self.subTest(value=value):
                with self.assertRaisesRegex(BuildError, 'GR_PC_COMPILE_JOBS must be an integer from 1 to 8'):
                    compile_jobs({'GR_PC_COMPILE_JOBS': value})

    def test_pc_rejects_invalid_worker_counts_before_opening_apk(self):
        for value in ('0', '9', 'invalid'):
            with self.subTest(value=value):
                result = subprocess.run([sys.executable, '-B', ROOT / 'android/tools/build_bootstrap_on_pc.py',
                                         '--apk', '/unused.apk', '--dump', '/unused', '--out', '/unused-out',
                                         '--compile-jobs', value], capture_output=True, text=True)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertIn('error: argument --compile-jobs:', result.stderr)


if __name__ == '__main__':
    unittest.main()
