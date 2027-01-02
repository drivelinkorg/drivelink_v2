#!/usr/bin/env python3
"""The GitHub side of publishing a version: which build, its release, and the old ones.

    python tools/channel_github.py find --index FILE [--event E]      # the build of main to publish next
    python tools/channel_github.py changelog --index FILE --commit SHA --out FILE
    python tools/channel_github.py publish --build DIR [--dry-run]   # the release, and the entry's addresses
    python tools/channel_github.py apt-back --channel C --site DIR --index FILE --out DIR
    python tools/channel_github.py flasher-back --site DIR --index FILE --out DIR
    python tools/channel_github.py clean --index FILE [--dry-run]

--index is the channel's index on the branch gh-pages. It may be missing before the first publish. --build is
what `channel_write.py collect` wrote.

  find       takes the newest push to main whose CI passed (distribution/D-6) and writes publish, run, commit and
             version to $GITHUB_OUTPUT. There is nothing to do when that commit is listed in the index
             and on the website. A run that was cut before its index was live is therefore done again.
             --event is the workflow's: `schedule` never makes a channel's first publish, and `pull_request`
             always gets a build for its dry run.
  publish    makes a draft, uploads, compares each file's SHA-256 with what GitHub has, and publishes last. A release
             that is there already is used if its files are equal; a draft left by a cut run is replaced.
  apt-back   after a withdrawal: whether apt has another version than the newest one that isn't withdrawn
             (distribution/D-44), and that version's Debian packages under their own names. --site is the published
             website, a checkout of gh-pages. It looks at what apt has, so it can be repeated. Writes change to
             $GITHUB_OUTPUT.
  flasher-back  the same for the image of the web flasher, which only a release has (distribution/D-46). Writes its files
             to OUT/flash. With no older version left the image is empty, and the flasher installs nothing.
  clean      waits until the website has this index, then deletes the Main releases and tags that are older than
             its newest version and not in it.

Main's releases are pre-releases with the tag main.<count>. Needs gh; standard library only.
"""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import apt_repo
import channel_index
import channel_write
import github_rest
import guide
import package_linux
import release
import version
from package_common import Failure

ROOT = Path(__file__).resolve().parents[1]
SITE = 'https://drivelinkorg.github.io/drivelink_v2'
MAIN_TAG = re.compile(r'main\.([1-9]\d*)')
CHANGELOG_LINES = 50
LIVE_WAIT = 600   # seconds for the website to show what was deployed
LIVE_STEP = 15


def tag_of(full):
    main = version.MAIN.fullmatch(full)
    return f'main.{main[2]}' if main else f'v{full}'


def git(*args, root=ROOT, ok=(0,)):
    done = subprocess.run(['git', '-C', str(root), *args], capture_output=True, text=True, encoding='utf-8')
    if done.returncode not in ok:
        raise Failure(f'git {" ".join(args)} failed: {done.stderr.strip()}')
    return done


def gh(*args):
    done = subprocess.run(['gh', *map(str, args)], capture_output=True, text=True, encoding='utf-8',
                          cwd=ROOT)
    if done.returncode:
        raise Failure(f'gh {" ".join(map(str, args[:3]))} failed: {done.stderr.strip()}')
    return done.stdout


def live(channel, opener=urllib.request.urlopen):
    """The bytes of the index on the website, or None when it has none."""
    # The query passes the caches between here and GitHub.
    request = urllib.request.Request(f'{SITE}/channels/{channel}.json?at={time.time_ns()}',
                                     headers={'User-Agent': 'DriveLink-CI'})
    try:
        with opener(request, timeout=30) as response:
            return response.read(channel_index.MAX_BYTES + 1)
    except urllib.error.HTTPError as error:
        if error.code == 404:
            return None
        raise Failure(f'the website answered {error.code}') from error
    except OSError as error:
        raise Failure(f'the website does not answer: {error}') from error


# --- Which build -----------------------------------------------------------------

