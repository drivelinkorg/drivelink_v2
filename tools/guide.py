#!/usr/bin/env python3
"""Prepare, build, check, serve, zip or combine the Astro DriveLink guide with the signed apt tree."""
from __future__ import annotations

import argparse
import hashlib
import html
from html.parser import HTMLParser
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time
import zipfile
from urllib.parse import quote, unquote, urljoin, urlsplit

import decisions
import s3_images
import version


ROOT = Path(__file__).resolve().parents[1]
GUIDE = ROOT / 'guide'
OUT = ROOT / 'build/guide'
PROJECT = 'https://github.com/drivelinkorg/drivelink_v2'
BASE = '/drivelink_v2/'
PAGES_URL = 'https://drivelinkorg.github.io' + BASE.rstrip('/')
KEY = 'drivelink-archive-keyring.asc'
FINGERPRINT = ROOT / 'packaging/apt/FINGERPRINT'
APT_PATHS = {'dists', 'pool', KEY}
MERGED = 'drivelink-merged.bin'
# The last release with one firmware zip and the 16 MB table; each later
# release has a zip per ESP32-S3 image (tools/s3_images.py) on the 4 MB table.
LAST_SINGLE_IMAGE_RELEASE = (0, 3, 2)
SINGLE_IMAGE_SETTINGS = {'flash_mode': 'dio', 'flash_size': '16MB', 'flash_freq': '80m'}
IMAGE_SETTINGS = {'flash_mode': 'dio', 'flash_size': '4MB', 'flash_freq': '80m'}
# The web flasher installs the generic image: it runs on any supported board.
FLASHER_IMAGE = s3_images.name('generic')
FIGURES = {
    'connect': ('The Connect page has separate Serial, TCP (vdev) and Agent (remote) tabs.',
                'Connect to your controller with the DriveLink desktop app.'),
    'device': ('The Device page lists the controller status and firmware version.',
               'See the controller’s status and firmware version in the app.'),
    'device-settings': ('Device settings lists the limits with a pending limits.loops change, Current 4 to Pending 6, after reboot.',
                        'A staged capacity limit waits for Save and reboot. The row still shows the running value.'),
    'layout-add-instance': ('The Add instance dialog lists module types and their compatible loops.',
                            'Choose a module type and the loop it will run on.'),
    'layout-review': ('The Layout review lists staged changes with their old and new values.',
                      'Review pending changes before saving and rebooting.'),
    'layout-auto-assign': ('The Auto-assign hardware dialog lists proposed pin and unit assignments with their old and new values and an unverified auxiliary board warning.',
                           'Review proposed pin and unit assignments before staging them.'),
    'layout-assign-all-review': ('The Auto-assign all dialog lists the proposed pin and unit changes of several instances, grouped by instance.',
                                 'One review covers every instance that was planned together.'),
    'monitor-command-disarmed': ('The Manual command card shows duty_sp and velocity_sp while disarmed.',
                                 'Set up the duty input while disarmed. The example uses a simulated drive.'),
    'monitor': ('The Monitor plots show live traces beside the signal list and Manual command card.',
                'Monitor plots and manual commands on a simulated drive.'),
    'tune': ('The Tune page shows step traces with the target and measured velocity.',
             'Compare step runs on the same plot.'),
    'tune-identify': ('Plant identification shows a fitted response and suggested PI gains.',
                      'A simulated response and its fit. Use the duty you verified on your own bench.'),
    'layout-calibration-applied': ('The Calibration tab shows four levels at 3 and the sensor orientation.',
                                   'A simulated IMU with four calibration levels at 3.'),
    'update-confirmed': ('The firmware update dialog shows Confirmed after reconnecting.',
                         'The example virtual device has booted and confirmed its new image.'),
    'aux-controllers': ('The Aux page lists two aux controllers and shows the settings, board, channels and live status of the selected one.',
                        'Two simulated aux controllers on one bus.'),
    'aux-update-writing': ('The aux update dialog shows the write step in progress for the selected aux.',
                           'Writing new firmware to a simulated aux. ARM is refused until the update ends.'),
    'remote-agent-found': ('The Agent tab lists an agent found on the local network.',
                           'Select a discovered agent to fill in its address.'),
    'remote-agent': ('The Agent tab lists the available devices and their connection state.',
                     'Choose an online device from the agent’s list.'),
    'remote-monitor-observer': ('Monitor shows live data while ROS holds the control lease.',
                                'You can watch the device while another client controls it.'),
    'remote-take-ros': ('The Take lease confirmation identifies ROS as the current holder.',
                        'A takeover stops the current holder. Confirm only when it is safe to stop.'),
}


# Handbook pages (guide/src/content/docs/handbook/): each declares its kind and the
# repository paths it describes (handbook/D-40). guide/src/content.config.ts uses this list.
HANDBOOK = 'handbook'
HANDBOOK_KINDS = ('overview', 'explanation', 'subsystem', 'reference', 'decision')
HANDBOOK_LANDING = {'index.md', 'index.mdx'}  # the only page that may omit sources:
# Agent rules files beside the pages, which are no pages themselves (handbook/D-45);
# guide/src/content.config.ts leaves out the same names.
RULES_FILES = {'CLAUDE.md', 'AGENTS.md'}


class GuideError(ValueError):
    pass


def read(path):
    return path.read_text(encoding='utf-8')


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding='utf-8', newline='\n')


def page_files(folder):
    """The Markdown and MDX pages below `folder`, sorted, without the agent rules files."""
    return [path for path in sorted(folder.rglob('*'))
            if path.is_file() and path.suffix.lower() in {'.md', '.mdx'} and path.name not in RULES_FILES]


