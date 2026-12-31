#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Configure a read-only CM5 lab boot from a trusted local terminal."""
import argparse
import getpass
import hashlib
import os
from pathlib import Path
import secrets
import socket
import sys
import termios
import tty


def record(command, ssid=b'', pmk=b'', key=b''):
    if command==2:
        if not 1 <= len(ssid) <= 32 or b'\0' in ssid or len(pmk)!=32 or len(key)!=32 or not any(key):
            raise ValueError('Expected an SSID, WPA2 PMK and device key')
    elif command not in (1,3) or ssid or pmk or key:
        raise ValueError('Invalid diagnostic command')
    body = b'P4W1' + bytes([command, len(ssid), 0, 0]) + ssid.ljust(32,b'\0') + pmk.ljust(32,b'\0') + key.ljust(32,b'\0')
    return body + hashlib.sha256(body).digest()[:16]


def send(path, data):
    if path.is_socket():
        with socket.socket(socket.AF_UNIX,socket.SOCK_DGRAM) as s:
            s.sendto(data,str(path))
        return
    if not path.is_char_device():
        raise ValueError('Expected USB serial device or private Unix relay')
    fd = os.open(path,os.O_RDWR | os.O_NOCTTY)
    try:
        previous = termios.tcgetattr(fd)
        tty.setraw(fd,termios.TCSANOW)
        try:
            if os.write(fd,data)!=len(data):
                raise OSError('Short USB write')
            termios.tcdrain(fd)
        finally:
            termios.tcsetattr(fd,termios.TCSANOW,previous)
    finally:
        os.close(fd)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('port',type=Path)
    p.add_argument('action',choices=['scan','join','off'])
    p.add_argument('--key',type=Path,help='New private key file for this run')
    args=p.parse_args()
    if args.action=='join':
        if not sys.stdin.isatty() or not args.key:
            p.error('Join requires an interactive terminal and --key')
        ssid=input('Wi-Fi network name (SSID): ').encode()
        if not 1<=len(ssid)<=32:
            p.error('Expected 1 to 32 SSID bytes')
        password=getpass.getpass('WPA2 password (hidden): ').encode()
        if not 8<=len(password)<=63:
            p.error('Expected 8 to 63 password bytes')
        pmk=hashlib.pbkdf2_hmac('sha1',password,ssid,4096,32)
        del password
        key=secrets.token_bytes(32)
        with os.fdopen(os.open(args.key,os.O_WRONLY|os.O_CREAT|os.O_EXCL,0o600),'wb') as f:
            f.write(key)
        data=record(2,ssid,pmk,key)
    else:
        data=record(1 if args.action=='scan' else 3)
    send(args.port,data)
    print('Request sent. Check the CM5 serial log for the result.')


if __name__=='__main__':
    main()
