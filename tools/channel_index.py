#!/usr/bin/env python3
"""Check a channel index: the signed list of versions of a channel (distribution/D-11, distribution/D-35).

    python tools/channel_index.py check channels/main.json --channel main [--keys FILE] [--last-sequence N]
                                        [--spare-seen ID]
    python tools/channel_index.py vectors [--write]    # packaging/channels/vectors: compare, or write them

packaging/channels/README.md defines the file, its signature and the rules of a
reader. This is the reader that the publisher and the tests use, and `read`
follows the order of those rules. The test vectors are for every other reader
too. Standard library only.
"""
import argparse
import base64
import binascii
import copy
from dataclasses import dataclass, field
import hashlib
import itertools
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))
import ed25519
import json_schema
import package_record
import version

CHANNELS = ROOT / 'packaging/channels'
KEYS = CHANNELS / 'keys.json'
VECTORS = CHANNELS / 'vectors'
SCHEMA_VERSION = '1.1'                        # 1.1 added the ROS packages of a version
FORMAT = 1
MAX_BYTES = 8 * 1024 * 1024


class Refused(Exception):
    """An index that a reader must not use. `code` is one of the codes of the README."""

    def __init__(self, code, text):
        super().__init__(text)
        self.code = code


@dataclass
class Index:
    data: dict
    key: str                                       # 'current' or 'spare'
    unreadable: list = field(default_factory=list)  # (version, package name) that need a newer DriveLink


def key_id(public):
    return hashlib.sha256(public).hexdigest()[:16]


def _envelope(data):
    """(payload text, key ID, signature) of the file's bytes."""
    if len(data) > MAX_BYTES:
        raise Refused('envelope', f'the file has more than {MAX_BYTES} bytes')
    try:
        outer = json.loads(data.decode('utf-8'))
    except (ValueError, RecursionError) as error:
        raise Refused('envelope', f'not a JSON file: {error}') from error
    if not isinstance(outer, dict) or type(outer.get('format')) is not int:  # true is an int in Python
        raise Refused('envelope', 'not a channel index')
    if outer['format'] != FORMAT:
        raise Refused('newer', f'the file has format {outer["format"]}: update DriveLink first')
    try:
        payload, signature = outer['payload'], outer['signature']
        value = base64.b64decode(signature['value'], validate=True)
        if set(outer) != {'format', 'payload', 'signature'} or set(signature) != {'key', 'value'} \
                or not isinstance(signature['key'], str) or len(value) != 64:
            raise ValueError
        return payload.encode('utf-8'), signature['key'], value
    except (KeyError, TypeError, AttributeError, ValueError, binascii.Error) as error:
        raise Refused('envelope', 'not a channel index') from error


def _signer(name, channel, keys, spare_seen):
    """(role, public key) of the channel's key with the ID `name`. The current one is no longer good when
    `spare_seen`, the ID of the spare key that the reader has seen in use, is this channel's spare."""
    own = {role: bytes.fromhex(text) for role, text in keys[channel].items() if text}
    if not own:
        raise Refused('no_key', f'there is no key for the channel {channel}')
    for role, public in own.items():
        if key_id(public) == name:
            if role == 'current' and 'spare' in own and key_id(own['spare']) == spare_seen:
                raise Refused('old_key', f'the key {name} was replaced by the spare key {spare_seen}')
            return role, public
    raise Refused('unknown_key', f'the key {name} does not belong to the channel {channel}')


def _package(entry, package):
    """What is wrong with one package of a version. None: its record needs a newer DriveLink."""
    record, downloads = package['record'], package['downloads']
    if record['schema'].split('.')[0] != package_record.SCHEMA_VERSION.split('.')[0]:
        return None
    found = package_record.schema_problems(record)
    if found:
        return None if package_record.is_later_minor(record['schema'], package_record.SCHEMA_VERSION) else found
    found = package_record.problems(record)
    if (record['version'], record['commit']) != (entry['version'], entry['commit']):
        found.append('its record is of another version or commit')
    if not record['public']['allowed']:
        found.append(f'not for a public channel: {record["public"]["reason"]}')
    if record['kind'] == 'app':
        if [{key: file[key] for key in ('name', 'size', 'sha256')} for file in record['files']] != \
                [{key: file[key] for key in ('name', 'size', 'sha256')} for file in downloads]:
            found.append('its downloads are not the files of its record')
    elif [file['name'] for file in downloads] != [f'drivelink-firmware-{record["version"]}-{record["name"]}.zip']:
        found.append('its download is not its zip')
    return found