def version_at(commit, root=ROOT):
    """The Main version of a commit, as its CI computed it (version.main_version)."""
    base = git('show', f'{commit}:VERSION', root=root).stdout.strip()
    count = git('rev-list', '--count', commit, root=root).stdout.strip()
    return f'{version.next_patch(base)}-main.{count}+g{commit[:7]}'


def newest_green(github):
    """(run ID, commit) of the newest push to main whose CI passed."""
    runs = github.get('actions/workflows/ci.yml/runs',
                      {'branch': 'main', 'event': 'push', 'status': 'success', 'per_page': 1}).data['workflow_runs']
    if not runs:
        raise Failure('no CI run of main has passed')
    return runs[0]['id'], runs[0]['head_sha']


def find(github, data, published, root=ROOT, head='HEAD', event='workflow_dispatch'):
    """(run ID, commit, version, reason not to publish or None). `data` is the index so far, or None, and `published`
    whether the website has it."""
    run, commit = newest_green(github)
    full = version_at(commit, root)
    versions = [entry['version'] for entry in data['versions']] if data else []
    reason = None
    if event == 'schedule' and not versions:
        reason = 'the first publish is started by hand'
    elif full in versions and published:
        reason = 'it is published'
    elif versions and channel_index.order(full) < channel_index.order(versions[0]):
        reason = f'{versions[0]} is newer'
    # GitHub lets no workflow's token tag a commit whose workflows differ from those of main now.
    elif git('diff', '--quiet', commit, head, '--', '.github/workflows', root=root, ok=(0, 1)).returncode:
        reason = 'the workflows of main have changed since: waiting until the CI of a newer commit has passed'
    return run, commit, full, reason


def changelog(data, commit, root=ROOT):
    """The PRs merged since the last published build that `commit` contains (distribution/D-20)."""
    since = None
    for entry in data['versions'] if data else []:
        if not git('merge-base', '--is-ancestor', entry['commit'], commit, root=root, ok=(0, 1, 128)).returncode:
            since = entry['commit']
            break
    last = f'v{git("show", f"{commit}:VERSION", root=root).stdout.strip()}'
    titles = release.merged_prs(root, since or last, commit)
    lines = [f'- {title}' for title in titles[:CHANGELOG_LINES]]
    if len(titles) > CHANGELOG_LINES:
        lines.append(f'- and {len(titles) - CHANGELOG_LINES} more')
    return '\n'.join(lines or ['- No merged pull request']) + '\n'


# --- The release -------------------------------------------------------------------

def _hashes(folder):
    return {path.name: channel_write.sha256(path) for path in Path(folder).iterdir()}


def _addresses(found, expected):
    """{SHA-256: address} of a release's files, or Failure when they aren't the expected ones."""
    assets = {asset['digest'].removeprefix('sha256:'): asset for asset in found['assets'] if asset.get('digest')}
    if set(assets) != set(expected.values()) or any(asset['state'] != 'uploaded' for asset in assets.values()):
        raise Failure(f'the files of the release {found["tag_name"]} on GitHub are not the ones of this build')
    return {digest: asset['browser_download_url'] for digest, asset in assets.items()}


def _release(github, tag):
    """The release of a tag, drafts included, or None."""
    return next((item for item in github.pages('releases') if item['tag_name'] == tag), None)


def notes_of(github, entry, tag):
    """The text of the GitHub release. A release also gets GitHub's list of PRs since the release before."""
    if tag.startswith('main.'):
        return (f'A build of the Main channel, made from commit {entry["commit"]}. It is newer and less tested than a '
                f'release.\n\n{entry["changelog"]}')
    before = [item['tag_name'] for item in github.pages('releases')
              if re.fullmatch(r'v\d+\.\d+\.\d+', item['tag_name']) and not item['draft'] and item['tag_name'] != tag]
    older = [name for name in before if channel_index.order(name[1:]) < channel_index.order(tag[1:])]
    body = {'tag_name': tag}
    if older:
        body['previous_tag_name'] = max(older, key=lambda name: channel_index.order(name[1:]))
    return f'{entry["changelog"]}\n{github.post("releases/generate-notes", body).data["body"]}'


