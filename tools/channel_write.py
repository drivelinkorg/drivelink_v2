#!/usr/bin/env python3
"""Write a channel index: collect the packages of a build, add or withdraw a version, sign the list.

    python tools/channel_write.py collect --dist DIR --version V --commit SHA --changelog FILE --out DIR [--extra FILE]
    python tools/channel_write.py add --channel main --current FILE --entry FILE --out FILE KEY
    python tools/channel_write.py withdraw --channel main --current FILE --version V --reason TEXT --out FILE KEY
    python tools/channel_write.py newest --channel main --current FILE     # the newest version that isn't withdrawn

`collect` takes the packages that CI uploaded, checks every record, and puts the files for the
GitHub release into OUT/files with their SHA256SUMS, and the version's entry for the index into
OUT/entry.json. A package that isn't public stays out. The entry gets its addresses from
tools/channel_github.py, once the release is published.

KEY is `--key-env NAME`, an environment variable with the secret key as PEM, or `--throwaway-key
--keys-out FILE` for a check: the index is then signed with a key made for the run, and FILE is the
keys.json that fits it. OpenSSL signs. The secret key goes to it through a pipe, never into a file
or an argument, so signing needs Linux or macOS. What is written was read back with channel_index.read.

--current may name a file that doesn't exist: the channel then starts with sequence 1.
packaging/channels/README.md defines the format. Standard library only.
"""
import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import apt_repo
import channel_index
import package_linux
import package_record
import s3_images
import version
from package_common import Failure
from ros_packages import ROS_PACKAGES, ROS_TARGETS, debian_name

KEEP_MAIN = 14                       # versions of the Main channel (distribution/D-6)
PUBLIC_KEY = bytes.fromhex('302a300506032b6570032100')  # what stands before an Ed25519 key in DER