def _ros(entry):
    """What is wrong with the ROS packages of a version: each file is `ros-<distro>-drivelink…` of this version."""
    names, debian = [file['name'] for file in entry.get('ros', [])], entry['version'].replace('-', '~')
    found = [f'{name} is not a ROS package of this version' for name in names
             if not re.fullmatch(rf'ros-[a-z]+-drivelink(-[a-z]+)*_{re.escape(debian)}~ubuntu[0-9]+\.[0-9]+_(amd64|arm64)\.deb', name)]
    return found + (['a ROS package is listed twice'] if len(set(names)) != len(names) else [])


def order(full):
    """A sort key for versions of one channel."""
    main = version.MAIN.fullmatch(full)
    return (*map(int, (main[1] if main else full).split('.')), int(main[2]) if main else 0)


def _content(data):
    """Check what the schema can't; returns the packages that need a newer DriveLink."""
    unreadable, found = [], []
    names = [entry['version'] for entry in data['versions']]
    for name in names:
        if version.channel(name) != data['channel']:
            raise Refused('content', f'{name} is not a version of the channel {data["channel"]}')
    if any(order(after) >= order(before) for before, after in itertools.pairwise(names)):
        raise Refused('content', 'the versions are not in order, newest first')
    for entry in data['versions']:
        packages = [package['record']['name'] for package in entry['packages']]
        if len(set(packages)) != len(packages):
            found.append(f'{entry["version"]}: a package is listed twice')
        found += [f'{entry["version"]}: {line}' for line in _ros(entry)]
        for package in entry['packages']:
            lines = _package(entry, package)
            if lines is None:
                unreadable.append((entry['version'], package['record']['name']))
            else:
                found += [f'{entry["version"]} {package["record"]["name"]}: {line}' for line in lines]
    if found:
        raise Refused('content', '; '.join(found))
    return unreadable


def read(data, channel, keys, last_sequence=0, spare_seen=None):
    """The index in the file's bytes, or Refused. `keys` is keys.json. What the reader remembers of the
    channel: `last_sequence` of the index it has, and `spare_seen`, the ID of a spare key it has seen in use."""
    payload, name, signature = _envelope(data)
    role, public = _signer(name, channel, keys, spare_seen)
    if not ed25519.verify(public, payload, signature):
        raise Refused('signature', 'the signature is wrong')
    # From here on the content is ours.
    try:
        content = json.loads(payload)
    except (ValueError, RecursionError) as error:
        raise Refused('schema', f'the list is not JSON: {error}') from error
    given = content.get('schema') if isinstance(content, dict) else None
    if isinstance(given, str) and given.split('.')[0] != SCHEMA_VERSION.split('.')[0]:
        raise Refused('newer', f'the list has schema {given}: update DriveLink first')
    found = json_schema.problems(content, json.loads((CHANNELS / 'index.schema.json').read_text(encoding='utf-8')),
                                 'index', later=package_record.is_later_minor(given, SCHEMA_VERSION))
    if found:
        raise Refused('schema', '; '.join(found))
    if content['channel'] != channel:
        raise Refused('channel', f'the list is of the channel {content["channel"]}, not {channel}')
    if content['sequence'] < last_sequence:
        raise Refused('sequence', f'sequence {content["sequence"]} is older than {last_sequence}')
    return Index(content, role, _content(content))


def envelope(payload, public, signature):
    """The bytes of an index file."""
    return (json.dumps({'format': FORMAT, 'payload': payload, 'signature': {
        'key': key_id(public), 'value': base64.b64encode(signature).decode('ascii')}},
        ensure_ascii=False, indent=1) + '\n').encode('utf-8')


# The test vectors. Their keys are the published ones of RFC 8032, section 7.1: they protect nothing.

SECRETS = {name: bytes.fromhex(text) for name, text in {
    'release': '9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60',
    'release spare': '4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb',
    'main': 'c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7',
    'main spare': '833fe62409237b9d62ec77587520911e9a759cec1d19755b7da901b96dca3d42',
}.items()}


def vector_keys():
    return {channel: {'current': ed25519.public_key(SECRETS[channel]).hex(),
                      'spare': ed25519.public_key(SECRETS[f'{channel} spare']).hex()}
            for channel in ('release', 'main')}


