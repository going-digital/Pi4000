import os, sys, smbclient
H=r"\\10.77.0.2\amiga\adf"
smbclient.register_session("10.77.0.2", username="user", password="amiga")
if sys.argv[1]=="w":
    with smbclient.open_file(H+r"\junk2.bin", mode="wb", buffering=0) as f:
        for i in range(0, 4<<20, 65536): f.write(b"\xbb"*65536)
    smbclient.remove(H+r"\junk2.bin")
    f=smbclient.open_file(H+r"\drop.bin", mode="wb", buffering=0)
    f.truncate(3<<20); f.write(b"\x11"*200000)
    os._exit(0)          # the connection goes without a close
else:
    with smbclient.open_file(H+r"\drop.bin", mode="rb", buffering=0) as f:
        d=b""
        while True:
            b=f.read(65536)
            if not b: break
            d+=b
    print("drop.bin", len(d), "OK" if d==b"\x11"*65536+bytes((3<<20)-65536) else "WRONG")
