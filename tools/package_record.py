#!/usr/bin/env python3
"""The package record: what a package is and what it fits (distribution/D-23).

    python tools/package_record.py check FOLDER_OR_JSON...   # records against the schema and their files
    python tools/package_record.py versions                  # the version numbers in the code
    python tools/package_record.py header OUT                # the same as a C++ header, for a native test

The packaging tools call `firmware()` or `app()` and `write()`. The schema is
packaging/channels/package.schema.json, and packaging/channels/README.md explains the
fields. The version numbers come from the constants in the code: a constant that
isn't found is an error, and a native test compares the numbers read here with
the constants. Standard library only.
"""
import argparse
import datetime
import hashlib
import itertools
import json
import os
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))
import json_schema
import version
from package_common import Failure

SCHEMA_VERSION = '1.0'
SCHEMA = ROOT / 'packaging/channels/package.schema.json'
NAME = 'package.json'
REGISTRY = ROOT / 'hwcaps/defs/registry.yaml'

# Version -> (file, constant).
CONSTANTS = {
    'core': ('protocol/include/drivelink/protocol/core_codec.hpp', 'kVersion'),
    'diag': ('protocol/include/drivelink/protocol/diag_codec.hpp', 'kVersion'),
    'aux_link': ('protocol/include/drivelink/protocol/aux_link/frame.hpp', 'kVersion'),
    'app_descriptor': ('protocol/include/drivelink/protocol/app_descriptor.hpp', 'kAppDescriptorVersion'),
    'agent': ('host/libdrivelink/include/drivelink/agent.hpp', 'kVersion'),
    'instances': ('firmware/components/core/include/core/config_blob.hpp', 'kBlobFormat'),
    'layout': ('firmware/components/core/include/core/config_blob.hpp', 'kLayoutBlobFormat'),
    'layout_legacy': ('firmware/components/core/include/core/config_blob.hpp', 'kLegacyLayoutBlobFormat'),
}
MAIN_SPEAKS = ('core', 'aux_link', 'diag', 'app_descriptor')
AUX_SPEAKS = ('aux_link', 'app_descriptor')
APP_SPEAKS = ('core', 'agent', 'aux_link', 'diag', 'app_descriptor')


def versions(root=ROOT):
    """{version: number} read from the code."""
    found = {}
    for name, (path, constant) in CONSTANTS.items():
        text = (root / path).read_text(encoding='utf-8')
        numbers = re.findall(rf'^inline constexpr uint8_t {constant} = (\d+);', text, re.MULTILINE)
        if len(numbers) != 1:
            raise Failure(f'{path}: expected one constant {constant}, found {len(numbers)}')
        found[name] = int(numbers[0])
    return found


def header(numbers):
    lines = [f'inline constexpr unsigned k_{name} = {number};' for name, number in numbers.items()]
    return ('#pragma once\n// Written by tools/package_record.py: the version numbers it puts in a package record.\n'
            'namespace package_record_versions {\n' + '\n'.join(lines) + '\n}\n')


def _registry(section, name):
    """A permanent ID from hwcaps/defs/registry.yaml."""
    text = REGISTRY.read_text(encoding='utf-8')
    block = re.search(rf'^{section}:\n((?:  .*\n)+)', text, re.MULTILINE)
    found = re.search(rf'^  {re.escape(name)}: (\d+)$', block[1], re.MULTILINE) if block else None
    if not found:
        raise Failure(f'{REGISTRY.name}: no {name} in {section}')
    return int(found[1])


def mcu(name):
    return {'id': _registry('mcu_kinds', name), 'name': name}


def board(name):
    text = (REGISTRY.parent / f'boards/{name}.yaml').read_text(encoding='utf-8')
    title = re.search(r'^title: (.+)$', text, re.MULTILINE)
    if not title:
        raise Failure(f'{name}.yaml: no title')
    return {'id': _registry('board_ids', name), 'name': name, 'title': title[1].strip()}


