import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

source = Path(__file__).resolve().parents[1]
binary = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(prefix="fq-verify-") as directory:
    project = Path(directory)
    for name in ("Makefile", "fq.h", "linux-anything.toml", "main.c", "match.c", "out.c", "regex.c", "text.c", "walk.c"):
        shutil.copyfile(source / name, project / name)
    for name in ("scenarios", "test"):
        shutil.copytree(source / name, project / name)
    (project / "build").mkdir()
    shutil.copy2(binary, project / "build/fq")
    for args in [
        ["import", str(source / "verification/win64.labundle")],
        ["scenario", "check"],
        ["plan"],
        ["replay", "--baseline", "win64", "--build", "linux", "--id", "candidate"],
        ["diff", "--run", "candidate"],
        ["gate", "--run", "candidate"],
        ["coverage"],
    ]:
        subprocess.run(["linux-anything", *args], cwd=project, check=True)
