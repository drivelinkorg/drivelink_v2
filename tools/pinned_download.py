"""Downloads a file whose SHA-256 is pinned in the repo, for the tools that fetch their own program."""
import hashlib
from pathlib import Path
import shutil
import tempfile
import time
import urllib.request

TRIES = 3


class DownloadError(Exception):
    """The file can't be fetched, or isn't the pinned one."""


def download(url, target):
    for left in range(TRIES - 1, -1, -1):
        try:
            with urllib.request.urlopen(url, timeout=60) as response, open(target, 'wb') as file:
                shutil.copyfileobj(response, file, 1 << 20)
                if response.length:   # what is still to come: reading ends without an error
                    raise OSError('the connection ended early')
            return
        except OSError as error:   # URLError and a broken connection are too
            if not left:
                raise DownloadError(f'{url}: {error}') from None
            time.sleep(5)


def fetch(url, target, sha256, pins):
    """Download `url` to the path `target`; DownloadError unless it has this hash. `pins` names the file with the pin."""
    download(url, target)
    with open(target, 'rb') as file:
        digest = hashlib.file_digest(file, 'sha256').hexdigest()
    if digest != sha256:
        raise DownloadError(f'{target.name} has the SHA-256 {digest}, not the one in {pins}')


def install(path, folder, unpack, url, sha256, pins):
    """`path`, a program below `folder`. When it isn't there, the pinned archive is downloaded and
    `unpack(archive, out)` puts what becomes `folder` into the new folder `out`."""
    if path.is_file():
        return path
    folder.parent.mkdir(parents=True, exist_ok=True)
    # Beside its place, so that the rename at the end is one step: an interrupted download leaves nothing usable.
    with tempfile.TemporaryDirectory(dir=folder.parent, prefix=f'.{folder.name}-') as scratch:
        archive, out = Path(scratch) / f'{folder.parent.name}{Path(url).suffix}', Path(scratch) / 'out'
        print(f'{folder.parent.name}: downloading {folder.name} to {folder}', flush=True)
        fetch(url, archive, sha256, pins)
        unpack(archive, out)
        (out / path.relative_to(folder)).chmod(0o755)
        try:
            if folder.exists() and not path.is_file():      # incomplete: a virus scanner took the program, say
                folder.rename(Path(scratch) / 'incomplete')
            out.rename(folder)
        except OSError:
            if not path.is_file():      # else another run was faster
                raise
    return path
