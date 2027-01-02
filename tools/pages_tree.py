#!/usr/bin/env python3
"""Change one part of the published website and leave the others alone (distribution design, section 6).

    python tools/pages_tree.py compose --site DIR --new DIR --part docs [--part ...] --out DIR
    python tools/pages_tree.py check --tree DIR [--index-keys FILE] [--apt-key FILE] [--apt-main-key FILE]
    python tools/pages_tree.py push --tree DIR --replaces SHA --message TEXT [--remote URL]

Three workflows write the website: docs.yml the guide, a release its guide, apt suites and index, and
main-channel.yml the apt suites and index of Main. The branch gh-pages holds what is published, as one
commit. .github/workflows/pages.yml is the only one that changes it, one run at a time: it reads the branch,
composes, checks, pushes and deploys.

A part is a list of paths, below. `docs` is every path that no other part has. --new may hold only paths
of the parts that are named.
  - `docs` is replaced as a whole. Without `release`, the guide was built with the web flasher image and the
    screenshots of the last release, taken from gh-pages: they must still be the ones there. The flasher's files
    belong to `release`, so that a withdrawal can change them. An empty image is none.
  - Of another part, what --new holds is replaced, and the rest stays: a withdrawal may change only the index.
  - An index must have a higher sequence than the one it replaces, or be the same file. Otherwise another run
    has published meanwhile, and replacing its index would lose a version.

`check` verifies both indexes and runs apt against the suites, so it needs Linux. Standard library only.
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import apt_repo
import channel_index
import channel_write
from package_common import Failure

ROOT = Path(__file__).resolve().parents[1]
APT = ROOT / 'packaging/apt'
MAIN_KEY = APT / apt_repo.MAIN_KEYRING
FLASHER = 'flash/drivelink-merged.bin'
FLASH = ('flash/manifest.json', FLASHER)
SCREENSHOTS = 'images/screenshots/'
# A part's paths. What belongs together is one group: all of it comes, or nothing.
PARTS = {
    'release': ((*(f'dists/{suite}' for suite in apt_repo.SUITES.values()), f'pool/{apt_repo.COMPONENT}',
                 apt_repo.KEYRING), ('channels/release.json',), FLASH),
    'main': ((*(f'dists/{suite}{apt_repo.MAIN_SUFFIX}' for suite in apt_repo.SUITES.values()),
              f'pool/{apt_repo.MAIN_POOL}', apt_repo.MAIN_KEYRING), ('channels/main.json',)),
}
AUTHOR = ('github-actions[bot]', '41898282+github-actions[bot]@users.noreply.github.com')


def files(root):
    """Every file below `root`, as relative paths, without git's own."""
    found = set()
    for path in Path(root).rglob('*'):
        name = path.relative_to(root).as_posix()
        if name == '.git' or name.startswith('.git/'):
            continue
        if path.is_symlink():
            raise Failure(f'{name} is a symbolic link')
        if path.is_file():
            found.add(name)
    return found


def _owner(name):
    """(part, the path of that part that holds the file)."""
    for part, groups in PARTS.items():
        for path in (path for group in groups for path in group):
            if name == path or name.startswith(path + '/'):
                return part, path
    if name.split('/')[0] in ('dists', 'pool', 'channels'):
        raise Failure(f'{name} belongs to no part of the website')
    return 'docs', ''


def _sequence(path):
    """An index's sequence, without looking at its signature: `check` does that."""
    return json.loads(json.loads(path.read_text(encoding='utf-8'))['payload'])['sequence']


def _image(root):
    path = root / FLASHER
    return path.read_bytes() if path.is_file() else b''


def _old_guide(site, new):
    """Whether a guide reuses files of a release that isn't the published one, or lost its flasher image."""
    shots = [name for name in files(site) if name.startswith(SCREENSHOTS) and (new / name).is_file()]
    return _image(site) != _image(new) or any((site / name).read_bytes() != (new / name).read_bytes() for name in shots)


