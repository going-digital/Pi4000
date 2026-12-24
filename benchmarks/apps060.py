"""Pinned AmigaDOS workloads. Only extracted guest programs enter the test disk."""
import hashlib
from pathlib import Path
import subprocess
import struct
import tempfile
import zipfile
import zlib

MEASURED = ('phxass', 'amigae', 'whdload', 'dopus')
CORPUS = {
    'dopus': ('util/dopus/DOpus416JRbin.lha', 'DOpus/DirectoryOpus',
              '4e4ee907e6b2f18b9d8be234888413b2da662e52a07dd51b15156329d5eb2c5a'),
    'phxass': ('dev/asm/PhxAss.lha', 'PhxAss/PhxAss',
               '3f234b7e75bdcb0b2cd765bcff62b12b3757d6ed8dd10f84885a59ca3e430fdc'),
    'amigae': ('dev/e/amigae33a.lha', 'E_v3.3a/Bin/ECDEMO',
               'd0b8bb93d7dfb3c45a0125ac99d396d6c8ac6b9e55e325799facfd89bb8faa7f'),
    'whdload': ('https://www.whdload.de/whdload/WHDLoad_usr.lha', 'WHDLoad/C/WHDLoad',
                '725b9255e6f55c57a57b2dd52dec221b223df5560d29153607088ffff6ae1bc1'),
    'bluecode': ('demo/aga/BlueCode.lha', 'DXP_BlueCode.exe',
                 '764416429eb8d5b7c21af5d06f6f8bf1a9edfd00135e494dbf6b9b7e8578393c'),
    'proton': ('demo/aga/RSN-Proton.lha', 'Proton.exe',
               '60bfc637e101bf9dfb455457ed3f5a6a107ff47084f717e6e2742cdd305e4ade'),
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
DEMOS = {
    'kublai': KUBLAI,
    'bluecode': {
        1200: '08c1aaf7da3a59af3d9c7f2a4b741b6a84f40163094182decc05099264cd9e3f',
        2200: '1eb487378240abd5c0f65ebe0dd97687d922b7dcab48d6ba5f4902800757f507',
    },
    'proton': {
        1200: '63743fa6492d1f3adcc5fa42d4afa7b0e478ec0be5b6e7f5dc4608ee25149dfc',
        2200: '0602d33a63873b36a077117f6ebb34bb856b483488530acf17759c6ec758070e',
    },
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
                            path if path.startswith('https://') else 'https://aminet.net/'+path], check=True)
            if hashlib.sha256(part.read_bytes()).hexdigest() != digest:
                raise ValueError('unexpected download '+path)
            part.replace(archive)
    if hashlib.sha256(archive.read_bytes()).hexdigest() != digest:
        raise ValueError('unexpected archive '+path)
    if archive.suffix == '.zip':
        with zipfile.ZipFile(archive) as src:
            return src.read(member)
    return subprocess.check_output(['lha', 'pq', archive, member])


