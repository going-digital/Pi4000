#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Offline THEA1200 checks. Only the explicit fel command contacts USB."""
import argparse
import hashlib
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import analyse

MiB = 1 << 20
MBR_SIZE = 16384
ID = '98dc9115761608ff'
HASHES = {
    'Boot0.bin': '55a604fa411699584320372c1ba334521c28d5b3acce4d993b13915d49692a4b',
    'Boot1.bin': 'dd76d02a8f3e9e8aba77693a1b979a851c0b46393c963081785e27d5342e4f08',
    'NandInfo.bin': 'b21ea7ebd017d11246551c2a1fdcbb70adb4fc0753fd18160532420945900921',
    'nanda.img.000000': '18d5705cc46bdd8f8b603bcbc01e269e883a7304bbe90ce6c7966ccd1f07daac',
    'nandb.img.000000': '652e35d2ee45d82dc51c66b7e319e23a1d9b2d0cdec217a35af892db29a33fe7',
}


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def regular(path, size):
    require(not path.is_symlink() and path.is_file() and path.stat().st_size == size,
            f'Expected regular {size}-byte file {path}')


def fel(run=subprocess.check_output):
    # No generic command forwarding. Attach one board only.
    output = run(['sunxi-fel', 'version'], text=True, timeout=8).strip()
    require(re.fullmatch(r'AWUSBFEX soc=00001728\(H6\) [0-9a-f]{8} ver=[0-9a-f]{4} '
                         r'[0-9a-f]{2} [0-9a-f]{2} scratchpad=[0-9a-f]{8} '
                         r'[0-9a-f]{8} [0-9a-f]{8}', output), 'Missing or unexpected H6 reply')
    print('H6 FEL version received. Board identity and RAM boot still unverified.')


def driver(image):
    """Inspect relocations without loading or executing nand.ko."""
    targets = {
        ('first_scan_all_blocks', 'erase_block'),
        ('second_scan_all_blocks', 'erase_block'),
        ('nand_thread', 'nand_read_reclaim'),
        ('nftl_thread', 'static_wear_leveling'),
        ('m0_read_page_start', 'ndfc_enable_ecc'),
        ('m0_read_page_start', 'ndfc_enable_randomize'),
        ('m0_read_page_end_not_retry', 'ndfc_check_ecc'),
        ('m0_read_page_end_not_retry', 'ndfc_update_ecc_sta_and_spare_data'),
    }
    tool = ['llvm-objdump'] if shutil.which('llvm-objdump') else ['xcrun', 'llvm-objdump']
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp)/'nand.ko'
        path.write_bytes(analyse.stock_module(image))
        text = subprocess.check_output(tool+['-dr', str(path)], text=True, timeout=25)
    caller = None
    for line in text.splitlines():
        label = re.match(r'^[0-9a-f]+ <([^>]+)>:', line)
        if label:
            caller = label[1]
        call = re.search(r'([0-9a-f]+):\s+R_AARCH64_CALL26\s+(\w+)$', line)
        if call and (caller, call[2]) in targets:
            targets.remove((caller, call[2]))
            print(f'call at {int(call[1],16):#x}: {caller} -> {call[2]}')
    require(not targets, 'Unconfirmed module references '+str(sorted(targets)))
    print('Stock module excluded from RAM environment.')


def board(boot0, boot1):
    count = struct.unpack_from('<I', boot1, 32)[0]
    require(0 < count <= 10, 'Invalid TOC count')
    end = 64 + count*368
    parts = {}
    for i in range(count):
        label, start, size = struct.unpack_from('<64sII', boot1, 64+i*368)
        name = label.split(b'\0')[0].decode('ascii')
        require(name and name not in parts and start >= end and 0 < size <= len(boot1)-start,
                'Invalid TOC item')
        parts[name] = boot1[start:start+size]
        end = start+size
    print('Boot1 contents:', ', '.join(parts))
    reader = parts['u-boot']
    for offset, value in ((0x67c0, 0xe1a00285), (0x67c4, 0xe3a01020),
                          (0x67f4, 0xe3032ffc), (0x68b8, 0xe3550004)):
        require(struct.unpack_from('<I', reader, offset)[0] == value, 'Unknown MBR reader')
    require(reader[0x7ef32:0x7ef3a] == b'softw411', 'Unknown MBR marker')
    print('Stock reader matches four logical sector probes at 0, 32, 64, 96.')
    tree = parts['dtb']
    magic, size = struct.unpack_from('>II', tree)
    require(magic == 0xd00dfeed and 40 <= size <= len(tree), 'Bad device tree')
    with tempfile.TemporaryDirectory() as folder:
        f = Path(folder)/'board.dtb'
        f.write_bytes(tree[:size])

        def prop(node, key, kind='s'):
            return subprocess.check_output(['fdtget', '-t', kind, str(f), node, key],
                                           text=True, timeout=5).strip()

        node = '/soc@03000000/nand0@04011000'
        require(prop('/', 'compatible') == 'arm,sun50iw6p1' and
                prop(node, 'compatible') == 'allwinner,sun50iw6-nand', 'Unexpected platform')
        print('NAND node:', prop(node, 'status'), 'reg:', prop(node, 'reg', 'x'))
        print('Static boot arguments:', prop('/chosen', 'bootargs'))
        keys = ['clk', 'type', 'zq', 'odt_en', 'para1', 'para2']
        keys.extend(f'mr{i}' for i in range(7))
        keys.extend(f'tpr{i}' for i in range(14))
        for i, key in enumerate(keys):
            early = struct.unpack_from('<I', boot0, 56+4*i)[0]
            late = int(prop('/dram', 'dram_'+key, 'x'), 16)
            print(f'dram_{key} Boot0={early:#x} DT={late:#x}', 'DIFFER' if early != late else '')
    print('No DRAM settings selected. Do not execute the stock boot chain.')