def vector_entry(full, commit):
    """A version with a firmware package and an app package, with made-up files."""
    firmware = {
        'schema': '1.0', 'kind': 'firmware', 'name': 'esp32s3', 'version': full, 'channel': version.channel(full),
        'commit': commit, 'built': '2027-01-01T12:00:00Z', 'public': {'allowed': True},
        'target': {'role': 'main', 'mcu': {'id': 1, 'name': 'esp32s3'},
                   'boards': [{'id': 1, 'name': 'esp32s3_devkit', 'title': 'ESP32-S3-DevKitC-1 (N16R8)'}],
                   'image': 'esp32s3', 'description': 'Any ESP32-S3 module with quad flash'},
        'files': [{'name': 'drivelink-app.bin', 'role': 'app', 'address': '0x00020000', 'size': 1024,
                   'sha256': 64 * 'a'}],
        'methods': ['serial_rom', 'ota'], 'needs': {'flash_mb': 4},
        'speaks': {'core': 15, 'aux_link': 4, 'diag': 4, 'app_descriptor': 2},
        'stores': {'layout': {'writes': 3, 'reads': [2, 3]}, 'instances': {'writes': 1, 'reads': [1]}}}
    setup = {'name': f'DriveLink-{full}-setup.exe', 'size': 2048, 'sha256': 64 * 'b'}
    app = {**{key: firmware[key] for key in ('schema', 'version', 'channel', 'commit', 'built', 'public')},
           'kind': 'app', 'name': 'windows-amd64', 'target': {'os': 'windows', 'arch': 'amd64'},
           'files': [{**setup, 'role': 'installer'}],
           'speaks': {'core': 15, 'agent': 4, 'aux_link': 4, 'diag': 4, 'app_descriptor': 2}}
    debs = [{'name': f'{name}_{full.replace("-", "~")}~ubuntu24.04_arm64.deb', 'size': 256, 'sha256': 64 * digit}
            for name, digit in (('drivelink-cli', 'e'), ('drivelink-agent', 'f'))]
    ubuntu = {**app, 'name': 'ubuntu24.04-arm64', 'target': {'os': 'ubuntu', 'release': '24.04', 'arch': 'arm64'},
              'files': [{**deb, 'role': 'deb'} for deb in debs]}
    base = f'https://example.com/{full.replace("+", "%2B")}/'
    package = {'name': f'drivelink-firmware-{full}-esp32s3.zip', 'size': 512, 'sha256': 64 * 'c'}
    ros = [{'name': f'ros-jazzy-{name}_{full.replace("-", "~")}~ubuntu24.04_arm64.deb', 'url': f'{base}{name}.deb', 'size': 128,
            'sha256': 64 * digit} for name, digit in (('drivelink', '1'), ('drivelink-protocol', '2'))]
    return {'version': full, 'commit': commit, 'published': '2027-01-01T13:00:00Z',
            'changelog': 'Fixes and a µ sign.\n', 'ros': ros,
            'packages': [{'record': firmware, 'downloads': [{**package, 'url': f'{base}firmware.zip'}]},
                         {'record': app, 'downloads': [{**setup, 'url': f'{base}setup.exe'}]},
                         {'record': ubuntu, 'downloads': [{**deb, 'url': f'{base}{deb["name"][:13]}.deb'}
                                                          for deb in debs]}]}


