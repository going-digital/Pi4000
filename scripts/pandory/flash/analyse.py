#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Read a FlashBackup survey, optionally matching NAND IDs to the owner's kernel."""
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

def diagnostic(text, records):
    for line in text.splitlines():
        if line.startswith(('Boot argument ', 'Boot0 ', 'Boot1 ', 'No valid NAND', 'NAND information', 'NAND info')):
            print(line)
        if line.startswith('Boot0 header64='):
            hdr=bytes.fromhex(line.split('=',1)[1])
            if len(hdr)!=64:
                raise ValueError('Malformed diagnostic header')
            print('Boot0 prefix', repr(hdr[:12]), 'eGON length field', struct.unpack_from('<I',hdr,16)[0],
                  'TOC length field',struct.unpack_from('<I',hdr,28)[0])
    for sec,ppb,bpd,code in re.findall(r'Boot0 candidate offset=\d+ sectors=(\d+) pages=(\d+) blocks=(\d+) id=([0-9a-f]{16})',text):
        identify(records,bytes.fromhex(code),int(sec),int(ppb),int(bpd))

def identify(records,code,sec,ppb,bpd):
    for mask,dies,s,p,b in records:
        if (s,p,b)==(sec,ppb,bpd) and mask[0] not in (0,255) and all(
                a==255 or a==x for a,x in zip(mask,code)):
            print('Candidate NAND table match',mask.hex(),'ID',code.hex(),
                  'page bytes',512*s,'erase bytes',512*s*p,
                  'nominal bytes/chip',dies*s*p*b*512)

def physical(folder,records):
    path=folder/'NandInfo.bin'
    manifest=folder/'Nand.sha256'
    if not path.exists() and not manifest.exists():
        print('No validated NAND information record.')
        return False
    if (path.is_symlink() or manifest.is_symlink() or path.stat().st_size!=32768
            or manifest.stat().st_size>128):
        raise ValueError('Invalid NAND record or manifest')
    data=path.read_bytes()
    if manifest.read_text().strip()!=sha256(data).hexdigest()+'  NandInfo.bin':
        raise ValueError('NAND record SHA-256 mismatch')
    words=struct.unpack('<8192I',data)
    if words[:2]!=(0xaa55a5a5,32768) or (sum(words)-words[2]+0xae15bc34)%2**32!=words[2]:
        raise ValueError('Invalid NAND record header or additive checksum')
    start,nxt,logical=words[4:7]
    print('NAND info SHA-256 and checksum OK. Driver blocks: Boot1 start',start,
          'next',nxt,'logical start',logical)
    # Look for a NAND storage structure only when the ID and all geometry
    # fields agree with a row from the owner's driver table.
    if records:
        for pos in range(0, len(data)-68+1,4):
            sec,ppb,bpd=struct.unpack_from('<III',data,pos+36)
            if sec in (2,4,8,16,32,64) and 16<=ppb<=2048 and 128<=bpd<=131072:
                identify(records,data[pos+60:pos+68],sec,ppb,bpd)
    count=words[0x204//4]
    if not 1<=count<=96:
        print('No populated v3 map with a valid count. Raw count',count)
        return False
    entries=[]
    for i in range(count):
        label,addr,size,kind,key,ro=struct.unpack_from('<16s5I',data,0x208+36*i)
        label=label.split(b'\0')[0]
        if not re.fullmatch(rb'[ -~]{1,16}',label):
            print('Unrecognised partition name at index',i)
            return False
        entries.append((label.decode(),addr,size,kind,key,ro))
    for label,addr,size,kind,key,ro in entries:
        print(f'Candidate partition {label!r}: addr={addr} len={size} type={kind:#x} keydata={key} ro={ro}')
    print('Vendor fields only. Do not interpret as raw chip offsets.')
    return True

def analyse(folder, image=None):
    text = (folder/'Inventory.txt').read_text(errors='replace')
    records=table(image) if image else []
    geometry(text,records)
    diagnostic(text,records)
    mapped=physical(folder,records)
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
    print('Both boot payloads checked. Physical placement and recovery remain unverified.')
    if 'Boot0 identical prefix' in text and not mapped:
        return 3
    return 0

if __name__=='__main__':
    if len(sys.argv) not in (2,3):
        sys.exit('Usage: python3 analyse.py run.XXXXXX [original-run/nanda.img.000000]')
    try:
        sys.exit(analyse(*map(Path,sys.argv[1:])))
    except (OSError, ValueError) as exc:
        sys.exit('FAILED: '+str(exc))
