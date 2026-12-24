#!/usr/bin/env python3
"""Build the standalone TheA1200Info AmigaDOS command."""
import argparse
from pathlib import Path
import subprocess
import tempfile

SOURCE = Path(__file__).resolve().parents[1]/'tools/thea1200info/TheA1200Info.s'


def build(path):
    with tempfile.TemporaryDirectory() as tmp:
        binary = Path(tmp)/'TheA1200Info'
        subprocess.run(['vasmm68k_mot', '-quiet', '-m68060', '-Fhunkexe',
                        '-o', binary, SOURCE], check=True)
        with path.open('xb') as output:
            output.write(binary.read_bytes())


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('output', type=Path)
    build(cli.parse_args().output)