def doc_slugs(docs_dir=None):
    """Return the sorted URL slugs derived from Astro content docs under guide/src/content/docs."""
    root = Path(docs_dir) if docs_dir is not None else GUIDE / 'src/content/docs'
    if not root.is_dir():
        raise GuideError(f'docs directory is missing: {root}')
    slugs = []
    for path in page_files(root):
        rel = path.relative_to(root).with_suffix('').as_posix()
        if rel == 'index':
            slug = ''
        elif rel.endswith('/index'):
            slug = rel[:-len('/index')]
        else:
            slug = rel
        slugs.append(slug)
    if slugs.count('') != 1 or len(set(slugs)) != len(slugs):
        raise GuideError('guide content must have one home page and unique paths')
    if any(slug and not re.fullmatch(r'[a-z0-9]+(?:[-/][a-z0-9]+)*', slug) for slug in slugs):
        raise GuideError('guide content contains an invalid page path')
    return sorted(slugs)


def fingerprint(text):
    value = ''.join(text.split()).upper()
    if not re.fullmatch(r'[0-9A-F]{40}', value):
        raise GuideError('apt fingerprint must contain 40 hexadecimal digits')
    return ' '.join(value[index:index+4] for index in range(0, len(value), 4))


def asset_url(name, release):
    # GitHub Release normalizes the tilde in Debian asset names to a dot.
    # SHA256SUMS and the apt pool use the original name.
    return f'{PROJECT}/releases/download/v{release}/{quote(name.replace("~", "."))}'


def asset_entries(release):
    names = {
        'windows': (f'DriveLink-{release}-setup.exe', 'Download the Windows installer'),
        'gui_amd64': (f'drivelink_{release}~ubuntu26.04_amd64.deb', 'Download the amd64 package'),
        'gui_arm64': (f'drivelink_{release}~ubuntu26.04_arm64.deb', 'Download the arm64 package'),
        'cli_amd64': (f'drivelink-cli_{release}~ubuntu26.04_amd64.deb', 'Download the amd64 dependency'),
        'cli_arm64': (f'drivelink-cli_{release}~ubuntu26.04_arm64.deb', 'Download the arm64 dependency'),
        'checksums': ('SHA256SUMS', 'Download SHA256SUMS'),
    }
    return {
        key: {'filename': name, 'label': label, 'url': asset_url(name, release)}
        for key, (name, label) in names.items()
    }


def has_image_zips(release):
    """Whether release `release` publishes one firmware zip per ESP32-S3 image."""
    return tuple(int(part) for part in release.split('.')) > LAST_SINGLE_IMAGE_RELEASE


def firmware_entries(release):
    """The firmware zips of release `release`, the release the guide's download links name.

    From the first release after LAST_SINGLE_IMAGE_RELEASE: one zip per image,
    generic first, all with the 4 MB settings. Up to it: the single zip and the
    16 MB settings, and the guide says the images are not released yet.
    """
    image_descriptions = {s3_images.name(image): s3_images.DESCRIPTIONS[image] for image in s3_images.IMAGES}
    if not has_image_zips(release):
        name = f'drivelink-firmware-{release}.zip'
        packages = [{'image': None, 'filename': name, 'label': 'Download the firmware zip',
                     'url': asset_url(name, release)}]
        return {'images': False, 'release': release, 'flashSize': '16 MB', 'packages': packages,
                'imageDescriptions': image_descriptions}
    packages = []
    for image in s3_images.IMAGES:
        image_name = s3_images.name(image)
        name = f'drivelink-firmware-{release}-{image_name}.zip'
        packages.append({'image': image_name, 'filename': name, 'label': f'Download {image_name}',
                         'url': asset_url(name, release)})
    return {'images': True, 'release': release, 'flashSize': '4 MB', 'packages': packages,
            'imageDescriptions': image_descriptions}


def firmware_info(folder, release, strict):
    if folder is None:
        if strict:
            raise GuideError('a release build needs the firmware package')
        return None
    info = json.loads(read(folder / 'flash_args.json'))
    settings = info['flash_settings']
    package_version = info['version']
    between = package_version.startswith((release + '+g', version.next_patch(release) + '-main.'))
    if package_version != release and (strict or not between):
        raise GuideError(f'firmware version {package_version} does not match {release}')
    if (info['chip'] != 'esp32s3' or info['merged'] != {'offset': '0x0', 'file': MERGED}
            or not (folder / MERGED).is_file() or (folder / MERGED).stat().st_size == 0):
        raise GuideError('the firmware package needs a merged ESP32-S3 image at offset 0')
    if info.get('image') != FLASHER_IMAGE:
        raise GuideError(f'the web flasher needs the {FLASHER_IMAGE} image package, '
                         f'not {info.get("image")}')
    for key, permitted in [('flash_mode', r'qio|qout|dio|dout'),
                           ('flash_size', r'4MB'), ('flash_freq', r'(20|26|40|80)m')]:
        if not re.fullmatch(permitted, settings[key]):
            raise GuideError(f'unexpected firmware setting {key}: {settings[key]}')
    return info


def esptool_settings(release, info):
    """The esptool flags for the zips the guide links: the package's when it is
    one of those images, otherwise the settings that release was built with."""
    if not has_image_zips(release):
        return SINGLE_IMAGE_SETTINGS
    if info and info.get('flash_settings'):
        return info['flash_settings']
    return IMAGE_SETTINGS


def esptool_command(settings):
    flags = ' '.join(f'--{key} {settings[key]}' for key in ('flash_mode', 'flash_size', 'flash_freq'))
    return f'-m esptool --chip esp32s3 -p PORT -b 921600 write_flash {flags} 0x0 {MERGED}'


def png_size(path):
    with path.open('rb') as stream:
        header = stream.read(24)
    if header[:16] != b'\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR':
        raise GuideError(f'not a PNG: {path}')
    return int.from_bytes(header[16:20], 'big'), int.from_bytes(header[20:24], 'big')


def load_protocol_defs():
    sys.path.insert(0, str(ROOT / 'tools/gen'))
    try:
        import descriptor_hash
        import emit_docs
        import model
    finally:
        sys.path.pop(0)
    try:
        defs = model.load_defs(ROOT / 'protocol/defs')
    except model.SpecError as exc:
        raise GuideError(f'protocol reference: {exc}') from exc
    return defs, descriptor_hash.descriptor_hash(defs), emit_docs