def publish(github, entry, folder, run=gh):
    """The entry with its addresses, once its release is public."""
    tag, expected = tag_of(entry['version']), _hashes(folder)
    found = _release(github, tag)
    if found and not found['draft']:
        print(f'{tag} is published already')
        return channel_write.with_addresses(entry, _addresses(found, expected))
    if found:
        github.request('DELETE', f'releases/{found["id"]}')
    main = tag.startswith('main.')
    kind = ['--prerelease', '--target', entry['commit']] if main else ['--verify-tag']
    with tempfile.TemporaryDirectory() as scratch:
        text = Path(scratch) / 'notes.md'
        text.write_text(notes_of(github, entry, tag), encoding='utf-8')
        run('release', 'create', tag, '--repo', github.repo, '--draft', *kind, '--title',
            f'DriveLink {entry["version"]}', '--notes-file', text, *sorted(Path(folder).iterdir()))
    found = _wait_for(lambda: _release(github, tag))
    _addresses(found, expected)
    github.patch(f'releases/{found["id"]}', {'draft': False, 'make_latest': 'false' if main else 'legacy'})
    # A draft's files have other addresses.
    found = _wait_for(lambda: next((item for item in [_release(github, tag)] if item and not item['draft']), None))
    return channel_write.with_addresses(entry, _addresses(found, expected))


def _wait_for(look, tries=10, step=3):
    """GitHub's lists show a write some seconds late."""
    for attempt in range(tries):
        found = look()
        if found:
            return found
        if attempt < tries - 1:
            time.sleep(step)
    raise Failure('GitHub does not show the release that was just made')


def likely_addresses(entry, folder):
    """What a dry run puts into the index in place of GitHub's addresses."""
    base = f'https://github.com/{github_rest.REPO}/releases/download/{urllib.parse.quote(tag_of(entry["version"]))}/'
    return channel_write.with_addresses(entry, {
        digest: base + urllib.parse.quote(name.replace('~', '.')) for name, digest in _hashes(folder).items()})


def apt_versions(site, channel):
    """{Ubuntu release: the versions of the packages that the channel's published suite has}."""
    suffix = apt_repo.MAIN_SUFFIX if channel == 'main' else ''
    return {ubuntu: {line.removeprefix('Version: ')
                     for path in Path(site, 'dists', suite + suffix, apt_repo.COMPONENT).glob('binary-*/Packages')
                     for line in path.read_text(encoding='utf-8').splitlines() if line.startswith('Version: ')}
            for ubuntu, suite in apt_repo.SUITES.items()}


def apt_back(data, have):
    """(version that apt has to go back to or None, what to tell the user) after a withdrawal. `have` is what
    apt_versions found."""
    full = channel_write.newest(data)
    if full is None:
        return None, '::warning::No older version is left in the index, so apt keeps the withdrawn one'
    if have == {ubuntu: {package_linux.package_version(full, 'ubuntu', ubuntu)} for ubuntu in apt_repo.SUITES}:
        return None, f'apt stays at {full}'
    return full, f'apt goes back to {full}'


def _entry(data, full):
    found = next((item for item in data['versions'] if item['version'] == full), None)
    if not found:
        raise Failure(f'{full} is not in the index')
    return found