def dopus_cleanup(data):
    """Balance two missing closes in the disposable dopus.library 22.18."""
    if hashlib.sha256(data).hexdigest() != '0c53b2587b5721171cad6a467cf20cc31c22533e9f9e33554792b0872e020d99':
        raise ValueError('unknown DOpus library')
    # Append code before HUNK_RELOC32. Expunge already closes the first
    # four bases. Read the addresses in the two relocated MOVE.L D0,abs
    # instructions in Init, so existing relocation offsets stay valid.
    image = bytearray(data)
    end, site = 0xcaac, 0xc538
    code = bytearray()
    for slot in (0xc4be, 0xc4ae):  # mathieeesingbas.library, utility.library
        code.extend(struct.pack('>Hh', 0x207a, slot-(end+len(code)+2)))  # MOVEA.L d16(PC),A0
        code.extend(bytes.fromhex('2250 4eae fe62'))  # MOVEA.L (A0),A1 / CloseLibrary
    code.extend(image[site:site+4])  # replay MOVEA.L 40(A5),A1
    code.extend(bytes.fromhex('4e75 4e71'))  # RTS, longword padding
    struct.pack_into('>Hh', image, site, 0x6100, end-(site+2))  # BSR.W
    for offset in (0x14, 0x24):  # allocation and code length, in longwords
        struct.pack_into('>I', image, offset, (end-0x28+len(code))//4)
    image[end:end] = code
    return image


def stage(args, root, lines, check):
    target = root.parent/'Renderer' if args.case == 'pov' else root/'App'
    target.write_bytes(extract(args.corpus, CORPUS[args.case], args.fetch))
    if args.case == 'dopus':
        # Keep the ARexx server alive on both sides of the measurement.
        lines += ['C:Assign DOpus: SYS:', 'C:Assign REXX: SYS:', 'C:RexxMast >NIL:',
                  'C:WaitForPort REXX', 'C:RX >NIL: "SAY 1+1"']
    if args.case in MEASURED:
        lines += ['C:Avail >NIL: FLUSH', 'C:Meter pre']
    if args.case == 'dopus':
        url, _, digest = CORPUS['dopus']
        (root/'Libs/dopus.library').write_bytes(
            dopus_cleanup(extract(args.corpus, (url, 'DOpus/libs/dopus.library', digest))))
        (root/'sample').write_text(TEXT)
        (root/'trial.rexx').write_text('''/* Exercise the file manager through its ARexx port. */
ADDRESS 'DOPUS.1'
'ScanDir SYS:'
IF RC ~= 0 THEN EXIT 10
'Copy sample RAM:'
IF RC ~= 0 THEN EXIT 11
'Quit FORCE'
EXIT RC
''')
        lines += ['Run >NIL: SYS:App', 'C:WaitForPort DOPUS.1']
        check('C:RX >RAM:script SYS:trial.rexx', 'apprc')
        lines += ['RAM:Report script', 'C:Hex sample']
    elif args.case == 'phxass':
        # Assemble a large block in the guest, then run both branches of
        # the generated self-test by varying the expected checksum.
        lines.append('CD RAM:')
        for i in (0, 1):
            text = (' section trial,code\n moveq #0,d0\n' + ' addq.l #1,d0\n'*1024
                    + f' cmp.l #{1024+i},d0\n bne.s bad\n moveq #0,d0\n rts\n'
                      'bad: moveq #5,d0\n rts\n')
            (root/f'trial{i}.s').write_text(text)
            check(f'SYS:App >RAM:log{i} SYS:trial{i}.s TO RAM:run{i} EXE', f'build{i}')
            lines.append(f'RAM:Report log{i}')
            check(f'RAM:run{i}', f'run{i}')
    elif args.case == 'amigae':
        (root/'trial.e').write_text("""PROC main()
  DEF i,total
  total:=0
  FOR i:=1 TO 4096
    total:=total+i
  ENDFOR
  WriteF('sum=\\d\\n',total)
ENDPROC 0
""")
        lines += ['CD RAM:', 'C:Join SYS:trial.e TO RAM:trial.e']
        check('SYS:App >RAM:compiler trial.e IGNORECACHE', 'apprc')
        lines.append('RAM:Report compiler')
        check('RAM:trial >RAM:output', 'runrc')
        lines.append('RAM:Report output')
    elif args.case == 'whdload':
        subprocess.run(['vasmm68k_mot', '-quiet', '-m68000', '-Fhunkexe',
                        '-o', root/'Trial.slave', Path(__file__).resolve().parents[1]/'tests/cm5_whd.s'],
                       check=True)
        lines += ['C:MakeDir RAM:trialdir', 'CD RAM:trialdir', 'C:Join SYS:Trial.slave TO Trial.slave']
        check('SYS:App >RAM:loader Trial.slave PRELOAD SPLASHDELAY=0', 'apprc')
        lines += ['C:Join whdresult TO RAM:whdresult', 'C:Hex whdresult']
    elif args.case in DEMOS:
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
    if args.case in MEASURED:
        lines += ['CD SYS:', 'C:Avail >NIL: FLUSH', 'C:Meter post']


def verify(case, files, screen, frames):
    if case == 'phxass':
        return [key for key, value in dict(build0='0', build1='0', run0='0', run1='5').items()
                if files.get(key) != value]
    if case in DEMOS:
        errors = ['unexpected exit'] if 'apprc' in files else []
        if screen != DEMOS[case].get(frames):
            errors.append(case+' frame '+str(frames)+' '+screen)
        return errors
    keys = ('packrc', 'testrc', 'extractrc') if case == 'lha' else ('apprc',)
    errors = [k for k in keys if files.get(k) != '0']
    if case == 'amigae':
        if files.get('runrc') != '0' or files.get('output') != 'sum=8390656':
            errors.append('compiled sum')
    elif case == 'whdload':
        if files.get('whdresult') != '007ff800':
            errors.append('slave checksum')
    elif case == 'mycpu':
        for token in ('MyCpu060 V1.7', '68060MC', 'PCR = $04300001', 'TC = $00008000'):
            if token not in files.get('identity', ''):
                errors.append(token)
    elif case in ('lha', 'unrar', 'dopus'):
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
