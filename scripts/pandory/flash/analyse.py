#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Read a FlashBackup survey, optionally matching NAND IDs to the owner's kernel."""
from pathlib import Path
from hashlib import sha256
import gzip
import re
import struct
import sys

def stock_module(image):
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
            return module
        off = (off+size+3) & ~3
    raise ValueError('No NAND module')

def table(image):
    module = stock_module(image)
    # ELF .data + nand_tbl, 190 records including sentinel entries.
    return [struct.unpack_from('<8s4I', module, 0x535a8+0x1828+84*i) for i in range(190)]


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

LAYOUT = {'VendorMap.bin': (0x200, 0xd88), 'Partition.bin': (0x1200, 0x950),
          'FactoryBad.bin': (0x1e00, 0x800)}
BOOT0_HEADER = '0fe433f46bce7907b81ab7017000790b2881f2d4af0546120056846aaf6923e3'

def verify_layout(folder, data):
    manifest=folder/'Layout.sha256'
    names=set(LAYOUT)
    if not manifest.exists():
        if any((folder/n).exists() for n in names):
            raise ValueError('Missing layout manifest')
        return False
    if manifest.is_symlink() or manifest.stat().st_size>512:
        raise ValueError('Invalid layout manifest')
    for line in manifest.read_text().splitlines():
        digest,name=line.split('  ')
        if name not in names:
            raise ValueError('Unexpected or repeated layout entry')
        names.remove(name)
        start,size=LAYOUT[name]
        path=folder/name
        if path.is_symlink() or path.stat().st_size!=size:
            raise ValueError('Bad size for '+name)
        contents=path.read_bytes()
        if contents!=data[start:start+size] or sha256(contents).hexdigest()!=digest:
            raise ValueError('Layout mismatch for '+name)
    if names:
        raise ValueError('Incomplete layout manifest')
    print('Three metadata extracts match SHA-256 and the original NAND record.')
    return True

def directory(data, entries, text):
    if len(entries)>24:
        raise ValueError('Too many records for the second directory')
    capacity=struct.unpack_from('<I',data,0x1440)[0]
    if not capacity:
        raise ValueError('Empty driver capacity')
    print('Driver capacity in sectors:',capacity)
    cursor=0
    for i,(name,addr,size,*_) in enumerate(entries):
        mirror,kind,label=struct.unpack_from('<II16s',data,0x1200+24*i)
        expected=size if size else (capacity-cursor)&0xffffffff
        if (addr!=cursor or label.split(b'\0',1)[0]!=name.encode() or mirror!=expected
                or kind==0xffffffff or (not size and i+1<len(entries))):
            raise ValueError('Inconsistent vendor directories at '+name)
        usable=min(size or capacity,max(0,capacity-cursor))
        print(f'{name}: start {addr}, requested {size}, effective {usable} sectors ({usable*512} bytes)')
        for dev in re.findall(r'(?:^|[:=])'+re.escape(name)+r'@(nand[a-z]+)\b',text,re.M):
            exposed=re.search(r'^/sys/class/block/'+dev+r'/size=(\d+)$',text,re.M)
            if exposed and int(exposed[1])!=usable:
                raise ValueError('Device size conflict for '+dev)
            if not exposed and usable:
                print('No independent size for',dev)
        cursor+=size
    print('Reserved MBR contents not captured. These are logical sectors only.')

def factory(data):
    bad=[]
    for block,chip in struct.iter_unpack('<HH',data[0x1e00:0x2600]):
        if chip==0xffff:
            break
        bad.append((chip,block))
    print('Saved factory bad blocks (chip, driver block):',bad)
    print('Later retirements and physical translation are not covered.')
    return bad

def placement(data,text,boot0=None):
    start,nxt,logical=struct.unpack_from('<III',data,16)
    first,chip,last,endchip=struct.unpack_from('<4H',data,0x144c)
    print(f'Driver partition extent: chip {chip} block {first} through chip {endchip} block {last}')
    if first!=logical or first>last or start>=nxt:
        raise ValueError('Unexpected boot/partition bounds')
    matches=re.findall(r'Boot0 candidate offset=504 sectors=(\d+) pages=(\d+) blocks=(\d+) '
                       r'id=([0-9a-f]{16}) start=(\d+) next=(\d+) logical=(\d+)',text)
    if len(matches)!=1:
        print('No unique Boot0 geometry. Skipping placement model.')
        return
    s,p,b,code,x,y,z=matches[0]
    sec,pages,blocks=int(s),int(p),int(b)
    if (int(x),int(y),int(z))!=(start,nxt,logical):
        raise ValueError('Boot0 and NAND info disagree on boot bounds')
    if boot0 is not None:
        if (struct.unpack_from('<III',boot0,504+36)!=(sec,pages,blocks)
                or boot0[564:572].hex()!=code
                or struct.unpack_from('<III',boot0,504+84)!=(start,nxt,logical)):
            raise ValueError('Boot0 binary and survey geometry mismatch')
    if ((sec,pages,blocks,code)!=(4,64,4096,'98dc9115761608ff') or chip or endchip
            or (last+1)*2!=blocks or struct.unpack_from('<I',data,0x1c08)[0]!=1):
        print('Unrecognised geometry. No paired-block model.')
        return
    if nxt>logical*2:
        raise ValueError('Boot1 overlaps proposed paired region')
    erase=sec*512*pages
    stride=(128+pages-1)//pages
    span=(1261568+len(data)+erase-1)//erase
    print('Model only, before bad-block skips. No secondary copy was independently read.')
    print('Boot0 reservation:',start,'blocks,',stride,'blocks/slot, up to',start//stride,'slots')
    print('Boot1 reservation:',start,'through',nxt-1,'at',span,'blocks/package, up to',(nxt-start)//span,'slots')
    print('Paired-block model starts at physical block',logical*2,'and ends at',2*last+1)
    print('Unassigned intervening blocks:',logical*2-nxt)
    print('Read log mentions:',sorted({int(n) for n in re.findall(r'read uboot many block (\d+)!',text)}))


def validate(data, stage):
    if not stage and len(data)>32768:
        if len(data)!=49152 or sha256(data[:64]).hexdigest()!=BOOT0_HEADER:
            raise ValueError('Unrecognised extended Boot0 header')
    if not 512 <= len(data) <= (8388608 if stage else 49152) or len(data)%4:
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

def physical(folder,records,text="",boot0=None):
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
    extracts=verify_layout(folder,data)
    if 'FlashBackup 4 layout' in text and not extracts:
        raise ValueError('Missing FlashBackup 4 layout extracts')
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
    if extracts or words[0x1440//4]:
        directory(data,entries,text)
        factory(data)
        placement(data,text,boot0)
    print('Vendor fields only. Do not interpret as raw chip offsets.')
    return True

def analyse(folder, image=None):
    text = (folder/'Inventory.txt').read_text(errors='replace')
    records=table(image) if image else []
    geometry(text,records)
    diagnostic(text,records)
    boot0=None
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
            if name=='Boot0.bin':
                boot0=data
                prefix=re.search(r'^Boot0 header64=([0-9a-f]+)$',text,re.M)
                if prefix and data[:64].hex()!=prefix[1]:
                    raise ValueError('Boot0 header differs from inventory')
            found.add(name)
            print(name, len(data), 'bytes, SHA-256 and header checksum OK')
    if found!={p.name for p in folder.glob('Boot*.bin')}:
        raise ValueError('Unlisted boot file')
    mapped=physical(folder,records,text,boot0)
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