def protocol_data():
    defs, hash_value, emit_docs = load_protocol_defs()
    reg = defs['registry']
    source_ids = {s['name']: s['id'] for s in defs['diag']['sources']}

    types = []
    for spec in defs['types']:
        live = [i for i in spec['items'] if not i['retired']]
        retired = [
            {'id': i['id'], 'idHex': f"0x{i['id']:04X}", 'name': i['name']}
            for i in spec['items'] if i['retired']
        ]

        def serialize_items(kind, live=live):
            rows = []
            for item in live:
                if item['kind'] != kind:
                    continue
                vtype = item['type']
                if item['values']:
                    vtype = 'enum (' + ', '.join(f"{v['name']}={v['value']}" for v in item['values']) + ')'
                flags = list(item['flags'])
                if item['ref']:
                    flags.append(f"ref:{item['ref']}")
                rows.append({
                    'id': item['id'],
                    'idHex': f"0x{item['id']:04X}",
                    'name': item['name'],
                    'type': item['type'],
                    'typeDisplay': vtype,
                    'unit': item['unit'],
                    'range': emit_docs.range_text(item),
                    'default': emit_docs.value_text(item, 'default'),
                    'flags': flags,
                    'ref': item['ref'],
                    'values': item['values'],
                    'description': item['description'],
                })
            return rows

        actions = [
            {
                'id': item['id'],
                'idHex': f"0x{item['id']:04X}",
                'name': item['name'],
                'runsIn': item['runs_in'],
                'args': item['args'],
                'argsDisplay': emit_docs.arg_list(item['args']),
                'results': item['results'],
                'resultsDisplay': emit_docs.arg_list(item['results']),
                'blob': item['blob'],
                'description': item['description'],
            }
            for item in live if item['kind'] == 'action'
        ]

        types.append({
            'type': spec['type'],
            'ns': spec['ns'],
            'typeId': spec['type_id'],
            'typeIdHex': f"0x{spec['type_id']:02X}",
            'loops': spec['loops'],
            'description': spec['description'],
            'params': serialize_items('param'),
            'signals': serialize_items('signal'),
            'inputs': serialize_items('input'),
            'actions': actions,
            'retired': retired,
        })

    enums = reg['wire_enums']
    results = [{'code': value, 'name': name} for name, value in enums['Result'].items()]
    details = [{'code': value, 'name': name} for name, value in enums['Detail'].items()]
    diagnostics = [
        {
            'source': c['source'],
            'sourceId': source_ids[c['source']],
            'sourceIdHex': f"0x{source_ids[c['source']]:02X}",
            'code': c['code'],
            'codeHex': f"0x{c['code']:04X}",
            'name': c['name'],
            'severity': c['severity'],
            'kind': c['kind'],
            'clears': c['clears'],
            'blocksArm': c['blocks_arm'],
            'disarms': c['disarms'],
            'retired': c['retired'],
            'arg0': '-' if c['arg0'] is None else c['arg0'],
            'arg1': '-' if c['arg1'] is None else c['arg1'],
            'description': c['description'],
        }
        for c in defs['diag']['codes']
    ]
    msg_types = [
        {
            'value': m['value'],
            'valueHex': f"0x{m['value']:02X}",
            'name': m['name'],
            'class': m['class'],
            'direction': emit_docs.DIRECTION_TEXT[m['direction']],
            'description': m['description'],
        }
        for m in reg['msg_types']
    ]
    channel_ranges = [
        {
            'name': r['name'],
            'symbol': r['symbol'],
            'first': r['first'],
            'firstHex': f"0x{r['first']:02X}",
            'last': r['last'],
            'lastHex': f"0x{r['last']:02X}",
            'usableCount': r['usable_count'],
            'direction': emit_docs.DIRECTION_TEXT[r['direction']],
            'description': r['description'],
        }
        for r in reg['channel_ranges']
    ]
    return {
        'descriptorHash': f'0x{hash_value:08X}',
        'systemTypeId': f"0x{reg['system_type_id']:02X}",
        'loopTypeId': f"0x{reg['loop_type_id']:02X}",
        'msgTypes': msg_types,
        'channelRanges': channel_ranges,
        'results': results,
        'details': details,
        'diagnostics': diagnostics,
        'types': types,
    }


def sync_public_vendor(public_dir):
    """Sync local esp-web-tools scripts and third-party license notices into guide/public."""
    resources = ROOT / 'host/gui/resources'
    vendor = GUIDE / 'vendor/esp-web-tools'

    esp_dst = public_dir / 'esp-web-tools'
    if esp_dst.exists():
        shutil.rmtree(esp_dst)
    esp_dst.mkdir(parents=True, exist_ok=True)
    for path in sorted(vendor.glob('*.js')):
        shutil.copyfile(path, esp_dst / path.name)

    notices = public_dir / 'third-party'
    if notices.exists():
        shutil.rmtree(notices)
    notices.mkdir(parents=True, exist_ok=True)
    for source, name in [
        (resources / 'fonts/Inter-OFL.txt', 'Inter-OFL.txt'),
        (resources / 'fonts/JetBrainsMono-OFL.txt', 'JetBrainsMono-OFL.txt'),
        (resources / 'icons/LICENSE', 'Lucide-LICENSE.txt'),
        (vendor / 'LICENSE', 'ESP-Web-Tools-LICENSE.txt'),
        (GUIDE / 'vendor/NOTICES.md', 'NOTICES.md'),
    ]:
        shutil.copyfile(source, notices / name)
    for license_file in sorted((GUIDE / 'vendor/licenses').glob('*.txt')):
        shutil.copyfile(license_file, notices / license_file.name)
    links = ''.join(f'<li><a href="{quote(file.name)}">{html.escape(file.name)}</a></li>'
                    for file in sorted(notices.iterdir()))
    write(notices / 'index.html',
          '<!doctype html><html lang="en"><meta charset="utf-8"><title>Third-party notices</title>'
          '<style>li{line-height:2}</style>'
          f'<body><main><h1>Third-party notices</h1><ul>{links}</ul></main></body></html>\n')


