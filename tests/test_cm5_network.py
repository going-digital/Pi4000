"""Offline CM5 network test. Requires mtools, cc and Python smbprotocol."""
import os
from pathlib import Path
import socket
import struct
import subprocess
import tempfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]


def run(*args):
    subprocess.run(args, cwd=ROOT, check=True)


def test_network():
    import smbclient

    with tempfile.TemporaryDirectory() as d:
        server = Path(d) / "server"
        image = Path(d) / "disk.img"
        run("cc", "-O2", "-DBM_SMB_HOST_TEST", "-DBM_FAT_HOST_TEST", "-DCM5_WIFI",
            "-DCM5_SMB", "-Imachine/arm", "tests/cm5_network.c",
            *["machine/arm/bm_" + f + ".c" for f in ("crypto", "fat", "smb")], "-o", server)
        with image.open("wb") as f:
            f.seek(450)
            f.write(struct.pack("<B3xII", 12, 2048, 131072))
            f.seek(510)
            f.write(b"\x55\xaa")
            f.truncate((2048 + 131072) * 512)
        volume = str(image) + "@@1048576"
        run("mformat", "-i", volume, "-F", "-T", "131072", "::")
        for folder in ("amiga", "amiga/dat", "amiga/hdd", "amiga/hdd/Work"):
            run("mmd", "-i", volume, "::/" + folder)
        run(server, image, "profiles")
        run("mcopy", "-i", volume, "::/amiga/dat/cm5wifi.bin", Path(d) / "profile")
        assert b"password" not in (Path(d) / "profile").read_bytes()
        print("WPA2 key, profile remount, session, retry, forget and sharing policy passed")
        payload = os.urandom(131597)
        share = r"\\thea1200plus\amiga"
        path = share + r"\xfer\Transfer file.bin"
        for phase in ("write", "read"):
            client, child = socket.socketpair()
            client.settimeout(10)
            with subprocess.Popen([server, image, "serve"], stdin=child, stdout=child) as proc:
                child.close()
                with patch("socket.create_connection", return_value=client):
                    try:
                        session = smbclient.register_session("thea1200plus", username="amiga",
                            password="local test secret", auth_protocol="ntlm", require_signing=True)
                        assert session.signing_required
                        assert smbclient.listdir(share) == ["xfer"]
                        if phase == "write":
                            with smbclient.open_file(path, mode="wb") as f:
                                f.write(payload)
                            with smbclient.open_file(path, mode="r+b") as f:
                                f.seek(65535)
                                f.write(b"patch")
                            payload = payload[:65535] + b"patch" + payload[65540:]
                            smbclient.rename(path, path + ".new")
                        else:
                            with smbclient.open_file(path + ".new", mode="rb") as f:
                                assert f.read() == payload
                            smbclient.remove(path + ".new")
                    finally:
                        smbclient.reset_connection_cache()
                        client.close()
                assert proc.wait(timeout=10) == 0
            if phase == "write":
                run("mcopy", "-i", volume, "::/amiga/hdd/xfer/Transfer file.bin.new", Path(d) / "copy")
                assert (Path(d) / "copy").read_bytes() == payload
        assert b"Transfer file" not in subprocess.check_output(["mdir", "-i", volume, "::/amiga/hdd/xfer"])
        print("Signed SMB2 write, patch, rename, mtools comparison, remount, read and delete passed")


if __name__ == "__main__":
    test_network()
