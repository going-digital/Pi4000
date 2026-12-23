#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Fetch verified Amiga utilities and stage private copies in a CM5 trial."""
import argparse
from pathlib import Path
import subprocess

from suite import archive

APPS = ('sysspeed', 'xsysinfo', 'stonebench')
PACKAGES = {
    'sysspeed': dict(url='https://aminet.net/util/moni/sspeed26.lha',
                     sha256='d264c9902ef1616e259e989fd21a9e9b51cf42450061bfc32e37289e637c9d5b'),
    'mui': dict(url='https://aminet.net/util/libs/mui38usr.lha',
                sha256='f3acb2fe98f74c025daf10ae7df92d08abe787332124963771e2c21a869cca5b'),
    'xsysinfo': dict(url='https://github.com/reinauer/xSysInfo/releases/download/v0.12.0/xsysinfo-0.12.0.lha',
                     sha256='3997e688cd07150aa6ccf4d279e2d30c36ae3f3673ad94663672225bab4bbfe0'),
    'stonebench': dict(url='https://aminet.net/util/moni/StoneBench.lha',
                       sha256='bd0cd6928f6e9616037256c705e0b05774c47812108defa51a8a2ffdb9cbd980'),
}


def stage(files, cache, selected):
    def member(key, path):
        if key not in archives:
            archives[key] = archive(cache, key, releases=PACKAGES)
        data = subprocess.check_output(['lha', 'pq', archives[key], path])
        if not data:
            raise ValueError('Missing ' + path)
        return data

    archives = {}
    if 'stonebench' in selected:
        files['P4Lab/StoneBench'] = member('stonebench', 'StoneBench/StoneBench.exe')
    if 'xsysinfo' in selected:
        files['P4Lab/xSysInfo'] = member('xsysinfo', 'xSysInfo-0.12.0/xSysInfo')
        files['Libs/identify.library'] = member('xsysinfo', 'xSysInfo-0.12.0/Libs/identify.library')
    if 'sysspeed' not in selected:
        return
    files['P4Lab/SysSpeed'] = member('sysspeed', 'sysspeed/SysSpeed')
    # Recreate MUI's layout in RAM: from individually selected English runtime files.
    # Keep all staging names short for the FAT overlay.
    setup = ['FailAt 10', 'Stack 100000', 'CD SYS:P4Lab']
    for directory in ('MUI', 'MUI/Libs', 'MUI/Libs/mui', 'Fonts', 'Fonts/xen', 'MUI/Libs/Compressors'):
        setup.append('C:MakeDir RAM:' + directory)
    copies = []
    for name in MUI_RUNTIME:
        copies.append(('mui', 'MUI/Libs/' + name, 'MUI/Libs/' + name))
    for name in ('XEN.font', 'xen/8', 'xen/9', 'xen/11', 'xen/13'):
        copies.append(('sysspeed', 'sysspeed/fonts/' + name, 'Fonts/' + name))
    for name in ('boards.library', 'powerpacker.library', 'xpkmaster.library', 'compressors/xpkSHRI.library'):
        copies.append(('sysspeed', 'sysspeed/libs/' + name, 'MUI/Libs/' + name))
    for i, (key, src, dest) in enumerate(copies):
        files[f'P4Lab/U{i:03}'] = member(key, src)
        setup.append(f'C:Copy U{i:03} TO RAM:{dest} QUIET')
    setup += ['C:Assign MUI: RAM:MUI', 'C:Assign ADD LIBS: MUI:Libs',
              'C:Assign ADD FONTS: RAM:Fonts', 'SYS:P4Lab/SysSpeed']
    files['P4Lab/RunSpeed'] = ('\n'.join(setup) + '\n').encode('ascii')


MUI_RUNTIME = """
mui/Aboutmui.mui
mui/Boopsi.mui
mui/Busy.mcc
mui/Coloradjust.mui
mui/Colorfield.mui
mui/Crawling.mcc
mui/Dirlist.mui
mui/Dtpic.mui
mui/Floattext.mui
mui/Frameadjust.mui
mui/Framedisplay.mui
mui/Gauge.mui
mui/Imageadjust.mui
mui/Imagedisplay.mui
mui/Knob.mui
mui/Levelmeter.mui
mui/Listtree.mcc
mui/ListtreeName.mcc
mui/MagicWB.mcc
mui/Numericbutton.mui
mui/Palette.mui
mui/Penadjust.mui
mui/Pendisplay.mui
mui/Popasl.mui
mui/Popframe.mui
mui/Popimage.mui
mui/Poppen.mui
mui/Popscreen.mui
mui/Scale.mui
mui/Scrollgroup.mui
mui/Settings.mui
mui/Settingsgroup.mui
mui/Virtgroup.mui
mui/Volumelist.mui
muiconfig.library
muigfx.library
muihelp.library
muilocale.library
muilowlevel.library
muimaster.library
muipop.library
muipropg.class
muirexx.library
muiscreen.library
muispecial.library
muiwinborder.class
muiwinscroller.class
""".split()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cache', type=Path, required=True)
    parser.add_argument('--fetch', action='store_true')
    args = parser.parse_args()
    for key in PACKAGES:
        print(archive(args.cache, key, args.fetch, releases=PACKAGES))
    files = {}
    stage(files, args.cache, APPS)
    print(len(files), 'private files,', sum(map(len, files.values())), 'bytes')
