import tempfile, unittest
from pathlib import Path

from porter import packfile


class PackFileTest(unittest.TestCase):
    def test_build_read_verify(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            data = d / 'game-data'
            (data / 'RomFS' / 'a' / 'b').mkdir(parents=True)
            (data / 'aoc' / '0').mkdir(parents=True)
            (data / 'sysdata').mkdir()
            (data / 'env.txt').write_text('DM_LANG=zh-Hans\n')   # stays loose
            files = {
                'RomFS/big.bin': b'X' * (200000 + 7),
                'RomFS/a/b/small.txt': b'hello\x00world',
                'RomFS/empty': b'',
                'aoc/0/dlc.dat': b'DLC' * 1000,
            }
            for rel, body in files.items():
                p = data / rel
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_bytes(body)
            out = d / 'Octopath-data.nx2c'
            summary = packfile.build(data, out)
            self.assertEqual(summary['files'], len(files))
            self.assertTrue(out.is_file())
            self.assertFalse((d / 'Octopath-data.nx2c.partial').exists())

            with packfile.Container(out) as c:
                # dirs: RomFS, RomFS/a, RomFS/a/b, aoc, aoc/0, sysdata
                self.assertEqual(c.count, summary['files'] + 6)
                for rel, body in files.items():
                    self.assertEqual(c.read(rel), body, rel)
                    self.assertEqual(c.info(rel)['raw_size'], len(body))
                self.assertEqual(c.read('RomFS/a/b/small.txt'), b'hello\x00world')
                self.assertEqual(c.info('env.txt'), None)        # not in the container
                kids = dict((n.decode(), t) for n, t in c.children('RomFS'))
                self.assertEqual(kids['big.bin'], packfile.T_FILE)
                self.assertEqual(kids['a'], packfile.T_DIR)
                self.assertNotIn('env.txt', kids)

    def test_empty_tree(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            (d / 'data' / 'RomFS').mkdir(parents=True)
            out = d / 'empty.nx2c'
            s = packfile.build(d / 'data', out)
            self.assertEqual(s['files'], 0)
            with packfile.Container(out) as c:
                self.assertEqual(c.children('RomFS'), [])


if __name__ == '__main__':
    unittest.main()
