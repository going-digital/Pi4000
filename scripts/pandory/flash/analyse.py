#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Read a FlashBackup 2 survey, optionally matching NAND IDs to the owner's kernel."""
from pathlib import Path
from hashlib import sha256
import gzip
import re
import struct
import sys

def table(image):
    if image.stat().st_size != 16777216:
        raise ValueError('Unexpected nanda size')
    data = image.read_bytes()
    if sha256(data).hexdigest() != '18d5705cc46bdd8f8b603bcbc01e269e883a7304bbe90ce6c7966ccd1f07daac':
        raise ValueError('Different kernel image, NAND table layout unknown')
    archive = gzip.decompress(data[9537536:9537536 + 2768273])
    off = 0
    while archive[off:off+6] == b'070701':
        size = int(archive[off+54:off+62], 16)
        end = off + 110 + int(archive[off+94:off+102], 16)
        name = archive[off+110:end-1]
        off = (end+3) & ~3
        if name == b'lib/modules/3.10.65/nand.ko':
            module = archive[off:off+size]
            if sha256(module).hexdigest() != 'f58651b153d8c24cea6202568107f50732e07b60eae3eb238cef5d0188feffe0':
                raise ValueError('Unexpected NAND module')
            # ELF .data + nand_tbl, 190 records including sentinel entries.
            return [struct.unpack_from('<8s4I', module, 0x535a8+0x1828+84*i) for i in range(190)]
        off = (off+size+3) & ~3
    raise ValueError('No NAND module')

def geometry(text, records):
    def value(field):
        hits = {int(v,0) for v in re.findall(r'nand_info->'+field+r'\s*:\s*(0x[0-9a-fA-F]+|[0-9]+)', text)}
        return hits.pop() if len(hits)==1 else None
    sectors, pages, blocks, chips = map(value, ('SectorNumsPerPage','PageNumsPerBlk','BlkPerChip','ChipNum'))
    if all((sectors,pages,blocks,chips)):
        print('Driver-reported geometry:', sectors*512, 'bytes/page,', pages, 'pages/block,',
              blocks, 'blocks/chip,', chips, 'chips,', sectors*512*pages*blocks*chips, 'bytes')
    else:
        print('No unambiguous complete geometry in kernel log.')
    ids = set(re.findall(r'channel\s+(\d+)\s+chip\s+(\d+):\s*((?:[a-f0-9]{2}[ \t]+){7}[a-f0-9]{2})',text,re.I))
    if not ids:
        print('No live channel/chip ID line. Physical chip identity remains unconfirmed.')
    for channel,chip,code in sorted(ids):
        print('Channel',channel,'chip',chip,'ID',code)
        value_bytes = bytes.fromhex(code)
        for mask,dies,sec,ppb,bpd in records:
            if mask[0] in (0,255) or not all(a==255 or a==b for a,b in zip(mask,value_bytes)):
                continue
            print('  Candidate', mask.hex(), 'bytes/page', sec*512, 'pages/block',ppb,
                  'blocks/die',bpd,'dies',dies,'nominal bytes/chip',dies*sec*512*ppb*bpd)
    for line in text.splitlines():
        if re.search(r'mbr_block_addr|uboot_(start|next)_block|logic_start_block|nand_disk\[|/start=|/offset=|/size=|^DT ',line):
            print(line)

def validate(data, stage):
    if not 512 <= len(data) <= (8388608 if stage else 32768) or len(data)%4:
        raise ValueError('Bad image size')
    def word(i):
        return struct.unpack_from('<I',data,i)[0]
    if data[4:12]==(b'eGON.BT1' if stage else b'eGON.BT0'):
        checksum, size = 12, 20 if stage else 16
    elif stage and word(16)==0x89119800:
        checksum, size = 20,36
    elif not stage and data[:8]==b'TOC0.GLH' and word(8)==0x89119800:
        checksum, size = 12,28
    else:
        raise ValueError('Unknown boot format')
    total = sum(x[0] for x in struct.iter_unpack('<I',data)) - word(checksum) + 0x5f0a6c39
    if word(size)!=len(data) or total%2**32 != word(checksum):
        raise ValueError('Boot length or additive checksum mismatch')

def analyse(folder, image=None):
    text = (folder/'Inventory.txt').read_text(errors='replace')
    geometry(text, table(image) if image else [])
    sums = folder/'Boot.sha256'
    found = set()
    if sums.exists():
        for line in sums.read_text().splitlines():
            digest,name = line.split('  ')
            if name not in ('Boot0.bin','Boot1.bin') or name in found:
                raise ValueError('Unexpected boot entry')
            path = folder/name
            if path.is_symlink() or path.stat().st_size>8388608:
                raise ValueError('Invalid image file')
            data = path.read_bytes()
            if sha256(data).hexdigest()!=digest:
                raise ValueError(name+' hash mismatch')
            validate(data,int(name[4]))
            found.add(name)
            print(name, len(data), 'bytes, SHA-256 and header checksum OK')
    if found!={p.name for p in folder.glob('Boot*.bin')}:
        raise ValueError('Unlisted boot file')
    if len(found)!=2 or 'Survey saved. 2 boot images accepted.' not in text:
        print('Incomplete boot coverage. Check Inventory.txt.')
        return 3
    print('Two logical boot payloads. Physical partition map and recovery path remain unverified.')
    return 0

if __name__=='__main__':
    if len(sys.argv) not in (2,3):
        sys.exit('Usage: python3 analyse.py run.XXXXXX [original-run/nanda.img.000000]')
    try:
        sys.exit(analyse(*map(Path,sys.argv[1:])))
    except (OSError, ValueError) as exc:
        sys.exit('FAILED: '+str(exc))
