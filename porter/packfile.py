# The single-file data pack: NX2C (nx2Arm container), version 1.
#
# Why: a port's RomFS alone can hold 200,000+ small files. Even with adb's tar
# batching, that is 200,000 directory entries on the device, a slow `find` on
# every reinstall and a folder no file manager wants to open. NX2C packs the
# read-only bulk of the data pack (RomFS/, mods/, aoc/, sysdata/) into ONE file
# the host reads directly -- an OBB-like expansion file, but with its own index
# and no extraction on the device.
#
# What stays loose beside the container: mods/ and shaders.dmsv are read by
# front_android.c, gfx_vk_shader.c and loader.c with plain fopen()/open() (not
# through the FS hooks), so they cannot come from the container without
# rewriting those readers; they are a handful of large files, not the problem.
# Also loose: env.txt, settings.txt, log.txt, nx2a-data.json, the fonts, and
# everything the game writes at run time (saves/, captured_shaders/,
# screenshots). The container holds only the trees the FS hooks mount:
# RomFS/, aoc/, sysdata/.
#
# Layout (all little-endian; offsets absolute within the file):
#   header   64 bytes: magic[8] "NX2CONT1", u32 version=1, u32 flags=0,
#                     u64 index_off, u64 index_len, u64 data_off,
#                     u64 total_size, u64 count, u64 reserved
#   names    concatenated relative POSIX paths (bytes), referenced by offset
#   index    count * 40 bytes, sorted by path:
#                     u64 name_off, u32 name_len, u8 type (0 dir / 1 file),
#                     u8 flags (bit0: NXZR zstd-packed), u16 pad,
#                     u64 off, u64 size, u64 raw_size
#   data     file bytes, each starting at a 16-byte-aligned offset
#
# Directories are stored explicitly (off=size=0), so a directory listing is a
# binary search for "<dir>/" plus a scan while that prefix matches.
import hashlib
import os
import struct
from pathlib import Path

MAGIC = b'NX2CONT1'
VERSION = 1
HDR = struct.Struct('<8sIIQQQQQ')   # 56 bytes + 8 reserved = 64
ENT = struct.Struct('<QIBBHQQQ')    # 40 bytes
HDR_SIZE = 64
ALIGN = 16
T_DIR, T_FILE = 0, 1
# The top-level pack folders that go into the container; everything else is
# left loose next to it (see the module comment).
BULK = ('RomFS', 'aoc', 'sysdata')


def _rel(p):
    return p.as_posix().encode('utf-8')


class Container:
    """Read-only view of an NX2C file. The host has its own C reader; this one
    is for the porter (verify) and for tests."""

    def __init__(self, path):
        self.path = Path(path)
        self.f = self.path.open('rb')
        head = self.f.read(HDR_SIZE)
        magic, ver, flags, io, il, do, total, count = HDR.unpack_from(head)
        if magic != MAGIC or ver != VERSION:
            raise ValueError(f'{path}: not an NX2C v{VERSION} container')
        if flags & ~1:
            raise ValueError(f'{path}: unknown container flags {flags:#x}')
        self.flags, self.index_off, self.index_len = flags, io, il
        self.data_off, self.total, self.count = do, total, count
        self.f.seek(io)
        raw = self.f.read(il)
        if len(raw) != il or il != count * ENT.size:
            raise ValueError(f'{path}: short or mis-sized index')
        self.ents = [ENT.unpack_from(raw, i * ENT.size) for i in range(count)]
        # Read the whole name area once: it is a few MB at most.
        name_start = HDR_SIZE
        self.f.seek(name_start)
        self.name_area = self.f.read(io - name_start)
        self.paths = []
        for name_off, name_len, *_ in self.ents:
            self.paths.append(self.name_area[name_off:name_off + name_len])
        if self.paths != sorted(self.paths):
            raise ValueError(f'{path}: index is not sorted by path')

    def close(self):
        self.f.close()

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.close()

    def find(self, rel):
        """Index position of rel (bytes) or None."""
        lo, hi = 0, len(self.paths)
        while lo < hi:
            m = (lo + hi) // 2
            if self.paths[m] < rel:
                lo = m + 1
            else:
                hi = m
        return lo if lo < len(self.paths) and self.paths[lo] == rel else None

    def info(self, rel):
        i = self.find(rel if isinstance(rel, bytes) else rel.encode('utf-8'))
        if i is None:
            return None
        name_off, name_len, typ, flags, pad, off, size, raw_size = self.ents[i]
        return dict(type=typ, flags=flags, off=off, size=size, raw_size=raw_size)

    def read(self, rel):
        x = self.info(rel)
        if x is None or x['type'] != T_FILE:
            raise FileNotFoundError(rel)
        self.f.seek(x['off'])
        data = self.f.read(x['size'])
        if len(data) != x['size']:
            raise ValueError(f'{rel}: short data')
        if x['flags'] & 1:
            from porter.romfs_pack import zstd_mod, unpack_bytes
            zstd = zstd_mod()
            if not zstd:
                raise RuntimeError('a packed entry needs backports.zstd')
            return unpack_bytes(data, zstd)
        return data

    def children(self, rel=''):
        """[(name bytes, type)] directly under rel ('' = root's bulk folders)."""
        pref = (rel.rstrip('/') + '/').encode('utf-8') if rel else b''
        out = []
        for p, e in zip(self.paths, self.ents):
            if pref and not p.startswith(pref):
                continue
            rest = p[len(pref):]
            if not rest or b'/' in rest.rstrip(b'/'):
                continue
            name = rest.rstrip(b'/')
            if name:
                out.append((name, e[2]))
        return out