def debs(data, full, out, run=gh):
    """Download the Debian packages of a version and give them their names back: GitHub changes the `~`."""
    entry = _entry(data, full)
    out = Path(out)
    out.mkdir(parents=True)
    with tempfile.TemporaryDirectory() as scratch:
        run('release', 'download', tag_of(full), '--repo', github_rest.REPO, '--dir', scratch, '--pattern', '*.deb',
            '--pattern', 'SHA256SUMS')
        sums = (Path(scratch) / 'SHA256SUMS').read_text(encoding='utf-8').splitlines()
        names = {digest: name for digest, name in (line.split('  ', 1) for line in sums) if name.endswith('.deb')}
        for path in Path(scratch).glob('*.deb'):
            digest = channel_write.sha256(path)
            if digest not in names:
                raise Failure(f'{path.name} of {full} is not in its SHA256SUMS')
            if Path(names[digest]).name != names[digest]:
                raise Failure(f'{names[digest]!r} is not a file name')
            shutil.move(path, out / names[digest])
    got = _hashes(out)
    # Its own list decides: this checkout may know packages that the older version didn't have.
    if not got or set(got) != set(names.values()):
        raise Failure(f'the release of {full} lacks {", ".join(sorted(set(names.values()) - set(got))) or "every package"}')
    # In a list of schema 1.0 the ROS packages are only in SHA256SUMS.
    for files in [*(package['downloads'] for package in entry['packages']), entry.get('ros', [])]:
        for file in files:
            if file['name'].endswith('.deb') and got.get(file['name']) != file['sha256']:
                raise Failure(f'{file["name"]} is not the file of the index')


def flasher_back(site, data, out, run=gh):
    """Write the web flasher's files to `out`/flash when the published image is a withdrawn one. Returns what to tell
    the user."""
    image = Path(site, 'flash', guide.MERGED)
    if not image.is_file() or not image.stat().st_size:
        return 'the web flasher has no image'
    have = json.loads(Path(site, 'flash/manifest.json').read_text(encoding='utf-8'))['version']
    if have not in [item['version'] for item in data['versions'] if 'withdrawn' in item]:
        return f'the web flasher stays at {have}'
    full, content = channel_write.newest(data), b''
    if full:
        package = next(item for item in _entry(data, full)['packages'] if item['record']['name'] == guide.FLASHER_IMAGE)
        file, = package['downloads']
        with tempfile.TemporaryDirectory() as scratch:
            run('release', 'download', tag_of(full), '--repo', github_rest.REPO, '--dir', scratch, '--pattern', file['name'])
            path = Path(scratch) / file['name']
            if channel_write.sha256(path) != file['sha256']:
                raise Failure(f'{file["name"]} is not the file of the index')
            with zipfile.ZipFile(path) as archive:
                content = archive.read(guide.MERGED)
    folder = Path(out) / 'flash'
    folder.mkdir(parents=True)
    (folder / guide.MERGED).write_bytes(content)
    (folder / 'manifest.json').write_text(json.dumps(guide.flash_manifest(full or have, bool(full)), indent=2) + '\n',
                                          encoding='utf-8', newline='\n')
    return (f'::warning::The web flasher {f"goes back from {have} to {full}" if full else f"no longer installs {have}"}. '
            'Its page still names the old version: run docs.yml from main')


# --- Old builds --------------------------------------------------------------------

def stale(data, tags):
    """The Main tags that are older than the newest version of the index and not in it."""
    listed = {int(version.MAIN.fullmatch(entry['version'])[2]) for entry in data['versions']}
    counts = {tag: int(MAIN_TAG.fullmatch(tag)[1]) for tag in tags if MAIN_TAG.fullmatch(tag)}
    return sorted((tag for tag, count in counts.items() if count < max(listed) and count not in listed),
                  key=counts.get)


def clean(github, data, dry_run):
    releases = {item['tag_name']: item['id'] for item in github.pages('releases')}
    refs = {item['ref'].removeprefix('refs/tags/') for item in github.pages('git/matching-refs/tags/main.')}
    old = stale(data, refs | set(releases))
    for tag in old:
        print(f'{"would delete" if dry_run else "deleting"} {tag}', flush=True)
        if dry_run:
            continue
        if tag in releases:
            github.request('DELETE', f'releases/{releases[tag]}')
        if tag in refs:
            github.request('DELETE', f'git/refs/tags/{tag}')
    return old


