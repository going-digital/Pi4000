"""Pinned AmigaDOS workloads. Only extracted guest programs enter the test disk."""
import hashlib
from pathlib import Path
import subprocess
import struct
import tempfile
import zipfile
import zlib

CORPUS = {
    'kublai': ('demo/aga/FocusDesign-Kublai.zip', 'FD_kublai/fd_kublai.exe',
               '4d2861ebb638b8bb27b81d43a01f5dbbe3be79cca464ae70b53e0ad1882eb5ab'),
    'mycpu': ('util/misc/MyCpu060.lha', 'MyCpu060',
              '6016e78a83dca45d0ad14f245e3d71e676ea1ed66c37e1852ce95eeec7131a8e'),
    'lha': ('util/arc/lha.run', 'lha_68040',
            '76bae515264fcc3e1c69058ff03a4bcb096152a732cf19fdb03cceee18932497'),
    'sox': ('mus/edit/AmiSOX33.lha', 'AmiSOX3.3/bin/sox020881',
            '8416f2bd5c41562ebe8246598ded0cda1e0118d65704cd895ea81ec6e5acf524'),
    'unrar': ('util/arc/UnRAR250-060.lha', 'UnRAR/UnRAR.060',
              '5dee1a234a700c550462b910691281eb3e87944c7af6161e6707e9480b6d2e76'),
    'pov': ('gfx/3d/POVAm060.lha', 'POVRay3/POVRay',
            'f069069d7c44b283547206ee57625da604b43e748e9aeedc46e4f8bb10e527e2'),
}
IXEMUL = ('util/libs/ixemul48.2-060.lha', 'Sys/libs/ixemul060-fpu.library',
          'e185733436a152a7e8ed1a9ed41c4a19cfa850c74c0c111a654b71ac2cc22dd4')
TEXT = 'Chip RAM and Fast RAM. ' * 32
AUDIO = bytes(range(256)) + bytes(range(96))
RENDER = 'a9cd2200309f73c4417c1672a596343bd107366925ad016bbbd605e343ee65f2'
KUBLAI = {
    1200: 'edb98fba64e01e353b7e0369054ccd9e57ecbab298abaf721b011bf15e745a3c',
    2200: '5cf21653f795ea6da56c67a88fd17c092b74743363b023605e4b39f1f2b243db',
    3500: 'baab0270b4e1b496252d64fff9da6c45eac8d5ad03ee16c40bb74818714b55ed',
}
SCENE = """camera { location <0,0,-4> look_at <0,0,0> }
background { color rgb <0.1,0.2,0.4> }
light_source { <-3,4,-5> color rgb <1,1,1> }
sphere { <0,0,0>, 1.15 pigment { color rgb <1,0.3,0.1> } finish { diffuse 0.8 } }
"""


def stored_rar(data):
    """RAR 2 store-only member, generated independently of UnRAR."""
    def header(kind, flags, fields):
        raw = struct.pack('<BHH', kind, flags, len(fields)+7) + fields
        return struct.pack('<H', zlib.crc32(raw) & 65535) + raw

    file = struct.pack('<IIBIIBBHI', len(data), len(data), 0, zlib.crc32(data),
                       0x50210000, 20, 0x30, 6, 32) + b'sample'
    return b'Rar!\x1a\x07\x00' + header(0x73, 0, bytes(6)) + header(0x74, 0x8000, file) + data


def extract(folder, entry, fetch=False):
    path, member, digest = entry
    archive = folder/path.split('/')[-1]
    if fetch and not archive.exists():
        folder.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=folder) as tmp:
            part = Path(tmp)/'download'
            subprocess.run(['curl', '-q', '--proto', '=https', '-fsSL', '--max-time', '180',
                            '--max-filesize', '4194304', '--retry', '2', '-o', part,
                            'https://aminet.net/'+path], check=True)
            if hashlib.sha256(part.read_bytes()).hexdigest() != digest:
                raise ValueError('unexpected download '+path)
            part.replace(archive)
    if hashlib.sha256(archive.read_bytes()).hexdigest() != digest:
        raise ValueError('unexpected archive '+path)
    if archive.suffix == '.zip':
        with zipfile.ZipFile(archive) as src:
            return src.read(member)
    return subprocess.check_output(['lha', 'pq', archive, member])


def stage(args, root, lines, check):
    target = root.parent/'Renderer' if args.case == 'pov' else root/'App'
    target.write_bytes(extract(args.corpus, CORPUS[args.case], args.fetch))
    if args.case == 'kublai':
        check('SYS:App >RAM:log', 'apprc')
        lines.append('RAM:Report log')
    elif args.case == 'mycpu':
        check('SYS:App >RAM:identity EXTENDED', 'apprc')
        lines.append('RAM:Report identity')
    elif args.case == 'sox':
        (root/'sound').write_bytes(AUDIO)
        check('SYS:App >RAM:audio -t raw -r 8000 -b -s SYS:sound -t raw -b -s RAM:reverse reverse', 'apprc')
        lines += ['RAM:Report audio', 'C:Hex reverse']
    elif args.case == 'unrar':
        (root/'Libs/ixemul.library').write_bytes(extract(args.corpus, IXEMUL, args.fetch))
        (root/'test.rar').write_bytes(stored_rar(TEXT.encode()))
        lines.append('CD RAM:')
        check('SYS:App >RAM:extract e SYS:test.rar', 'apprc')
        lines += ['RAM:Report extract', 'C:Hex sample']
    elif args.case == 'lha':
        (root/'sample').write_text(TEXT)
        lines.append('CD RAM:')
        check('SYS:App >RAM:pack a RAM:corpus.lha SYS:sample', 'packrc')
        check('SYS:App >RAM:test t RAM:corpus.lha', 'testrc')
        check('SYS:App >RAM:extract e RAM:corpus.lha', 'extractrc')
        lines += ['RAM:Report pack', 'RAM:Report test', 'RAM:Report extract', 'C:Hex sample']
    else:
        (root/'scene.pov').write_text(SCENE)
        lines[0] = lines[0].replace('C:SetPatch', 'C:Probe\nEcho >RAM:fetch $RC\nRAM:Report fetch\nC:SetPatch')
        lines += ['CD RAM:', 'Assign POV3: SYS:']
        check('RAM:Renderer >RAM:render +ISYS:scene.pov +ORAM:image +W20 +H16 +FT -D -V -A', 'apprc')
        lines += ['C:Hex image.tga', 'C:Probe Quit']


def verify(case, files, screen, frames):
    if case == 'kublai':
        errors = ['unexpected exit'] if 'apprc' in files else []
        if frames not in KUBLAI or screen != KUBLAI[frames]:
            errors.append('Kublai frame '+str(frames)+' '+screen)
        return errors
    keys = ('packrc', 'testrc', 'extractrc') if case == 'lha' else ('apprc',)
    errors = [k for k in keys if files.get(k) != '0']
    if case == 'mycpu':
        for token in ('MyCpu060 V1.7', '68060MC', 'PCR = $04300001', 'TC = $00008000'):
            if token not in files.get('identity', ''):
                errors.append(token)
    elif case in ('lha', 'unrar'):
        if files.get('sample') != TEXT.encode().hex():
            errors.append('extracted data')
    elif case == 'sox':
        if files.get('reverse') != AUDIO[::-1].hex():
            errors.append('reversed audio')
    elif case == 'pov':
        if files.get('fetch') != '0':
            errors.append('fetch')
        try:
            image = bytes.fromhex(files.get('image-tga', ''))
        except ValueError:
            image = b''
        if hashlib.sha256(image).hexdigest() != RENDER:
            errors.append('render')
    return errors
