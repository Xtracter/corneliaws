"""Check clean/help on a disposable tree; never touch an installed server."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--platform", choices=("linux", "windows"),
                    default="windows" if os.name == "nt" else "linux")
parser.add_argument("--make", default="make")
parser.add_argument("--batch", action="store_true", help="Test native build.cmd instead of make")
args = parser.parse_args()
if args.batch and (os.name != "nt" or args.platform != "windows"):
    parser.error("--batch requires native Windows")

shared = ["cgi-bin/hello-win.cgi", "tests/cgi-fixture.cgi"]
linux = ["bin/cornelia_d", "bin/cornelia_tls", "bin/mkpasswd", "bin/jspz",
         "bin/ftp_cornelia", "bin/findip", "bin/readraw", "tests/cgi-response-test"]
windows = ["bin/cornelia_d.exe", "bin/cornelia_tls.exe", "bin/mkpasswd.exe",
           "bin/jspz.exe", "tests/cgi-response-test.exe"]
generated = shared + (windows if args.platform == "windows" else linux)
protected = [
    "log/access.log", "log/error.log", "log/http.log", "conf/corny.conf",
    "conf/corny-windows.conf", "conf/admin.passwd", "conf/jspz-java.path",
    "cert/private.key", "cert/server-cert.pem", "uploads/document.txt",
    "run/cornelia-http.pid", "JSPZWD/generated.java", "www/index.html",
    "cgi-bin/test.cgi", "bin/cornelia.sh", "bin/libcrypto-test-x64.dll",
] + (linux if args.platform == "windows" else windows)

with tempfile.TemporaryDirectory(prefix="Cornelia clean ") as folder:
    home = Path(folder)
    for name in ("makefile", "makefile.linux", "makefile.windows", "build.cmd"):
        shutil.copyfile(ROOT / name, home / name)
    for name in generated + protected:
        p = home / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(("fixture:" + name).encode())

    def run(target):
        cmd = (["cmd.exe", "/d", "/c", "build.cmd", target] if args.batch else
               [args.make, "PLATFORM=" + args.platform, target])
        subprocess.run(cmd, cwd=home, check=True)

    run("help")
    assert all((home / n).is_file() for n in generated)
    run("clean")
    run("clean")  # idempotent
    for name in generated:
        assert not (home / name).exists(), name
    for name in protected:
        assert (home / name).read_bytes() == ("fixture:" + name).encode(), name
print("PASS: clean removes only generated binaries; configuration/runtime files unchanged")