def published_firmware_info(published):
    """Read a previously published flash/manifest.json + merged image from a gh-pages snapshot."""
    flash_dir = Path(published) / 'flash'
    manifest_path = flash_dir / 'manifest.json'
    merged_path = flash_dir / MERGED
    if not manifest_path.is_file() or not merged_path.is_file() or merged_path.stat().st_size == 0:
        return None, None
    try:
        manifest = json.loads(read(manifest_path))
    except (OSError, json.JSONDecodeError) as exc:
        raise GuideError(f'invalid published flash manifest: {exc}') from exc
    ver = manifest.get('version')
    if not isinstance(ver, str) or not ver.strip() or manifest.get('builds') != flash_manifest(ver)['builds']:
        raise GuideError('published flash manifest does not match expected ESP32-S3 merged layout')
    ver = ver.strip()
    base = ver.split('+', 1)[0]
    image = FLASHER_IMAGE if version.SEMVER.match(base) and has_image_zips(base) else None
    return flash_dir, {'version': ver, 'flash_settings': None, 'image': image}


def flash_manifest(ver, image=True):
    """What the web flasher installs. Without an image it says that the board isn't supported."""
    return {
        'name': 'DriveLink',
        'version': ver,
        'new_install_prompt_erase': False,
        'builds': [{'chipFamily': 'ESP32-S3', 'parts': [{'path': MERGED, 'offset': 0}]}] if image else [],
    }


def stage_public_firmware(public_dir, folder, info):
    """Stage or clear guide/public/flash/ for Astro's WebFlasher component."""
    flash_dir = public_dir / 'flash'
    if flash_dir.exists():
        shutil.rmtree(flash_dir)
    if info is None:
        return {
            'available': False,
            'version': None,
            'manifestUrl': f'{BASE}flash/manifest.json',
            'scriptUrl': f'{BASE}esp-web-tools/install-button.js',
        }
    flash_dir.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(folder / MERGED, flash_dir / MERGED)
    write(flash_dir / 'manifest.json', json.dumps(flash_manifest(info['version']), indent=2) + '\n')
    return {
        'available': True,
        'version': info['version'],
        # None for a published release from before the per-image zips.
        'image': info.get('image'),
        'manifestUrl': f'{BASE}flash/manifest.json',
        'scriptUrl': f'{BASE}esp-web-tools/install-button.js',
    }


def published_screenshots_dir(published):
    """Locate a published screenshot directory (Astro images/screenshots or legacy assets/screenshots)."""
    root = Path(published)
    for rel in ('images/screenshots', 'assets/screenshots'):
        candidate = root / rel
        if candidate.is_dir():
            return candidate
    return None


def stage_public_screenshots(public_dir, shots, strict, published=None):
    """Validate and stage light/dark 1920x1080 GUI screenshots into guide/public/images/screenshots/."""
    scenarios = json.loads(read(GUIDE / 'screenshots.json'))
    if set(scenarios) != set(FIGURES) or len(scenarios) != len(FIGURES):
        raise GuideError('each listed screenshot needs one guide figure')

    target_dir = public_dir / 'images/screenshots'
    if target_dir.exists():
        shutil.rmtree(target_dir)

    if shots is None and strict:
        raise GuideError('a release build needs the guide screenshots')

    published_dir = published_screenshots_dir(published) if shots is None and published is not None else None

    entries = {}
    for scenario in scenarios:
        alt, caption = FIGURES[scenario]
        light_name = f'{scenario}-light.png'
        dark_name = f'{scenario}-dark.png'
        available = False
        if shots is not None:
            target_dir.mkdir(parents=True, exist_ok=True)
            for theme, filename in (('light', light_name), ('dark', dark_name)):
                items = [path for path in (shots / scenario).glob('*.png')
                         if theme in path.stem.lower() and png_size(path) == (1920, 1080)]
                if len(items) != 1:
                    raise GuideError(f'{scenario} needs exactly one {theme} 1920×1080 screenshot')
                shutil.copyfile(items[0], target_dir / filename)
            available = True
        elif published_dir is not None:
            light_src = published_dir / light_name
            dark_src = published_dir / dark_name
            if (light_src.is_file() and dark_src.is_file()
                    and png_size(light_src) == (1920, 1080)
                    and png_size(dark_src) == (1920, 1080)):
                target_dir.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(light_src, target_dir / light_name)
                shutil.copyfile(dark_src, target_dir / dark_name)
                available = True
        entries[scenario] = {
            'alt': alt,
            'caption': caption,
            'available': available,
            'lightUrl': f'{BASE}images/screenshots/{light_name}',
            'darkUrl': f'{BASE}images/screenshots/{dark_name}',
        }
    return entries