def vector_cases():
    """[(name, file bytes, what a reader must say)]."""
    main = {'schema': SCHEMA_VERSION, 'channel': 'main', 'sequence': 7, 'published': '2027-01-01T13:00:00Z',
            'versions': [vector_entry('0.3.3-main.2982+g1234567', '1234567' + 33 * '0'),
                         vector_entry('0.3.3-main.2975+g89abcde', '89abcde' + 33 * '0')]}
    release = {**main, 'channel': 'release', 'versions': [vector_entry('0.4.0', 40 * '4'),
                                                          vector_entry('0.3.3', 40 * '3')]}

    def signed(index, key):
        text = index if isinstance(index, str) else json.dumps(index, ensure_ascii=False, separators=(',', ':'))
        return envelope(text, ed25519.public_key(SECRETS[key]), ed25519.sign(SECRETS[key], text.encode('utf-8')))

    def changed(change, base=main):
        index = copy.deepcopy(base)
        change(index)
        return index

    def outer(data, **fields):
        return (json.dumps({**json.loads(data), **fields}, ensure_ascii=False, indent=1) + '\n').encode('utf-8')

    good = signed(main, 'main')
    first = main['versions'][0]['version']
    spare = key_id(ed25519.public_key(SECRETS['main spare']))

    def packages(index):
        return index['versions'][0]['packages']

    def record(index):
        return packages(index)[0]['record']

    def ros(index):
        return index['versions'][0]['ros']

    def before_ros(index):
        index.update(schema='1.0')
        for entry in index['versions']:
            del entry['ros']

    def other_commit(index, **fields):
        # The record and its version agree on a commit that the version's name contradicts.
        index['versions'][0]['commit'] = 40 * '5'
        for package in packages(index):
            package['record']['commit'] = 40 * '5'
        record(index).update(fields)
    ok = {'result': 'ok', 'key': 'current', 'unreadable': []}

    def refused(code, **fields):
        return {'result': code, **fields}
    return [(name, data, {'channel': 'main', 'last_sequence': 0, 'spare_seen': None, **expected}) for name, data, expected in [
        ('main', good, {**ok, 'last_sequence': 7}),
        ('release', signed(release, 'release'), {**ok, 'channel': 'release'}),
        ('spare-key', signed(main, 'main spare'), {**ok, 'key': 'spare'}),
        ('spare-key-again', signed(main, 'main spare'), {**ok, 'key': 'spare', 'spare_seen': spare}),
        ('other-spare-seen', good, {**ok, 'spare_seen': 16 * '0'}),
        ('old-key', good, refused('old_key', spare_seen=spare)),
        ('withdrawn', signed(changed(lambda index: index['versions'][0].update(
            withdrawn={'reason': 'Motors start at full speed.\nGo back to 0.3.2.'})), 'main'), {**ok, 'withdrawn': [first]}),
        ('later-minor', signed(changed(lambda index: (index.update(schema='1.9', mirror='x'),
                                                      record(index).update(schema='1.9', colour='blue'))), 'main'), ok),
        ('schema-1.0', signed(changed(before_ros), 'main'), ok),
        ('package-needs-newer', signed(changed(lambda index: record(index).update(schema='2.0')), 'main'),
         {**ok, 'unreadable': [[first, 'esp32s3']]}),
        ('package-new-method', signed(changed(lambda index: record(index).update(schema='1.9', methods=['can'])), 'main'),
         {**ok, 'unreadable': [[first, 'esp32s3']]}),
        ('not-json', b'<html>404</html>\n', refused('envelope')),
        ('no-signature', (json.dumps({'format': 1, 'payload': '{}'}) + '\n').encode(), refused('envelope')),
        ('key-not-text', outer(good, signature={**json.loads(good)['signature'], 'key': 7}), refused('envelope')),
        ('format-not-a-number', outer(good, format=True), refused('envelope')),
        ('later-format', outer(good, format=2), refused('newer')),
        ('later-format-other-fields', b'{"format": 2, "payload": "{}", "signatures": []}\n', refused('newer')),
        ('changed', outer(good, payload=json.loads(good)['payload'].replace('bbbb', 'bbbc', 1)), refused('signature')),
        ('unknown-key', outer(good, signature={**json.loads(good)['signature'], 'key': 16 * '0'}), refused('unknown_key')),
        ('key-of-other-channel', signed(main, 'release'), refused('unknown_key')),
        ('other-channel', signed(release, 'main'), refused('channel')),
        ('later-schema', signed(changed(lambda index: index.update(schema='2.0')), 'main'), refused('newer')),
        ('bad-schema', signed(changed(lambda index: index.pop('sequence')), 'main'), refused('schema')),
        ('old-sequence', good, refused('sequence', last_sequence=8)),
        ('wrong-order', signed(changed(lambda index: index['versions'].reverse()), 'main'), refused('content')),
        ('dev-build', signed(changed(lambda index: index['versions'][0].update(version='0.3.2')), 'main'),
         refused('content')),
        ('not-public', signed(changed(lambda index: record(index).update(
            public={'allowed': False, 'reason': 'Shared USB IDs'})), 'main'), refused('content')),
        ('package-twice', signed(changed(lambda index: packages(index).append(packages(index)[0])), 'main'),
         refused('content')),
        ('wrong-commit', signed(changed(other_commit), 'main'), refused('content')),
        ('later-minor-wrong-commit', signed(changed(lambda index: other_commit(index, schema='1.9', colour='blue')),
                                            'main'), refused('content')),
        ('wrong-name', signed(changed(lambda index: record(index)['target'].update(image='esp32s3-r8-xip')), 'main'),
         refused('content')),
        ('no-app-file', signed(changed(lambda index: record(index)['files'][0].update(role='bootloader')), 'main'),
         refused('content')),
        ('file-twice', signed(changed(lambda index: record(index)['files'].append(
            {**record(index)['files'][0], 'address': '0x00100000'})), 'main'), refused('content')),
        ('files-overlap', signed(changed(lambda index: record(index)['files'].append(
            {**record(index)['files'][0], 'name': 'other.bin', 'address': '0x000203ff'})), 'main'), refused('content')),
        ('downloads-in-other-order', signed(changed(lambda index: packages(index)[2]['downloads'].reverse()), 'main'),
         refused('content')),
        ('ros-other-version', signed(changed(lambda index: ros(index)[1].update(
            name=ros(index)[1]['name'].replace('2982', '2975'))), 'main'), refused('content')),
        ('ros-other-package', signed(changed(lambda index: ros(index)[1].update(
            name=ros(index)[1]['name'].replace('ros-jazzy-drivelink', 'ros-jazzy-rclcpp'))), 'main'), refused('content')),
        ('ros-twice', signed(changed(lambda index: ros(index).append(ros(index)[0])), 'main'), refused('content')),
        ('other-installer', signed(changed(lambda index: index['versions'][0]['packages'][1]['downloads'][0].update(
            sha256=64 * 'd')), 'main'), refused('content')),
    ]]


