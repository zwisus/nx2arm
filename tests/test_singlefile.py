import json, tempfile, unittest
from pathlib import Path

from porter import datapack, singlefile


def make_pack(d):
    data = d / 'Octopath-data'
    for sub in ('RomFS/a/b', 'aoc/0', 'sysdata/0100000000000802', 'mods'):
        (data / sub).mkdir(parents=True, exist_ok=True)
    (data / 'RomFS/a/b/x.bin').write_bytes(b'X' * 10000)
    (data / 'aoc/0/dlc').write_bytes(b'D' * 2000)
    (data / 'sysdata/0100000000000802/mii').write_bytes(b'M' * 500)
    (data / 'mods/main.nso').write_bytes(b'N' * 30000)
    (data / 'shaders.dmsv').write_bytes(b'S' * 100)
    (data / 'env.txt').write_text('# a comment\nDM_LANG=zh-Hans\nDM_ROMFS=/sdcard/nsgame/pkg/RomFS\n')
    (data / 'settings.txt').write_text('touch=1\n')
    (data / datapack.MANIFEST).write_text(json.dumps(dict(package='com.example.octopath', name='Octopath', bytes=43000, files=5)))
    return data


class SingleFileTest(unittest.TestCase):
    def test_pack_and_layout(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td); data = make_pack(d)
            s = singlefile.pack(data)
            self.assertEqual(s['files'], 3)                       # RomFS, aoc, sysdata
            self.assertEqual(s['package'], 'com.example.octopath')
            self.assertEqual(set(s['removed']), {'RomFS', 'aoc', 'sysdata'})
            c = data / singlefile.CONTAINER
            self.assertTrue(c.is_file())
            # The loose files stayed; the packed trees are gone.
            self.assertTrue((data / 'mods/main.nso').is_file())
            self.assertTrue((data / 'shaders.dmsv').is_file())
            self.assertFalse((data / 'RomFS').exists())
            env = (data / 'env.txt').read_text(encoding='utf-8')
            self.assertIn('# a comment', env)
            self.assertIn('DM_LANG=zh-Hans', env)
            self.assertIn('DM_PACKVOL=/sdcard/nsgame/com.example.octopath/data.nx2c', env)
            self.assertIn('DM_ROMFS=@nx2c@RomFS', env)
            self.assertIn('DM_AOC_DIR=@nx2c@aoc', env)
            self.assertIn('DM_SYSDATA=@nx2c@sysdata', env)
            info = singlefile.install_layout(data)
            self.assertTrue(info['env_single'])
            self.assertEqual(info['entries'], s['files'] + 7)   # 7 directories
            self.assertIn('data.nx2c', info['loose'])

    def test_keep_tree(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td); data = make_pack(d)
            singlefile.pack(data, keep_tree=True)
            self.assertTrue((data / 'RomFS/a/b/x.bin').is_file())

    def test_install_without_pack_fails(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td); data = make_pack(d)
            with self.assertRaises(ValueError):
                singlefile.install_layout(data)


if __name__ == '__main__':
    unittest.main()