def now():
    return datetime.datetime.now(datetime.timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ')


def sha256(path):
    with open(path, 'rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


# --- The packages of a build --------------------------------------------------

def _checked(record, full, commit, name):
    """The record, once it is right and of this build."""
    found = package_record.problems(record)
    if not found and (record['version'], record['commit']) != (full, commit):
        found = [f'it is of {record["version"]} at {record["commit"]}, not {full} at {commit}']
    if found:
        raise Failure(f'{name}: the package record is wrong:\n  ' + '\n  '.join(found))
    return record


def _firmware(path, full, commit):
    """The record inside a firmware zip, checked against the files beside it."""
    with zipfile.ZipFile(path) as archive:
        record = _checked(json.loads(archive.read(package_record.NAME)), full, commit, path.name)
        for file in record['files']:
            data = archive.read(file['name'])
            if (len(data), hashlib.sha256(data).hexdigest()) != (file['size'], file['sha256']):
                raise Failure(f'{path.name}: {file["name"]} differs from the record')
    if path.name != f'drivelink-firmware-{full}-{record["name"]}.zip':
        raise Failure(f'{path.name}: holds the package {record["name"]}')
    return record


def deb_names(full):
    """Every Debian package that a published version has."""
    names = set()
    for release in apt_repo.SUITES:
        packages = [package.name for package in package_linux.packages_for('ubuntu', release)]
        packages += [debian_name(ROS_TARGETS[release], name) for name in ROS_PACKAGES]
        names |= {package_linux.deb_name(name, package_linux.package_version(full, 'ubuntu', release), arch)
                  for name in packages for arch in apt_repo.ARCHES}
    return names


def app_names():
    return {'windows-amd64', *(f'ubuntu{release}-{arch}' for release in apt_repo.SUITES for arch in apt_repo.ARCHES)}


def _expect(what, actual, expected):
    if set(actual) != set(expected):
        raise Failure(f'{what}: missing {sorted(set(expected) - set(actual))}, '
                      f'unexpected {sorted(set(actual) - set(expected))}')


def _only(dist, pattern):
    """{name: path} of the files below `dist`. One name twice is an error."""
    found = {}
    for path in sorted(Path(dist).rglob(pattern)):
        if path.name in found:
            raise Failure(f'{path.name} is there twice')
        found[path.name] = path
    return found


def _download(path):
    return {'name': path.name, 'size': path.stat().st_size, 'sha256': sha256(path)}


def collect(dist, full, commit, changelog, out, extra=(), published=None):
    """Fill `out` and return (entry without addresses, names of the packages that aren't public)."""
    if version.channel(full) == 'dev':
        raise Failure(f'{full} is not a version of a channel')
    if not changelog.strip():
        raise Failure('the changelog is empty')
    take, packages, private = [*map(Path, extra)], [], []
    for path in _only(dist, 'drivelink-firmware-*.zip').values():
        record = _firmware(path, full, commit)
        if not record['public']['allowed']:
            private.append(record['name'])
            continue
        symbols = path.with_name(path.name.replace('drivelink-firmware-', 'drivelink-symbols-'))
        if not symbols.is_file():
            raise Failure(f'{symbols.name} is missing')
        take += [path, symbols]
        packages.append({'record': record, 'downloads': [_download(path)]})
    missing = {s3_images.name(image) for image in s3_images.IMAGES} - {p['record']['name'] for p in packages}
    if missing:
        raise Failure(f'no public firmware package for {sorted(missing)}')
    packages.sort(key=lambda package: package['record']['name'])

    apps = []
    for path in _only(dist, 'drivelink-app-*.json').values():
        record = _checked(json.loads(path.read_text(encoding='utf-8')), full, commit, path.name)
        files = [path.with_name(file['name']) for file in record['files']]
        found = package_record.problems(record, path.parent)
        if found or not record['public']['allowed']:
            raise Failure(f'{path.name}: ' + ('; '.join(found) or record['public']['reason']))
        apps.append({'record': record, 'downloads': [_download(file) for file in files]})
        take += [file for file in files if file.suffix != '.deb']
    _expect('apps', [package['record']['name'] for package in apps], app_names())
    debs = _only(dist, '*.deb')
    _expect('Debian packages', debs, deb_names(full))

    files = Path(out) / 'files'
    files.mkdir(parents=True)
    for path in [*take, *debs.values()]:
        shutil.copyfile(path, files / path.name)
    lines = [f'{sha256(path)}  {path.name}\n' for path in sorted(files.iterdir())]
    (files / 'SHA256SUMS').write_text(''.join(lines), encoding='utf-8', newline='\n')
    entry = {'version': full, 'commit': commit, 'published': published or now(), 'changelog': changelog,
             'ros': [_download(path) for name, path in debs.items() if name.startswith('ros-')], 'packages': packages + apps}
    (Path(out) / 'entry.json').write_text(json.dumps(entry, indent=1, ensure_ascii=False) + '\n', encoding='utf-8',
                                          newline='\n')
    return entry, private


def with_addresses(entry, addresses):
    """The entry with the address of each download. `addresses` is {SHA-256: address}."""
    groups = [*(package['downloads'] for package in entry['packages']), entry.get('ros', [])]
    lost = [file['name'] for files in groups for file in files if file['sha256'] not in addresses]
    if lost:
        raise Failure(f'the release has no file {", ".join(lost)}')

    def addressed(files):
        return [{**file, 'url': addresses[file['sha256']]} for file in files]
    return {**entry, **({'ros': addressed(entry['ros'])} if 'ros' in entry else {}),
            'packages': [{**package, 'downloads': addressed(package['downloads'])} for package in entry['packages']]}


# --- The list ------------------------------------------------------------------

def _next(data, channel, versions):
    return {'schema': channel_index.SCHEMA_VERSION, 'channel': channel,
            'sequence': (data['sequence'] if data else 0) + 1, 'published': now(), 'versions': versions}


def add(data, entry, channel):
    """The next list, with `entry` in its place. `data` is the list so far, or None. The same build
    may come again, when a publish was cut before its index was live: its text and time stay.
    An older one is refused, because apt, the guide and the web flasher would go back to it."""
    offered = newest(data)
    if offered and channel_index.order(entry['version']) < channel_index.order(offered):
        raise Failure(f'{offered} is published and newer than {entry["version"]}')
    versions = list(data['versions']) if data else []
    for old in versions:
        if old['version'] == entry['version']:
            if 'withdrawn' in old:
                raise Failure(f'{old["version"]} was withdrawn: {old["withdrawn"]["reason"]}')
            if {**old, 'published': '', 'changelog': ''} != {**entry, 'published': '', 'changelog': ''}:
                raise Failure(f'{old["version"]} is listed with other packages')
            entry = old
    versions = [entry, *(old for old in versions if old['version'] != entry['version'])]
    versions.sort(key=lambda item: channel_index.order(item['version']), reverse=True)
    if channel == 'main':
        versions = versions[:KEEP_MAIN]
        if entry not in versions:
            raise Failure(f'{entry["version"]} is older than the {KEEP_MAIN} versions that are kept')
    return _next(data, channel, versions)


def withdraw(data, full, reason):
    """The next list, with one version withdrawn."""
    if not reason.strip():
        raise Failure('a withdrawal needs a reason: the app shows it')
    if not data or full not in [entry['version'] for entry in data['versions']]:
        raise Failure(f'{full} is not in the index')
    return _next(data, data['channel'], [
        {**entry, 'withdrawn': {'reason': reason.strip()}} if entry['version'] == full else entry
        for entry in data['versions']])


def newest(data):
    """The newest version that isn't withdrawn, or None."""
    return next((entry['version'] for entry in (data or {'versions': []})['versions'] if 'withdrawn' not in entry), None)


# --- The signature ---------------------------------------------------------------

def _openssl(*args, key=None):
    try:
        done = subprocess.run(['openssl', *map(str, args)], input=key, capture_output=True)
    except FileNotFoundError:
        raise Failure('openssl is missing') from None
    if done.returncode:
        # Never the input: it is the key.
        raise Failure(f'openssl {args[0]} failed: {done.stderr.decode("utf-8", "replace").strip()}')
    return done.stdout


class Signer:
    """OpenSSL with one secret Ed25519 key, given as PEM."""

    def __init__(self, pem):
        self._pem = pem
        der = _openssl('pkey', '-pubout', '-outform', 'DER', key=pem)
        if not der.startswith(PUBLIC_KEY) or len(der) != len(PUBLIC_KEY) + 32:
            raise Failure('the signing key is not an Ed25519 key')
        self.public = der[len(PUBLIC_KEY):]

    @classmethod
    def throwaway(cls):
        return cls(_openssl('genpkey', '-algorithm', 'ed25519'))

    def sign(self, message):
        with tempfile.TemporaryDirectory() as folder:  # OpenSSL wants to know the message's length
            path = Path(folder) / 'message'
            path.write_bytes(message)
            return _openssl('pkeyutl', '-sign', '-rawin', '-inkey', '/dev/stdin', '-in', path, key=self._pem)


def signed(data, signer, keys, last_sequence=0):
    """The bytes of the index file, read back as a reader does."""
    text = json.dumps(data, ensure_ascii=False, separators=(',', ':'))
    found = channel_index.envelope(text, signer.public, signer.sign(text.encode('utf-8')))
    try:
        index = channel_index.read(found, data['channel'], keys, last_sequence)
    except channel_index.Refused as error:
        raise Failure(f'a reader would refuse the new index ({error.code}): {error}') from error
    if index.unreadable:
        raise Failure(f'a reader of this version could not use {index.unreadable}')
    return found


def load(path, channel, keys):
    """The list in an index file, or None when there is no file."""
    if not Path(path).is_file():
        return None
    try:
        return channel_index.read(Path(path).read_bytes(), channel, keys).data
    except channel_index.Refused as error:
        raise Failure(f'{path}: refused ({error.code}): {error}') from error


def _keys(path):
    return json.loads(Path(path).read_text(encoding='utf-8'))


def _write(args, data, old):
    keys = _keys(args.keys)
    if args.throwaway_key:
        signer = Signer.throwaway()
        keys[args.channel] = {'current': signer.public.hex(), 'spare': None}
        args.keys_out.write_text(json.dumps(keys, indent=1) + '\n', encoding='utf-8')
        print('channel_write: signing with a THROWAWAY key; the index is for checks only')
    else:
        pem = os.environ.get(args.key_env, '')
        if not pem.strip():
            raise Failure(f'the environment variable {args.key_env} is unset or empty')
        signer = Signer(pem.encode('ascii'))
    found = signed(data, signer, keys, old['sequence'] + 1 if old else 1)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(found)
    print(f'{args.out}: {args.channel} {data["sequence"]}, {len(data["versions"])} versions, newest offered '
          f'{newest(data)}')


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = parser.add_subparsers(dest='command', required=True)
    gather = sub.add_parser('collect', help="the files of a release and the version's entry")
    gather.add_argument('--dist', type=Path, required=True, help='the packages that CI uploaded')
    gather.add_argument('--version', required=True)
    gather.add_argument('--commit', required=True)
    gather.add_argument('--changelog', type=Path, required=True)
    gather.add_argument('--out', type=Path, required=True)
    gather.add_argument('--extra', type=Path, action='append', default=[], help='another file for the release')

    def with_index(name, text):
        command = sub.add_parser(name, help=text)
        command.add_argument('--channel', required=True, choices=('release', 'main'))
        command.add_argument('--current', type=Path, required=True, help='the index so far; may be missing')
        command.add_argument('--keys', type=Path, default=channel_index.KEYS)
        return command
    for name, text in (('add', 'add a version'), ('withdraw', 'withdraw a version')):
        command = with_index(name, text)
        command.add_argument('--out', type=Path, required=True)
        key = command.add_mutually_exclusive_group(required=True)
        key.add_argument('--key-env', metavar='NAME')
        key.add_argument('--throwaway-key', action='store_true')
        command.add_argument('--keys-out', type=Path)
        if name == 'add':
            command.add_argument('--entry', type=Path, required=True)
        else:
            command.add_argument('--version', required=True)
            command.add_argument('--reason', required=True)
    with_index('newest', "print the newest version that isn't withdrawn")
    args = parser.parse_args(argv)
    if getattr(args, 'throwaway_key', False) and not args.keys_out:
        parser.error('--throwaway-key needs --keys-out')
    try:
        if args.command == 'collect':
            entry, private = collect(args.dist, args.version, args.commit, args.changelog.read_text(encoding='utf-8'),
                                     args.out, args.extra)
            print(f'{args.version}: {", ".join(package["record"]["name"] for package in entry["packages"])}; '
                  f'not public: {", ".join(private) or "none"}')
            return 0
        old = load(args.current, args.channel, _keys(args.keys))
        if args.command == 'newest':
            print(newest(old) or '')
        elif args.command == 'add':
            _write(args, add(old, json.loads(args.entry.read_text(encoding='utf-8')), args.channel), old)
        else:
            _write(args, withdraw(old, args.version, args.reason), old)
    except (Failure, OSError, KeyError, ValueError, zipfile.BadZipFile) as error:
        print(f'channel_write: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