def vector_files():
    """{file name: bytes} of packaging/channels/vectors."""
    files, listing = {}, []
    for name, data, expected in vector_cases():
        files[f'{name}.json'] = data
        listing.append({'file': f'{name}.json', **expected})
    about = 'Each file with what a reader is given and remembers, and what it must say: ../README.md'
    files['vectors.json'] = (json.dumps({'about': about, 'keys': vector_keys(), 'cases': listing}, indent=1)
                             + '\n').encode('utf-8')
    return files


def _check(args):
    try:
        index = read(args.file.read_bytes(), args.channel, json.loads(args.keys.read_text(encoding='utf-8')),
                     args.last_sequence, args.spare_seen)
    except Refused as error:
        print(f'{args.file}: refused ({error.code}): {error}', file=sys.stderr)
        return 1
    print(f'{args.file}: {args.channel} {index.data["sequence"]}, {len(index.data["versions"])} versions, '
          f'signed with the {index.key} key')
    return 0


def _vectors(args):
    files = vector_files()
    if args.write:
        VECTORS.mkdir(parents=True, exist_ok=True)
        for stale in set(path.name for path in VECTORS.iterdir()) - set(files):
            (VECTORS / stale).unlink()
        for name, data in files.items():
            (VECTORS / name).write_bytes(data)
        return 0
    on_disk = {path.name: path.read_bytes().replace(b'\r\n', b'\n') for path in VECTORS.iterdir()}
    wrong = sorted(name for name in on_disk.keys() | files.keys() if on_disk.get(name) != files.get(name))
    for name in wrong:
        print(f'{VECTORS / name}: differs, run channel_index.py vectors --write', file=sys.stderr)
    return 1 if wrong else 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = parser.add_subparsers(dest='command', required=True)
    check = sub.add_parser('check', help='check an index as a reader does')
    check.add_argument('file', type=Path)
    check.add_argument('--channel', required=True, choices=('release', 'main'))
    check.add_argument('--keys', type=Path, default=KEYS, help='default: packaging/channels/keys.json')
    check.add_argument('--last-sequence', type=int, default=0, help='the sequence of the index a reader has')
    check.add_argument('--spare-seen', metavar='ID', help='the ID of a spare key that a reader has seen in use')
    check.set_defaults(run=_check)
    vectors = sub.add_parser('vectors', help='compare the test vectors with what this tool makes')
    vectors.add_argument('--write', action='store_true')
    vectors.set_defaults(run=_vectors)
    args = parser.parse_args(argv)
    return args.run(args)


if __name__ == '__main__':
    sys.exit(main())