def prepare_astro(args, *, public_dir=None, output=None):
    """Generate guide/src/data/generated.json and sync static vendor/firmware/screenshot inputs."""
    from handbook import reference as handbook_reference

    release = version.base()
    published = getattr(args, 'from_published', None)
    if args.release and published is not None:
        raise GuideError('release builds cannot reuse published assets')

    apt_url = args.apt_url.rstrip('/')
    if args.release and apt_url != PAGES_URL:
        raise GuideError('release builds must use the public apt URL')
    if not re.fullmatch(r'(?:https://[A-Za-z0-9_./:-]+|http://localhost(?::\d+)?/[A-Za-z0-9_./-]+)', apt_url):
        raise GuideError('apt URL must use HTTPS or http://localhost')

    public_fingerprint = fingerprint(read(FINGERPRINT))
    key_fingerprint = fingerprint(args.fingerprint or public_fingerprint)
    if args.release and key_fingerprint != public_fingerprint:
        raise GuideError('release builds must use the committed apt fingerprint')

    firmware_dir = args.firmware
    info = firmware_info(firmware_dir, release, args.release)
    if info is None and published is not None:
        firmware_dir, info = published_firmware_info(published)
    settings = esptool_settings(release, info)

    try:
        reference = handbook_reference.sections(ROOT)
    except handbook_reference.ReferenceError as exc:
        raise GuideError(f'handbook reference: {exc}') from exc

    target_public = Path(public_dir) if public_dir is not None else GUIDE / 'public'
    sync_public_vendor(target_public)
    flasher = stage_public_firmware(target_public, firmware_dir, info)
    screenshots = stage_public_screenshots(target_public, args.screenshots, args.release, published=published)

    data = {
        'version': release,
        'releaseMode': bool(args.release),
        'projectUrl': PROJECT,
        'releaseUrl': f'{PROJECT}/releases/tag/v{release}',
        'basePath': BASE.rstrip('/'),
        'aptUrl': apt_url,
        'fingerprint': key_fingerprint,
        'fingerprintIsOfficial': key_fingerprint == public_fingerprint,
        'fingerprintUrl': f'{PROJECT}/blob/v{release}/packaging/apt/FINGERPRINT',
        'assets': asset_entries(release),
        'firmware': firmware_entries(release),
        'esptool': {
            'command': esptool_command(settings),
            'flashMode': settings['flash_mode'],
            'flashSize': settings['flash_size'],
            'flashFreq': settings['flash_freq'],
            'mergedFile': MERGED,
        },
        'flasher': flasher,
        'screenshots': screenshots,
        'protocol': protocol_data(),
        **reference,
        # Every decision log's rows with their status and citing files, and each initiative's
        # phase table from its status.md (handbook/D-36).
        'decisions': decisions.site_decisions(),
        'initiatives': decisions.site_initiatives(),
    }
    target_output = Path(output) if output is not None else GUIDE / 'src/data/generated.json'
    write(target_output, json.dumps(data, indent=2, ensure_ascii=False) + '\n')
    return target_output


def front_matter(path):
    """The YAML front matter of a Markdown or MDX page, as a dict."""
    return parse_front_matter(read(path))


def parse_front_matter(text):
    """The YAML front matter at the top of a page's text, as a dict."""
    import yaml

    lines = text.lstrip('\ufeff').splitlines()
    if not lines or lines[0].strip() != '---':
        raise GuideError('no front matter')
    try:
        end = next(index for index, line in enumerate(lines[1:], 1) if line.strip() == '---')
    except StopIteration:
        raise GuideError('front matter is not closed with ---') from None
    try:
        data = yaml.safe_load('\n'.join(lines[1:end])) or {}
    except yaml.YAMLError as error:
        raise GuideError(f'front matter is not YAML: {error}') from None
    if not isinstance(data, dict):
        raise GuideError('front matter is not a mapping')
    return data


def tracked_paths(root=ROOT):
    """Every file git tracks under `root`, as repository-relative POSIX paths."""
    try:
        done = subprocess.run(['git', 'ls-files', '-z'], cwd=root, capture_output=True, check=True)
    except (OSError, subprocess.CalledProcessError) as error:
        raise GuideError(f'cannot list the tracked files for the handbook sources: {error}') from None
    return {name for name in done.stdout.decode('utf-8').split('\0') if name}


def source_problem(source, tracked):
    """Why `source` is not a tracked file or directory of the repository, or None."""
    if not isinstance(source, str) or not source.strip():
        return f'{source!r} is not a repository path'
    path = source.strip().rstrip('/')
    if (path.startswith('/') or '\\' in path or re.match(r'^[A-Za-z]:', path)
            or any(part in {'', '.', '..'} for part in path.split('/'))):
        return f'{source!r} is not a repository-relative path'
    if path in tracked or any(name.startswith(path + '/') for name in tracked):
        return None
    return f'{source} is not a tracked file or directory'


def check_handbook_pages(docs_dir=None, tracked=None):
    """Every handbook page has kind: from HANDBOOK_KINDS and a non-empty sources: list of
    tracked repository paths; only the landing page may omit sources: (handbook/D-40).
    Passes when there is no handbook folder."""
    root = Path(docs_dir) if docs_dir is not None else GUIDE / 'src/content/docs'
    folder = root / HANDBOOK
    if not folder.is_dir():
        return
    pages = page_files(folder)
    if tracked is None:
        tracked = tracked_paths()
    problems = []
    for page in pages:
        name = page.relative_to(root).as_posix()
        try:
            data = front_matter(page)
        except GuideError as error:
            problems.append(f'{name}: {error}')
            continue
        kind = data.get('kind')
        if kind not in HANDBOOK_KINDS:
            problems.append(f'{name}: kind: must be one of {", ".join(HANDBOOK_KINDS)}, not {kind!r}')
        landing = page.parent == folder and page.name in HANDBOOK_LANDING
        if 'sources' not in data:
            if not landing:
                problems.append(f'{name}: sources: is missing (the repository paths the page describes)')
            continue
        sources = data['sources']
        if not isinstance(sources, list) or not sources:
            problems.append(f'{name}: sources: must be a non-empty list of repository paths')
            continue
        problems.extend(f'{name}: sources: {problem}' for problem in
                        (source_problem(source, tracked) for source in sources) if problem)
    if problems:
        raise GuideError('handbook pages:\n' + '\n'.join(problems))


def build_site(out, args):
    """Build and audit Astro output using a separate snapshot for the build."""
    npm = shutil.which('npm')
    if not npm:
        raise GuideError('npm is not on PATH; install Node.js 22.23.4 or a later 22.x to build the guide')
    if not (GUIDE / 'node_modules').is_dir():
        raise GuideError('guide dependencies are not installed; run: python tools/dev.py guide setup')
    check_handbook_pages()

    build_root = OUT.parent
    build_root.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='guide-data-', dir=build_root) as staging:
        data = prepare_astro(args, output=Path(staging) / 'generated.json')
        env = dict(os.environ, ASTRO_TELEMETRY_DISABLED='1', DRIVELINK_GUIDE_BUILD_DATA=data.as_posix())
        subprocess.run([npm, 'run', 'build'], cwd=GUIDE, env=env, check=True)

    dist = (GUIDE / 'dist').resolve()
    if not dist.is_dir():
        raise GuideError(f'Astro build did not produce {dist}')

    target = Path(out).resolve()
    if target == dist:
        check_site(dist)
        return dist

    target.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='guide-', dir=target.parent) as staging:
        ready = Path(staging) / 'site'
        shutil.copytree(dist, ready)
        check_site(ready)
        if target.is_symlink():
            raise GuideError(f'refusing symlink at {target}')
        if target.exists():
            if not (target / 'pagefind/pagefind-entry.json').is_file():
                raise GuideError(f'refusing to replace non-guide directory {target}')
            shutil.rmtree(target)
        ready.rename(target)
    return target


