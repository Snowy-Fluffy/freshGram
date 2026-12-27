#!/usr/bin/env python3
"""Create and unpack the full-source archive of a release.

create  <source dir> <tag> <output dir>
extract <archive dir> <destination>
"""

import gzip
import hashlib
import os
import shutil
import stat
import subprocess
import sys
import tarfile
from pathlib import Path, PurePosixPath

SUMS = "SHA256SUMS-source"
# GitHub rejects release assets of 2 GiB and more.
ASSET_LIMIT = 2 * 1024 ** 3


def fail(message):
    print(f"::error::{message}")
    sys.exit(1)


def sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as file:
        for chunk in iter(lambda: file.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def create(source, tag, output):
    source, output = Path(source).resolve(), Path(output).resolve()
    status = subprocess.run(
        ["git", "-C", str(source), "submodule", "status", "--recursive"],
        check=True, capture_output=True, text=True).stdout
    missing = [line for line in status.splitlines() if line[:1] in "-+U"]
    if missing:
        fail("Submodules are missing or at the wrong commit:\n" + "\n".join(missing))
    mtime = int(subprocess.run(
        ["git", "-C", str(source), "log", "-1", "--format=%ct"],
        check=True, capture_output=True, text=True).stdout)

    def normalize(info):
        if PurePosixPath(info.name).name == ".git":
            return None
        info.uid = info.gid = 0
        info.uname = info.gname = ""
        info.mtime = mtime
        return info

    name = f"freshGram-{tag}-full-source"
    archive = output / f"{name}.tar.gz"
    output.mkdir(parents=True, exist_ok=True)
    with open(archive, "wb") as raw:
        with gzip.GzipFile(filename="", mode="wb", fileobj=raw, mtime=0, compresslevel=6) as zipped:
            with tarfile.open(fileobj=zipped, mode="w", format=tarfile.PAX_FORMAT) as tar:
                tar.add(source, arcname=name, filter=normalize)
    size = archive.stat().st_size
    if size >= ASSET_LIMIT:
        fail(f"{archive.name} is {size} bytes, too large for a release asset.")
    (output / SUMS).write_text(f"{sha256(archive)}  {archive.name}\n", newline="\n")
    print(f"Created {archive.name}: {size} bytes")


def verified_archive(directory):
    sums = directory / SUMS
    if not sums.is_file():
        fail(f"{SUMS} is missing from the source artifact.")
    expected, name = sums.read_text().split()
    archive = directory / name
    if not archive.is_file():
        fail(f"{name} is missing from the source artifact.")
    if sha256(archive) != expected:
        fail(f"Checksum mismatch for {name}.")
    return archive


def unpack(archive, destination, symlinks_as_files):
    with tarfile.open(archive, "r:gz") as tar:
        for member in tar:
            parts = PurePosixPath(member.name).parts[1:]
            if not parts:
                continue
            if ".." in parts:
                fail(f"Unsafe path in the archive: {member.name}")
            target = destination.joinpath(*parts)
            if member.isdir():
                target.mkdir(parents=True, exist_ok=True)
                continue
            target.parent.mkdir(parents=True, exist_ok=True)
            if member.issym():
                if symlinks_as_files:
                    # The same as a clone with core.symlinks=false.
                    target.write_bytes(member.linkname.encode())
                else:
                    os.symlink(member.linkname, target)
                continue
            if not member.isfile():
                fail(f"Unsupported entry in the archive: {member.name}")
            with tar.extractfile(member) as data, open(target, "wb") as file:
                shutil.copyfileobj(data, file)
            os.chmod(target, member.mode & 0o777)
            os.utime(target, (member.mtime, member.mtime))


def windows_line_endings(destination):
    """Give the files the line endings a clone on a Windows runner has.

    The archive has LF endings; batch files need CRLF, and the library cache
    key hashes the files, so it has to match the one of a cloned build.
    """
    def git(*args, **kwargs):
        return subprocess.run(
            ["git", "-C", str(destination), "-c", "core.longpaths=true",
             "-c", "core.safecrlf=false", *args],
            check=True, **kwargs)

    git("init", "-q")
    git("-c", "core.autocrlf=false", "add", "-A", "-f")
    for name in git("ls-files", "-z", capture_output=True).stdout.split(b"\0"):
        if name:
            os.remove(os.path.join(os.fsencode(destination), name))
    git("-c", "core.autocrlf=true", "checkout-index", "-a", "-f")

    def writable(function, path, _):
        os.chmod(path, stat.S_IWRITE)
        function(path)

    shutil.rmtree(destination / ".git", onerror=writable)


def extract(directory, destination):
    directory, destination = Path(directory), Path(destination).resolve()
    archive = verified_archive(directory)
    if destination.exists() and any(destination.iterdir()):
        fail(f"{destination} is not empty.")
    destination.mkdir(parents=True, exist_ok=True)
    windows = os.environ.get("RUNNER_OS") == "Windows"
    unpack(archive, destination, windows)
    if windows:
        windows_line_endings(destination)
    print(f"Unpacked {archive.name} into {destination}")


if __name__ == "__main__":
    commands = {"create": (create, 3), "extract": (extract, 2)}
    if len(sys.argv) < 2 or sys.argv[1] not in commands or len(sys.argv) - 2 != commands[sys.argv[1]][1]:
        sys.exit(__doc__)
    commands[sys.argv[1]][0](*sys.argv[2:])