def file_entry(path, role, address=None):
    data = Path(path).read_bytes()
    entry = {'name': Path(path).name, 'role': role}
    if address is not None:
        entry['address'] = f'{address:#010x}'
    return {**entry, 'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()}


def _common(kind, name, full, files, reason, numbers, speaks):
    epoch = os.environ.get('SOURCE_DATE_EPOCH')
    now = datetime.datetime.fromtimestamp(int(epoch), datetime.timezone.utc) if epoch else \
        datetime.datetime.now(datetime.timezone.utc)
    return {'schema': SCHEMA_VERSION, 'kind': kind, 'name': name, 'version': full, 'channel': version.channel(full),
            'commit': version.commit(), 'built': now.strftime('%Y-%m-%dT%H:%M:%SZ'),
            'public': {'allowed': False, 'reason': reason} if reason else {'allowed': True},
            'files': files, 'speaks': {name: numbers[name] for name in speaks}}


def firmware(full, *, image, role, mcu_name, boards, description, methods, files, needs=None, bus=None,
             not_public=None):
    """The record of a firmware package. `files` come from `file_entry`, and `not_public` says why the
    package must stay out of the public channels."""
    numbers = versions()
    record = _common('firmware', image, full, files, not_public, numbers,
                     MAIN_SPEAKS if role == 'main' else AUX_SPEAKS)
    record['target'] = {'role': role, 'mcu': mcu(mcu_name), 'boards': [board(name) for name in boards],
                        'image': image, 'description': description, **({'bus': bus} if bus else {})}
    record['methods'] = list(methods)
    if needs:
        record['needs'] = needs
    if role == 'main':
        record['stores'] = {
            'layout': {'writes': numbers['layout'], 'reads': [numbers['layout_legacy'], numbers['layout']]},
            'instances': {'writes': numbers['instances'], 'reads': [numbers['instances']]}}
    return record


def app(full, *, system, release, arch, files):
    """The record of the app's installer, or of its Debian packages for one Ubuntu release and architecture."""
    target = {'os': system, **({'release': release} if release else {}), 'arch': arch}
    record = _common('app', app_name(target), full, files, None, versions(), APP_SPEAKS)
    record['target'] = target
    return record


def write_app(out, full, paths, role, *, system, release=None, arch='amd64'):
    """Write an app's record beside its packages, as drivelink-app-<version>-<system>-<arch>.json."""
    record = app(full, system=system, release=release, arch=arch, files=[file_entry(path, role) for path in paths])
    path = Path(out) / f'drivelink-app-{full}-{record["name"]}.json'
    for stale in Path(out).glob(f'drivelink-app-*-{record["name"]}.json'):
        stale.unlink()
    write(record, path, out)
    return path


def _overlaps(files):
    spans = sorted((int(file['address'], 16), int(file['address'], 16) + file['size'], file['name'])
                   for file in files if 'address' in file and file['role'] != 'merged')
    return [f'record.files: {after[2]} overlaps {before[2]}' for before, after in itertools.pairwise(spans)
            if after[0] < before[1]]


def is_later_minor(given, own):
    """Whether a schema version is a later minor one of our major version: it may have fields we don't know."""
    found = re.fullmatch(r'(\d+)\.(\d+)', given) if isinstance(given, str) else None
    major, minor = own.split('.')
    return bool(found) and found[1] == major and int(found[2]) > int(minor)


def schema_problems(record):
    """What doesn't fit the schema. Of a later minor version, fields that we don't know are no problem."""
    return json_schema.problems(record, json.loads(SCHEMA.read_text(encoding='utf-8')),
                                later=is_later_minor(record.get('schema'), SCHEMA_VERSION))


def app_name(target):
    return '-'.join(filter(None, [f'{target["os"]}{target.get("release", "")}', target['arch']]))


def _contradictions(record):
    """What the schema can't say. packaging/channels/README.md lists these for other readers."""
    found = []
    if record['kind'] == 'app':
        if record['name'] != app_name(record['target']):
            found.append(f'record.name: {record["name"]} is not {app_name(record["target"])}')
    else:
        if record['name'] != record['target']['image']:
            found.append(f'record.name: {record["name"]} is not the image {record["target"]["image"]}')
        if 'app' not in [file['role'] for file in record['files']]:
            found.append('record.files: no app')
    full = record['version']
    if record['channel'] != version.channel(full):
        found.append(f'record.channel: {full} is a {version.channel(full)} version, not {record["channel"]}')
    sha = re.search(r'\+g([0-9a-f]{7,})', full)
    if sha and not record['commit'].startswith(sha[1]):
        found.append(f'record.commit: {record["commit"]} is not the commit in {full}')
    names = [file['name'] for file in record['files']]
    found += [f'record.files: {name} is listed twice' for name in sorted({n for n in names if names.count(n) > 1})]
    return found + _overlaps(record['files'])


def problems(record, folder=None):
    """What is wrong with a record, as readable lines. With a folder, its files are checked too."""
    found = schema_problems(record)
    if found:
        return found
    found = _contradictions(record)
    if folder is not None:
        for file in record['files']:
            path = Path(folder) / file['name']
            if not path.is_file():
                found.append(f'{file["name"]}: missing')
            elif (path.stat().st_size, hashlib.sha256(path.read_bytes()).hexdigest()) != (file['size'], file['sha256']):
                found.append(f'{file["name"]}: size or SHA-256 differs from the record')
    return found


def write(record, path, folder):
    """Check the record with its files in `folder`, then write it."""
    found = problems(record, folder)
    if found:
        raise Failure('the package record is wrong:\n  ' + '\n  '.join(found))
    Path(path).write_text(json.dumps(record, indent=2, ensure_ascii=False) + '\n', encoding='utf-8', newline='\n')


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = parser.add_subparsers(dest='command', required=True)
    sub.add_parser('check', help='check records and the files they list').add_argument('paths', nargs='+', type=Path)
    sub.add_parser('versions', help='print the version numbers in the code as JSON')
    sub.add_parser('header', help='write them as a C++ header').add_argument('out', type=Path)
    args = parser.parse_args(argv)
    try:
        if args.command == 'versions':
            print(json.dumps(versions(), indent=2))
        elif args.command == 'header':
            args.out.write_text(header(versions()), encoding='utf-8')
        else:
            bad = 0
            for path in args.paths:
                path = path / NAME if path.is_dir() else path
                found = problems(json.loads(path.read_text(encoding='utf-8')), path.parent)
                bad += bool(found)
                print('\n'.join(f'{path}: {line}' for line in found) if found else f'{path}: ok')
            return 1 if bad else 0
    except (Failure, OSError, ValueError) as error:
        print(f'package_record: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