class Page(HTMLParser):
    def __init__(self, path):
        super().__init__(convert_charrefs=True)
        self.ids = set()
        self.links = []
        self.problems = []
        self.feed(read(path))
        self.close()

    def handle_starttag(self, tag, attributes):
        attr = dict(attributes)
        if 'id' in attr:
            ident = attr['id']
            if ident in self.ids:
                self.problems.append(f'duplicate id {ident}')
            self.ids.add(ident)
        if tag == 'img' and attr.get('alt') is None:
            self.problems.append('image is missing alt text')
        if tag in {'base', 'iframe', 'object', 'embed'}:
            self.problems.append(f'unsupported tag <{tag}>')
        if tag == 'a' and attr.get('href'):
            self.links.append((attr['href'], False))
        if tag == 'link' and attr.get('href'):
            rel = {token.lower() for token in (attr.get('rel') or '').split()}
            if 'canonical' in rel:
                if not attr['href'].startswith(PAGES_URL):
                    self.problems.append(f'unexpected canonical link {attr["href"]}')
            else:
                self.links.append((attr['href'], True))
        for name in ('src', 'manifest', 'poster'):
            if attr.get(name):
                self.links.append((attr[name], True))
        if tag == 'pagefind-config' and attr.get('bundle-path'):
            self.links.append((urljoin(attr['bundle-path'], 'pagefind-entry.json'), True))
        for part in (attr.get('srcset') or '').split(','):
            if part.strip():
                self.links.append((part.split()[0], True))


class DiagramAudit(HTMLParser):
    """The <svg> elements a screen reader meets in a page's <main>: not aria-hidden and not
    inside another <svg>. Each records whether it has role="img", a title (<title>,
    aria-label or aria-labelledby) and a description (<desc> or aria-describedby)."""

    VOID = {'area', 'base', 'br', 'col', 'embed', 'hr', 'img', 'input', 'link', 'meta', 'source', 'track', 'wbr'}

    def __init__(self, path):
        super().__init__(convert_charrefs=True)
        self.stack = []  # [tag, hidden, in_main, in_svg, record or None]
        self.svgs = []
        self.ids = set()
        self.text_of = None  # [record, 'title' or 'desc', text] while inside a direct child
        self.feed(read(path))
        self.close()

    def handle_starttag(self, tag, attributes):
        attr = {name: value or '' for name, value in attributes}
        if attr.get('id'):
            self.ids.add(attr['id'])
        parent = self.stack[-1] if self.stack else [None, False, False, False, None]
        hidden = parent[1] or attr.get('aria-hidden', '').strip().lower() == 'true'
        in_main = parent[2] or tag == 'main'
        record = None
        if tag == 'svg' and in_main and not hidden and not parent[3]:
            record = {'line': self.getpos()[0], 'role': attr.get('role', '').strip(),
                      'aria-label': attr.get('aria-label', '').strip(),
                      'aria-labelledby': attr.get('aria-labelledby', '').split(),
                      'aria-describedby': attr.get('aria-describedby', '').split(),
                      'title': False, 'desc': False}
            self.svgs.append(record)
        if parent[4] is not None and tag in {'title', 'desc'}:
            self.text_of = [parent[4], tag, '']
        if tag not in self.VOID:
            self.stack.append([tag, hidden, in_main, parent[3] or tag == 'svg', record])

    def handle_data(self, data):
        if self.text_of is not None:
            self.text_of[2] += data

    def handle_endtag(self, tag):
        if self.text_of is not None and tag == self.text_of[1]:
            record, kind, text = self.text_of
            record[kind] = record[kind] or bool(text.strip())
            self.text_of = None
        for index in range(len(self.stack) - 1, -1, -1):
            if self.stack[index][0] == tag:
                del self.stack[index:]
                break

    def problems(self):
        out = []
        for number, svg in enumerate(self.svgs, 1):
            missing = []
            if svg['role'] != 'img':
                missing.append('role="img"')
            if not (svg['title'] or svg['aria-label'] or (svg['aria-labelledby']
                    and all(ident in self.ids for ident in svg['aria-labelledby']))):
                missing.append('a title (accTitle:)')
            if not (svg['desc'] or (svg['aria-describedby']
                    and all(ident in self.ids for ident in svg['aria-describedby']))):
                missing.append('a description (accDescr:)')
            if missing:
                out.append(f'diagram {number} (line {svg["line"]}) needs {", ".join(missing)}: give a Mermaid '
                           'fence accTitle: and accDescr:, a hand-drawn SVG role="img", <title> and <desc>')
        return out


class SectionAudit(HTMLParser):
    """The Guide/Handbook switch (ul.dl-sections) and the sidebar links of a built page."""

    def __init__(self, path):
        super().__init__(convert_charrefs=True)
        self.nav = self.switch = 0  # open <nav class="sidebar"> and <ul class="dl-sections">
        self.current = []  # the switch's aria-current links
        self.links = []  # the sidebar's other links
        self.has_switch = False
        self.feed(read(path))
        self.close()

    def handle_starttag(self, tag, attributes):
        attr = dict(attributes)
        classes = (attr.get('class') or '').split()
        if tag == 'nav' and (self.nav or 'sidebar' in classes):
            self.nav += 1
        if tag == 'ul' and (self.switch or 'dl-sections' in classes):
            self.switch += 1
            self.has_switch = True
        if tag == 'a' and self.switch:
            if 'aria-current' in attr:
                self.current.append(attr.get('href') or '')
        elif tag == 'a' and self.nav and (attr.get('href') or '').startswith(BASE):
            self.links.append(attr['href'])

    def handle_endtag(self, tag):
        if tag == 'nav' and self.nav:
            self.nav -= 1
        if tag == 'ul' and self.switch:
            self.switch -= 1

    def problems(self, handbook):
        """What is wrong on a page of the Handbook (or of the Guide); pages without a sidebar pass."""
        if not self.has_switch:
            return []
        def inside(href):
            return href.startswith(f'{BASE}{HANDBOOK}/') == handbook
        out = []
        if len(self.current) != 1 or not inside(self.current[0]):
            out.append(f'section switch: the current section is {self.current or "not marked"}')
        foreign = [href for href in self.links if not inside(href)]
        if foreign:
            out.append(f'sidebar: links of the other section: {", ".join(foreign[:3])}')
        return out


