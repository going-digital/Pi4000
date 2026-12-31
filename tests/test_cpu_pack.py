"""Exercise the offline packer with synthetic model-tagged fixtures."""
import pathlib
import subprocess
import sys
import tempfile

script = pathlib.Path(__file__).resolve().parents[1] / "scripts/cm5-cpu-pack.py"
with tempfile.TemporaryDirectory() as tmp:
    root = pathlib.Path(tmp)
    tags = ["040", "060", "hyb"]
    files = [root / tag for tag in tags]
    for tag, path in zip(tags, files):
        path.write_bytes(b"Pi4000-CPU:" + tag.encode() + bytes(65536))
    out = root / "output"

    def run(*images):
        return subprocess.run([sys.executable, script, *images, out],
                              capture_output=True, check=False).returncode

    assert run(files[1], files[0], files[2]) and not out.exists()
    assert run(*files) == 0
    assert (out / "cpu.txt").read_bytes() == b"kernel=cpu040.img\n"
    for tag, path in zip(tags, files):
        data = (out / f"cpu{tag}.img").read_bytes()
        assert data[:-12] == path.read_bytes()
        assert data[-12:-4] == b"P4CPU" + tag.encode()
        assert int.from_bytes(data[-4:], "little") == len(data)
    assert run(*files) != 0
    print("Offline packer rejects swapped images and existing destinations")
