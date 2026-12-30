"""在产生 PDB 的构建机上归档并加密，禁止明文符号进入工作流产物。"""

import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile


def archive(bin_dir, destination, label, recipient):
    if not recipient.strip().startswith("-----BEGIN PGP PUBLIC KEY BLOCK-----"):
        raise ValueError("Configure GP_SYMBOL_RECIPIENT with the archive public key")
    for name in ("GlassPill", "GlassPillSettings", "GlassLoader", "GlassPillInstallerActions"):
        if not (bin_dir / f"{name}.pdb").stat().st_size:
            raise ValueError(f"Empty PDB: {name}")

    # Git for Windows 自带的 gpg 使用 POSIX 路径，临时工作目录内只传相对路径。
    with tempfile.TemporaryDirectory() as work:
        temp = Path(work)
        (temp / "recipient.asc").write_text(recipient.strip() + "\n", encoding="ascii")
        with zipfile.ZipFile(temp / "symbols.zip", "w", zipfile.ZIP_DEFLATED, compresslevel=1) as bundle:
            for pdb in sorted(bin_dir.glob("*.pdb")):
                bundle.write(pdb, pdb.name)
            bundle.writestr("BUILD.json", json.dumps({
                "commit": os.environ["GITHUB_SHA"],
                "run_id": os.environ["GITHUB_RUN_ID"],
                "version_and_preset": label,
            }, indent=2))
        gpg = shutil.which("gpg") or Path(os.environ["ProgramFiles"]) / "Git/usr/bin/gpg.exe"
        subprocess.run([
            gpg, "--no-options", "--batch", "--homedir", ".", "--no-autostart",
            "--recipient-file", "recipient.asc", "--compress-algo", "none",
            "--output", "symbols.zip.gpg", "--encrypt", "symbols.zip",
        ], cwd=temp, check=True)
        destination.mkdir(parents=True, exist_ok=False)
        encrypted = destination / f"GlassPill-{label}-symbols.zip.gpg"
        shutil.move(temp / "symbols.zip.gpg", encrypted)
        with encrypted.open("rb") as stream:
            digest = hashlib.file_digest(stream, "sha256").hexdigest()
        (destination / "SHA256SUMS.txt").write_bytes(f"{digest}  {encrypted.name}\n".encode())


if __name__ == "__main__":
    preset = sys.argv[1]
    info = json.loads(Path("resources/version/version.json").read_text(encoding="utf-8"))
    version = f"{info['major']}.{info['minor']}.{info['patch']}.{os.environ['GITHUB_RUN_NUMBER']}"
    archive(Path("build") / preset / "bin", Path("build/symbols"), f"{version}-{preset}",
            os.environ["GP_SYMBOL_RECIPIENT"])