def check_site(out, *, allow_apt=False, expected_slugs=None):
    out = Path(out).resolve()
    if not (out / '.nojekyll').is_file():
        raise GuideError('.nojekyll is missing from built guide')
    if not (out / 'pagefind/pagefind-entry.json').is_file():
        raise GuideError('Pagefind search index is missing')
    if not allow_apt and ({item.name for item in out.iterdir()} & APT_PATHS):
        raise GuideError('guide output collides with protected apt path')

    slugs = doc_slugs() if expected_slugs is None else list(expected_slugs)
    expected = {out / slug / 'index.html' for slug in slugs}
    ignored_roots = {'pagefind', 'third-party', *APT_PATHS}
    not_found = out / '404.html'
    actual = {path for path in out.rglob('*.html')
              if path.relative_to(out).parts[0] not in ignored_roots and path != not_found}
    if actual != expected:
        missing = sorted(p.relative_to(out).as_posix() for p in expected - actual)
        extra = sorted(p.relative_to(out).as_posix() for p in actual - expected)
        detail = []
        if missing:
            detail.append('missing: ' + ', '.join(missing[:10]))
        if extra:
            detail.append('unexpected: ' + ', '.join(extra[:10]))
        raise GuideError('built pages and docs content disagree (' + '; '.join(detail) + ')')

    third_party = out / 'third-party/index.html'
    if not third_party.is_file():
        raise GuideError('third-party notices index is missing')

    html_files = [*expected, third_party]
    if not_found.is_file():
        html_files.append(not_found)
    checked = {path: Page(path) for path in html_files}
    problems = []

    def check_link(source, link, local_only):
        split = urlsplit(link)
        if split.scheme == 'data':
            return
        if split.scheme or split.netloc:
            if local_only or split.scheme not in {'https', 'http', 'mailto'}:
                problems.append(f'{source}: external or unsupported asset {link}')
            return
        rooted = urlsplit(urljoin(BASE + source.relative_to(out).as_posix(), link))
        if not rooted.path.startswith(BASE):
            problems.append(f'{source}: link leaves the site mount {link}')
            return
        target = (out / unquote(rooted.path[len(BASE):])).resolve()
        if not target.is_relative_to(out):
            problems.append(f'{source}: link escapes the site {link}')
            return
        if target.is_dir():
            target /= 'index.html'
        if not target.is_file():
            problems.append(f'{source}: missing target {link}')
        elif rooted.fragment and target in checked and unquote(rooted.fragment) not in checked[target].ids:
            problems.append(f'{source}: missing anchor {link}')

    for source, page in checked.items():
        problems.extend(f'{source}: {problem}' for problem in page.problems)
        for link, local_only in page.links:
            check_link(source, link, local_only)

    # Each page shows its own section's sidebar (handbook/D-43), and every diagram on a
    # handbook page has role="img", a title and a description (handbook/D-38).
    for slug in sorted(slugs):
        source = out / slug / 'index.html'
        label = source.relative_to(out).as_posix()
        handbook = slug == HANDBOOK or slug.startswith(HANDBOOK + '/')
        problems.extend(f'{label}: {problem}' for problem in SectionAudit(source).problems(handbook))
        if handbook:
            problems.extend(f'{label}: {problem}' for problem in DiagramAudit(source).problems())

    css_links = re.compile(r"""url\(\s*['"]?([^'"()\s]+)['"]?\s*\)|@import\s+['"]([^'"]+)['"]""")
    astro_assets = out / '_astro'
    if astro_assets.is_dir():
        for css in sorted(astro_assets.rglob('*.css')):
            for first, second in css_links.findall(read(css)):
                check_link(css, first or second, True)

    manifest = out / 'flash/manifest.json'
    if manifest.is_file():
        for build in json.loads(read(manifest))['builds']:
            for part in build['parts']:
                check_link(manifest, part['path'], True)

    if problems:
        raise GuideError('\n'.join(problems))


def apt_snapshot(root):
    root = Path(root)
    for folder in ('dists', 'pool'):
        if not (root / folder).is_dir():
            raise GuideError(f'apt tree is missing {folder}')
    if not (root / KEY).is_file():
        raise GuideError(f'apt tree is missing {KEY}')
    protected = [root / KEY, *(root / 'dists').rglob('*'), *(root / 'pool').rglob('*')]
    snapshot = {}
    for file in protected:
        if file.is_file():
            with file.open('rb') as stream:
                snapshot[file.relative_to(root)] = hashlib.file_digest(stream, 'sha256').hexdigest()
    return snapshot


def combine(site, apt, out):
    site = Path(site).resolve()
    apt = Path(apt).resolve()
    out = Path(out).resolve()
    if {item.name for item in site.iterdir()} & APT_PATHS:
        raise GuideError('the guide would overwrite a protected apt path')
    check_site(site, allow_apt=False)
    if not {item.name for item in apt.iterdir()} <= {*APT_PATHS, 'index.html', '.nojekyll'}:
        raise GuideError('apt tree has an unexpected root path')
    if out.exists():
        raise GuideError(f'combined output already exists: {out}')
    snapshot = apt_snapshot(apt)
    shutil.copytree(apt, out)
    shutil.copytree(site, out, dirs_exist_ok=True)
    if apt_snapshot(out) != snapshot or not (out / '.nojekyll').is_file():
        raise GuideError('combined site changed the protected apt files')
    check_site(out, allow_apt=True)


