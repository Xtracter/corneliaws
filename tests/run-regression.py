"""Run the core isolated HTTP/TLS regression suite on the native platform."""
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
if os.name == "nt":
    paired = ("windows-smoke.py", "windows-cgi-smoke.py", "auth-smoke.py")
    extra = ("windows-upload-smoke.py",)
elif sys.platform.startswith("linux"):
    paired = ("linux-smoke.py", "linux-maintenance-smoke.py", "auth-smoke.py")
    extra = ("linux-launcher-smoke.py",)
else:
    raise SystemExit("Use native Linux or Windows Python.")

for script in paired:
    for mode in ([], ["--tls"]):
        print("==>", script, *mode, flush=True)
        subprocess.run([sys.executable, str(ROOT / "tests" / script), *mode],
                       cwd=ROOT, check=True)
for script in extra:
    print("==>", script, flush=True)
    subprocess.run([sys.executable, str(ROOT / "tests" / script)],
                   cwd=ROOT, check=True)
print("PASS: core HTTP/TLS regression suite", flush=True)