def wait_until_live(channel, expected, look=live, sleep=time.sleep):
    for _ in range(LIVE_WAIT // LIVE_STEP):
        if look(channel) == expected:
            return
        sleep(LIVE_STEP)
    raise Failure(f'the website does not show the new index after {LIVE_WAIT} s: nothing was deleted')


def _output(**values):
    lines = ''.join(f'{name}={value}\n' for name, value in values.items())
    print(lines, end='')
    if os.environ.get('GITHUB_OUTPUT'):
        with open(os.environ['GITHUB_OUTPUT'], 'a', encoding='utf-8') as stream:
            stream.write(lines)


def _run(args):
    github = github_rest.GitHub()
    keys = json.loads(channel_index.KEYS.read_text(encoding='utf-8'))
    if args.command == 'publish':
        entry = json.loads((args.build / 'entry.json').read_text(encoding='utf-8'))
        folder = args.build / 'files'
        entry = likely_addresses(entry, folder) if args.dry_run else publish(github, entry, folder)
        (args.build / 'entry.json').write_text(json.dumps(entry, indent=1, ensure_ascii=False) + '\n', encoding='utf-8',
                                               newline='\n')
        print(f'{tag_of(entry["version"])}: {len(list(folder.iterdir()))} files')
        return
    data = channel_write.load(args.index, getattr(args, 'channel', 'main'), keys)
    if args.command == 'find':
        published = args.index.is_file() and live('main') == args.index.read_bytes()
        run, commit, full, reason = find(github, data, published, event=args.event)
        print(f'newest build of main that passed CI: {full}' + (f'. {reason}' if reason else ''))
        _output(publish=str(args.event == 'pull_request' or not reason).lower(), run=run, commit=commit, version=full)
    elif args.command == 'changelog':
        args.out.write_text(changelog(data, args.commit), encoding='utf-8', newline='\n')
    elif args.command == 'apt-back':
        full, message = apt_back(data, apt_versions(args.site, args.channel))
        print(message)
        if full:
            debs(data, full, args.out)
        _output(change=str(bool(full)).lower())
    elif args.command == 'flasher-back':
        print(flasher_back(args.site, data, args.out))
    elif data is None:
        print('no index yet: nothing to clean')
    else:
        if not args.dry_run:
            wait_until_live('main', args.index.read_bytes())
        print(f'{len(clean(github, data, args.dry_run))} old builds')


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = parser.add_subparsers(dest='command', required=True)

    def command(name, text, *, index=True, dry_run=False):
        made = sub.add_parser(name, help=text)
        if index:
            made.add_argument('--index', type=Path, required=True)
        if dry_run:
            made.add_argument('--dry-run', action='store_true', help='change nothing on GitHub')
        return made
    command('find', 'the build of main to publish next').add_argument('--event', default='workflow_dispatch')
    made = command('changelog', 'the PRs merged since the last published build')
    made.add_argument('--commit', required=True)
    made.add_argument('--out', type=Path, required=True)
    command('publish', 'make the GitHub release', index=False, dry_run=True).add_argument('--build', type=Path, required=True)
    made = command('apt-back', 'the packages that apt goes back to after a withdrawal')
    made.add_argument('--site', type=Path, required=True)
    made.add_argument('--channel', required=True, choices=('release', 'main'))
    made.add_argument('--out', type=Path, required=True)
    made = command('flasher-back', "the web flasher's image after a withdrawal")
    made.add_argument('--site', type=Path, required=True)
    made.add_argument('--out', type=Path, required=True)
    made.set_defaults(channel='release')
    command('clean', 'delete the Main builds that the index no longer lists', dry_run=True)
    args = parser.parse_args(argv)
    try:
        _run(args)
    except (Failure, github_rest.GitHubError, release.ReleaseError, guide.GuideError, zipfile.BadZipFile, OSError,
            KeyError, ValueError) as error:
        print(f'channel_github: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