def records(data):
    """Yield only sector-aligned, CRC-valid legacy sunxi MBR candidates."""
    offset = data.find(b'softw411')
    while offset >= 0:
        start = offset-8
        if start >= 0 and start % 512 == 0 and start + MBR_SIZE <= len(data):
            record = data[start:start+MBR_SIZE]
            crc, version, _, copies, index, count = struct.unpack_from('<II8sIII', record)
            if (crc == zlib.crc32(record[4:]) and 0 < count <= 120
                    and copies == 4 and index < copies):
                entries = []
                for i in range(count):
                    hi, lo, sh, sl, _, label = struct.unpack_from('<4I16s16s', record, 32+i*128)
                    entries.append((label.split(b'\0')[0], (hi << 32)+lo, (sh << 32)+sl))
                yield start, version, index, entries, record[24:]
        offset = data.find(b'softw411', offset+1)


def reserved(data):
    require(len(data) in (65536, 16*MiB), 'Wrong reserved region size')
    found = list(records(data))
    require(len(found) == 4 and {r[2] for r in found} == set(range(4)),
            'Missing, corrupt or duplicate MBR candidates')
    end = 0
    for start, version, index, entries, body in found:
        require(start == end == index*MBR_SIZE and version == found[0][1] and body == found[0][4],
                'Overlapping or inconsistent copies')
        end = start+MBR_SIZE
        print('Candidate', index, 'at', start, 'version', hex(version))
    entries = found[0][3]
    require(entries in (EXPECTED, EXPECTED[1:]), 'Partition entries differ from saved logical map')
    print('Four matching candidate tables. Remaining reserved bytes still need review.')


EXPECTED = [(b'mbr', 0, 32768), (b'boot', 32768, 32768),
            (b'rootfs', 65536, 880640), (b'UDISK', 946176, 0)]


def audit(boot, logical):
    for name, size in zip(HASHES, (49152, 1261568, 32768, 16*MiB, 427*MiB)):
        path = (logical if name.startswith('nand') else boot)/name
        regular(path, size)
        digest = hashlib.sha256()
        candidates = 0
        with path.open('rb') as src:
            tail = b''
            while chunk := src.read(MiB):
                digest.update(chunk)
                window = tail+chunk
                candidates += sum(1 for _ in records(window))
                tail = window[-(MBR_SIZE-512):]
        require(digest.hexdigest() == HASHES[name], 'Unexpected capture '+name)
        print(name, 'SHA-256 OK, legacy MBR candidates:', candidates)
    require(analyse.analyse(boot, logical/'nanda.img.000000') == 0, 'Incomplete capture')
    info = (boot/'NandInfo.bin').read_bytes()
    require(analyse.verify_layout(boot, info), 'Missing layout slices')
    entries = [struct.unpack_from('<16sII', info, 0x208+36*i) for i in range(4)]
    require([(name.rstrip(b'\0'), addr, size) for name, addr, size in entries] == EXPECTED,
            'Unexpected vendor map')
    driver(logical/'nanda.img.000000')
    board((boot/'Boot0.bin').read_bytes(), (boot/'Boot1.bin').read_bytes())
    print('Reserved 16 MiB unavailable. No restore clearance.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='mode', required=True)
    sub.add_parser('fel')
    scan = sub.add_parser('audit')
    scan.add_argument('boot', type=Path)
    scan.add_argument('logical', type=Path)
    sub.add_parser('reserved').add_argument('image', type=Path)
    args = parser.parse_args()
    try:
        if args.mode == 'fel':
            fel()
        elif args.mode == 'audit':
            audit(args.boot, args.logical)
        else:
            require(args.image.stat().st_size in (65536, 16*MiB), 'Wrong reserved region size')
            regular(args.image, args.image.stat().st_size)
            reserved(args.image.read_bytes())
    except (ValueError, OSError, KeyError, struct.error, subprocess.SubprocessError) as exc:
        sys.exit('STOP: '+str(exc))
