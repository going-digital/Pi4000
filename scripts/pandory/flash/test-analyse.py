#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
import analyse,hashlib,struct,contextlib,io,tempfile
from pathlib import Path

def reject(folder):
    try:
        analyse.analyse(folder)
    except ValueError:
        return
    raise AssertionError('bad file accepted')

with tempfile.TemporaryDirectory() as tmp:
    d=Path(tmp)
    log='''kernel [ND]nand_info->SectorNumsPerPage :0x4
kernel [ND]nand_info->PageNumsPerBlk :64
kernel [ND]nand_info->BlkPerChip :4096
kernel [ND]nand_info->ChipNum :1
kernel channel 0 chip 0: ec dc 10 95 44 ff ff ff
Survey saved. 2 boot images accepted.
'''
    out=io.StringIO()
    with contextlib.redirect_stdout(out):
        analyse.geometry(log,[(bytes.fromhex('ecdc1095ffffffff'),1,4,64,4096)])
    assert out.getvalue().count('536870912')==2
    (d/'Inventory.txt').write_text(log)
    assert analyse.analyse(d)==3
    sums=[]
    for stage,size in enumerate((32768,65536)):
        data=bytearray(size)
        if stage:
            struct.pack_into('<I',data,16,0x89119800)
            offset=20
            struct.pack_into('<I',data,36,size)
        else:
            data[4:12]=b'eGON.BT0'
            offset=12
            struct.pack_into('<I',data,16,size)
        sig=sum(v[0] for v in struct.iter_unpack('<I',data))+0x5f0a6c39
        struct.pack_into('<I',data,offset,sig%2**32)
        f=d/f'Boot{stage}.bin'
        f.write_bytes(data)
        sums.append(hashlib.sha256(data).hexdigest()+'  '+f.name+'\n')
    (d/'Boot.sha256').write_text(''.join(sums))
    assert analyse.analyse(d)==0
    info=bytearray(32768)
    def save_record():
        (d/'NandInfo.bin').write_bytes(info)
        (d/'Nand.sha256').write_text(hashlib.sha256(info).hexdigest()+'  NandInfo.bin\n')
    def checksum():
        struct.pack_into('<I',info,8,0xae15bc34)
        struct.pack_into('<I',info,8,sum(struct.unpack('<8192I',info))%2**32)
    struct.pack_into('<7I',info,0,0xaa55a5a5,32768,0,0,2,12,16)
    struct.pack_into('<I',info,0x204,2)
    for i,name in enumerate((b'boot',b'rootfs')):
        struct.pack_into('<16s5I',info,0x208+36*i,name,i*32768,32768,0,0,0)
    checksum()
    save_record()
    with contextlib.redirect_stdout(out):
        assert analyse.physical(d,[])
    assert "'rootfs': addr=32768" in out.getvalue()
    info[100]^=1
    (d/'NandInfo.bin').write_bytes(info)
    reject(d)
    save_record()
    reject(d)
    struct.pack_into('<I',info,0x204,97)
    checksum()
    save_record()
    assert not analyse.physical(d,[])
    (d/'NandInfo.bin').unlink()
    (d/'Nand.sha256').unlink()
    data[-1]^=1
    f.write_bytes(data)
    reject(d)
    sums[-1]=hashlib.sha256(data).hexdigest()+'  '+f.name+'\n'
    (d/'Boot.sha256').write_text(''.join(sums))
    reject(d)
print('Survey and boot verifier PASS')