ZIP_README = """DriveLink documentation {version}: the user guide and the Engineering
Handbook, to read without a network.

The pages expect to be served under /drivelink_v2/. In this folder run

    python -m http.server 8000

and open http://localhost:8000/drivelink_v2/ in a browser (the root page
redirects there). Opening the files directly does not work.
"""
ZIP_REDIRECT = ('<!doctype html><html lang="en"><meta charset="utf-8">'
                '<meta http-equiv="refresh" content="0; url=drivelink_v2/">'
                '<title>DriveLink documentation</title>'
                '<body><p><a href="drivelink_v2/">Open the DriveLink documentation</a></p></body></html>\n')
ZIP_EPOCH = 315532800  # 1980-01-01, the earliest time a zip entry holds


def zip_entries(site, release):
    """[(name, bytes)] of the offline docs zip, sorted: drivelink-docs-<release>/ holds the
    site under drivelink_v2/, a root index.html that redirects there and README.txt."""
    folder = f'drivelink-docs-{release}'
    entries = [(f'{folder}/README.txt', ZIP_README.format(version=release).encode('utf-8')),
               (f'{folder}/index.html', ZIP_REDIRECT.encode('utf-8'))]
    for path in sorted(Path(site).rglob('*')):
        if path.is_symlink():
            raise GuideError(f'refusing symlink in the site: {path}')
        if path.is_file():
            entries.append((f'{folder}{BASE}{path.relative_to(site).as_posix()}', path.read_bytes()))
    return sorted(entries)


def zip_site(site, out, release=None):
    """Write the offline docs zip (handbook/D-39) of the checked guide at `site` to `out`.
    Entries are sorted and stamped with SOURCE_DATE_EPOCH (or 1980-01-01), so a rebuild
    of the same site gives the same bytes."""
    site = Path(site).resolve()
    out = Path(out).resolve()
    check_site(site, allow_apt=False)  # refuses the apt repository's paths too
    if out.is_relative_to(site):
        raise GuideError(f'the zip cannot go inside the site: {out}')
    release = release or version.base()
    try:
        epoch = max(int(os.environ.get('SOURCE_DATE_EPOCH', ZIP_EPOCH)), ZIP_EPOCH)
    except ValueError:
        raise GuideError('SOURCE_DATE_EPOCH must be a number of seconds') from None
    stamp = time.gmtime(epoch)[:6]
    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=out.parent, prefix=out.name, suffix='.tmp', delete=False) as staging:
        temporary = Path(staging.name)
    try:
        with zipfile.ZipFile(temporary, 'w') as archive:
            for name, data in zip_entries(site, release):
                info = zipfile.ZipInfo(name, date_time=stamp)
                info.compress_type = zipfile.ZIP_DEFLATED
                info.external_attr = 0o644 << 16
                info.create_system = 3  # Unix, so the mode means the same everywhere
                archive.writestr(info, data, compresslevel=9)
        temporary.chmod(0o644)
        temporary.replace(out)
    finally:
        temporary.unlink(missing_ok=True)
    return out


def serve(out, port):
    out = Path(out).resolve()
    check_site(out, allow_apt=True)

    class MountedGuide(SimpleHTTPRequestHandler):
        def __init__(self, *args, **kwargs):
            super().__init__(*args, directory=out, **kwargs)

        def send_head(self):
            path = urlsplit(self.path).path
            if path in {'/', BASE.rstrip('/')}:
                self.send_response(302)
                self.send_header('Location', BASE)
                self.end_headers()
            elif path.startswith(BASE):
                return super().send_head()
            else:
                self.send_error(404)

        def translate_path(self, path):
            return super().translate_path('/' + path.removeprefix(BASE))

        def list_directory(self, path):
            self.send_error(404)

    with ThreadingHTTPServer(('localhost', port), MountedGuide) as server:
        print(f'Serving http://localhost:{port}{BASE}', flush=True)
        server.serve_forever()


def add_prepare_args(parser):
    parser.add_argument('--firmware', type=Path)
    parser.add_argument('--screenshots', type=Path)
    parser.add_argument('--from-published', type=Path)
    parser.add_argument('--release', action='store_true')
    parser.add_argument('--apt-url', default=PAGES_URL)
    parser.add_argument('--fingerprint')


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='action', required=True)
    prepare = sub.add_parser('prepare')
    add_prepare_args(prepare)
    build = sub.add_parser('build')
    add_prepare_args(build)
    build.add_argument('--out', type=Path, default=OUT)
    check = sub.add_parser('check')
    check.add_argument('--site', type=Path, default=OUT)
    check.add_argument('--allow-apt', action='store_true')
    local = sub.add_parser('serve')
    local.add_argument('--site', type=Path, default=OUT)
    local.add_argument('--port', type=int, default=8000)
    pack = sub.add_parser('zip', help='pack a built guide into the offline docs zip')
    pack.add_argument('--site', type=Path, default=OUT)
    pack.add_argument('--out', type=Path, required=True)
    merge = sub.add_parser('combine')
    merge.add_argument('--site', type=Path, default=OUT)
    merge.add_argument('--apt', type=Path, required=True)
    merge.add_argument('--out', type=Path, required=True)
    args = parser.parse_args(argv)
    try:
        if args.action == 'prepare':
            output = prepare_astro(args)
            print(f'Prepared {output}')
        elif args.action == 'build':
            target = build_site(args.out, args)
            print(f'Built {target}')
        elif args.action == 'check':
            check_handbook_pages()
            check_site(args.site, allow_apt=args.allow_apt)
            print('Guide pages, links, SVG IDs, handbook front matter and diagrams, and search index passed')
        elif args.action == 'serve':
            serve(args.site, args.port)
        elif args.action == 'zip':
            print(f'Wrote {zip_site(args.site, args.out)}')
        else:
            combine(args.site, args.apt, args.out)
            print(f'Combined guide and verified apt paths in {args.out}')
    except (GuideError, OSError, KeyError, subprocess.CalledProcessError) as error:
        print(f'guide: {error}', file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        return 0
    return 0


if __name__ == '__main__':
    sys.exit(main())