def compose(site, new, parts, out):
    """Write the website with the parts of `new` in place of those of `site`. Returns the files that changed."""
    site, new, out = Path(site), Path(new), Path(out)
    if out.exists():
        raise Failure(f'{out} exists')
    guide_only = 'docs' in parts and 'release' not in parts
    incoming = {name: _owner(name) for name in files(new) if not (guide_only and name in FLASH)}
    foreign = sorted(name for name, (part, _) in incoming.items() if part not in parts)
    if foreign:
        raise Failure(f'not part of {", ".join(parts)}: {", ".join(foreign[:5])}')
    if not incoming:
        raise Failure(f'{new} is empty')
    if 'docs' in parts and not (new / 'index.html').is_file():
        raise Failure('the new guide has no index.html')
    if guide_only and _old_guide(site, new):
        raise Failure('the guide was built without the flasher image or the screenshots of the published release. Build '
                      'it again: run docs.yml')
    replaced = {path for _, path in incoming.values()}
    for part in parts:
        for group in PARTS.get(part, ()):
            here = [path for path in group if path in replaced]
            if here and len(here) != len(group):
                raise Failure(f'{part}: {sorted(set(group) - set(here))} is missing beside {here}')
    for name in sorted(incoming):
        if name.startswith('channels/') and (site / name).is_file() \
                and (site / name).read_bytes() != (new / name).read_bytes() \
                and _sequence(new / name) <= _sequence(site / name):
            raise Failure(f'{name}: sequence {_sequence(new / name)} would replace {_sequence(site / name)}: another '
                          f'run has published meanwhile. Start this one again')
    kept = {name for name in files(site) if _owner(name)[1] not in replaced}
    out.mkdir(parents=True)
    for root, names in ((site, kept), (new, incoming)):
        for name in names:
            (out / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(root / name, out / name)
    (out / '.nojekyll').touch()
    return sorted(replaced)


def check(tree, index_keys=channel_index.KEYS, apt_key=APT / apt_repo.KEYRING, apt_main_key=MAIN_KEY):
    """Both indexes and every apt suite of a website. A channel that it doesn't have yet is no problem."""
    tree = Path(tree)
    keys = json.loads(Path(index_keys).read_text(encoding='utf-8'))
    for channel in PARTS:
        data = channel_write.load(tree / f'channels/{channel}.json', channel, keys)
        print(f'PASS {channel}: index {data["sequence"]}, newest offered {channel_write.newest(data)}' if data
              else f'SKIP {channel}: no index yet', flush=True)
    if (tree / 'dists').is_dir():
        apt_repo.verify(tree, apt_key, apt_main_key if Path(apt_main_key).is_file() else None)


def push(tree, replaces, message, remote, git='git'):
    """Make `tree` the one commit of gh-pages. `replaces` is the commit it was composed from, or '' when there
    was no branch: a branch that has moved since is left alone."""
    def run(*args):
        done = subprocess.run([git, *args], cwd=tree, capture_output=True, text=True)
        if done.returncode:
            # The remote's address holds the token.
            raise Failure(f'git {args[0]} failed: {done.stderr.strip().replace(remote, "REMOTE")}')
    shutil.rmtree(Path(tree) / '.git', ignore_errors=True)
    run('init', '-q', '-b', 'gh-pages')
    run('config', 'user.name', AUTHOR[0])
    run('config', 'user.email', AUTHOR[1])
    run('config', 'core.autocrlf', 'false')
    run('add', '-A', '-f')
    run('commit', '-q', '-m', message)
    run('push', '-q', f'--force-with-lease=refs/heads/gh-pages:{replaces}', remote, 'HEAD:refs/heads/gh-pages')
    shutil.rmtree(Path(tree) / '.git', ignore_errors=True)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = parser.add_subparsers(dest='command', required=True)
    composing = sub.add_parser('compose', help='the website with a part replaced')
    composing.add_argument('--site', type=Path, required=True, help='what is published: a checkout of gh-pages')
    composing.add_argument('--new', type=Path, required=True)
    composing.add_argument('--part', action='append', required=True, choices=('docs', *PARTS))
    composing.add_argument('--out', type=Path, required=True)
    checking = sub.add_parser('check', help='the indexes and the apt suites of a website')
    checking.add_argument('--tree', type=Path, required=True)
    checking.add_argument('--index-keys', type=Path, default=channel_index.KEYS)
    checking.add_argument('--apt-key', type=Path, default=APT / apt_repo.KEYRING)
    checking.add_argument('--apt-main-key', type=Path, default=MAIN_KEY)
    pushing = sub.add_parser('push', help='make it the one commit of gh-pages')
    pushing.add_argument('--tree', type=Path, required=True)
    pushing.add_argument('--replaces', required=True, help='the commit that --site was')
    pushing.add_argument('--message', required=True)
    pushing.add_argument('--remote', help='default: this repository on GitHub, with GH_TOKEN')
    args = parser.parse_args(argv)
    try:
        if args.command == 'compose':
            print('replaced: ' + ', '.join(path or 'the guide' for path in compose(args.site, args.new, args.part, args.out)))
        elif args.command == 'check':
            check(args.tree, args.index_keys, args.apt_key, args.apt_main_key)
        else:
            remote = args.remote or (f'https://x-access-token:{os.environ["GH_TOKEN"]}@github.com/'
                                     f'{os.environ["GITHUB_REPOSITORY"]}.git')
            push(args.tree, args.replaces, args.message, remote)
    except (Failure, apt_repo.RepoError, apt_repo.MissingTool, OSError, KeyError, ValueError) as error:
        print(f'pages_tree: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
