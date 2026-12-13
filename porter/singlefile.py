# Turning a normal <Game>-data pack into a single-file data pack, and the
# matching install. See nxnative/dm/host/packfs.c and docs/PC_PACKAGING_ZH.md.
#
# The container holds the trees the host mounts through hle_fs (RomFS, aoc,
# sysdata) -- the hundreds of thousands of small files. Loose files stay in
# the pack folder: mods/, shaders.dmsv, the fonts, env.txt, settings.txt,
# nx2a-data.json (read with plain fopen by loader/front/gfx), plus everything
# the game writes at run time. env.txt gains DM_PACKVOL and the three mount
# tokens; without DM_PACKVOL the very same APK reads a normal directory pack.
import shutil
from pathlib import Path

from porter import datapack, packfile

CONTAINER = 'data.nx2c'
TOKENS = {'DM_ROMFS': '@nx2c@RomFS', 'DM_AOC_DIR': '@nx2c@aoc', 'DM_SYSDATA': '@nx2c@sysdata'}


def pack(data_dir, out=None, keep_tree=False, progress=None):
    """Build the container beside the pack, patch env.txt, and (unless asked)
    remove the packed trees from the pack folder. Returns a summary dict."""
    data_dir = Path(data_dir)
    man = datapack.read_manifest(data_dir)
    if not man:
        raise ValueError(f'{data_dir}: not a data pack (no {datapack.MANIFEST})')
    out = Path(out) if out else data_dir / CONTAINER
    summary = packfile.build(data_dir, out, progress=progress)
    env = data_dir / 'env.txt'
    rows = env.read_text(encoding='utf-8').splitlines() if env.is_file() else []
    pkg = man['package']
    shared = f'/sdcard/nsgame/{pkg}'
    # Replace/append each switch; keep the rest byte-for-byte.
    wanted = dict(TOKENS)
    wanted['DM_PACKVOL'] = f'{shared}/{CONTAINER}'
    kept = [r for r in rows if r.split('=', 1)[0] not in wanted and not r.startswith('#')]
    header = [r for r in rows if r.startswith('#')]
    new = header + kept + [f'{k}={v}' for k, v in wanted.items()]
    env.write_text('\n'.join(new) + '\n', encoding='utf-8', newline='\n')
    removed = []
    if not keep_tree:
        for top in packfile.BULK:
            p = data_dir / top
            if p.is_dir():
                shutil.rmtree(p); removed.append(top)
    summary.update(package=pkg, container=str(out), env_rows=len(wanted), removed=removed,
                   loose=sorted(p.name for p in data_dir.iterdir()))
    return summary


def install_layout(data_dir):
    """What "porter install --single-file" pushes: the whole loose pack folder
    (now only a handful of files) plus the container already inside it. The
    regular install logic handles it unchanged -- env.txt's DM_PACKVOL makes
    the APK read the container. Returns a description for --json/progress."""
    data_dir = Path(data_dir)
    c = data_dir / CONTAINER
    if not c.is_file():
        raise ValueError(f'{data_dir}: no {CONTAINER}; run "porter pack" first')
    with packfile.Container(c) as v:
        return dict(container=str(c), entries=v.count, bytes=c.stat().st_size,
                    loose=sorted(p.name for p in data_dir.iterdir()),
                    env_single='DM_PACKVOL=' in (data_dir / 'env.txt').read_text(encoding='utf-8'))