def build(data_dir, out, *, include=BULK, progress=None):
    """Build out (a file) from data_dir/<each of include>. Returns a summary
    dict. Existing files in out's folder are untouched."""
    data_dir, out = Path(data_dir), Path(out)
    files, dirs = [], []
    for top in include:
        root = data_dir / top
        if not root.is_dir():
            continue
        dirs.append(top.encode('utf-8'))
        for p in sorted(root.rglob('*'), key=lambda x: _rel(x.relative_to(root))):
            rel = _rel(p.relative_to(data_dir))
            (files if p.is_file() else dirs).append(rel)
    entries = sorted(set(dirs + files))
    file_map = {}
    for top in include:
        root = data_dir / top
        if not root.is_dir():
            continue
        for p in root.rglob('*'):
            if p.is_file():
                file_map[_rel(p.relative_to(data_dir))] = p

    name_area = bytearray()
    name_off = {}
    recs = []
    for rel in entries:
        name_off[rel] = len(name_area)
        name_area += rel
        typ = T_DIR if rel in dirs else T_FILE
        recs.append([name_off[rel], len(rel), typ, 0, 0, 0, 0, 0])

    index_off = HDR_SIZE + len(name_area)
    index_len = len(entries) * ENT.size
    data_off = index_off + index_len
    pos = data_off
    fi = 0
    for n, rel in enumerate(entries):
        if rel in dirs:
            continue
        src = file_map[rel]
        size = src.stat().st_size
        pos = (pos + ALIGN - 1) // ALIGN * ALIGN
        recs[n] = [name_off[rel], len(rel), T_FILE, 0, 0, pos, size, size]
        pos += size
        fi += 1
        if progress and fi % 500 == 0:
            progress(fi, len(file_map))

    total = pos
    out.parent.mkdir(parents=True, exist_ok=True)
    tmp = out.with_name(out.name + '.partial')
    if tmp.exists():
        tmp.unlink()
    with tmp.open('wb') as f:
        f.write(HDR.pack(MAGIC, VERSION, 0, index_off, index_len, data_off, total, len(entries))
                + b'\0' * (HDR_SIZE - HDR.size))
        f.write(name_area)
        for r in recs:
            f.write(ENT.pack(*r))
        # Second pass: copy the file bytes at their recorded offsets.
        for r, rel in zip(recs, entries):
            if rel in dirs:
                continue
            f.seek(r[5])
            with file_map[rel].open('rb') as s:
                while chunk := s.read(8 << 20):
                    f.write(chunk)
        f.truncate(total)
        f.flush()
        os.fsync(f.fileno())
    tmp.replace(out)
    with Container(out) as c:
        verify_against(c, data_dir, include=include)
    return dict(files=len(file_map), dirs=len(dirs), bytes=total - data_off,
                index_bytes=index_len, name_bytes=len(name_area), container_bytes=total)


def verify_against(c, data_dir, *, include=BULK):
    """Check every bulk file's size and sha256 against its source."""
    for top in include:
        root = Path(data_dir) / top
        if not root.is_dir():
            continue
        for p in root.rglob('*'):
            if not p.is_file():
                continue
            rel = _rel(p.relative_to(data_dir))
            x = c.info(rel)
            if not x or x['type'] != T_FILE or x['size'] != p.stat().st_size:
                raise ValueError(f'{rel}: missing or wrong size in container')
            got = hashlib.sha256(c.read(rel)).digest()
            want = hashlib.sha256(p.read_bytes()).digest()
            if got != want:
                raise ValueError(f'{rel}: content mismatch')
