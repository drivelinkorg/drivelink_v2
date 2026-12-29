"""The programs a test needs, read from a CMake build folder that uses Ninja.

`tools/dev.py native|aux-native|host test` build only those programs. Ninja's
build.ninja says which sources make each program, CTest's CTestTestfile.cmake
which programs each test runs. CTest's JSON can't answer that: it leaves out the
command of a test whose program isn't built yet.
"""
import json
from pathlib import Path
import re

BUILD = re.compile(r'^build ((?:\$.|[^:$])+): (\S+) ?(.*)$', re.MULTILINE)
LITERAL = r'"(?:[^"\\]|\\.)*"'
TEST_CASE = re.compile(rf'^\s*TEST_CASE(?:_FIXTURE\s*\(\s*[^",()]+,|\s*\()\s*({LITERAL}(?:\s*{LITERAL})*)', re.MULTILINE)
ADD_TEST = re.compile(r'^add_test\((?:\[(=*)\[(.+?)\]\1\]|"?([^\s"]+)"?)((?:\s+(?:"(?:[^"\\]|\\.)*"|[^\s")]+))*)\)', re.MULTILINE)


def _unescape(text):
    return re.sub(r'\$(.)', r'\1', text)


def _words(text):
    """The paths of a build line, up to the implicit (`|`) and order-only (`||`) ones."""
    words = re.findall(r'(?:\$.|[^ $])+', text)
    end = next((index for index, word in enumerate(words) if word in ('|', '||')), len(words))
    return [_unescape(word) for word in words[:end]]


def programs(build_dir):
    """{program: [source, ...]} of build.ninja; a program is the name Ninja builds it by."""
    text = (Path(build_dir) / 'build.ninja').read_text(encoding='utf-8')
    source_of, objects_of = {}, {}
    for outputs, rule, inputs in BUILD.findall(text):
        if '_COMPILER__' in rule:
            source_of[_words(outputs)[0]] = _words(inputs)[0]
        elif '_EXECUTABLE_LINKER__' in rule:
            objects_of[_words(outputs)[0]] = _words(inputs)
    return {program: [Path(build_dir) / source_of[item] for item in objects if item in source_of]
            for program, objects in objects_of.items()}


def case_names(text):
    """The names of a source's doctest cases."""
    return [''.join(re.sub(r'\\(.)', r'\1', part[1:-1]) for part in re.findall(LITERAL, literals))
            for literals in TEST_CASE.findall(text)]


def pattern(wanted):
    """`wanted` as a doctest name pattern: part of a name, or the whole name with `*`."""
    return wanted if '*' in wanted else f'*{wanted}*'


def matches(name, wanted):
    """Whether doctest's -tc would run the case `name` for `wanted`: `*` and `?` are wildcards, case is ignored."""
    parts = {'*': '.*', '?': '.'}
    regex = ''.join(parts.get(char) or re.escape(char) for char in pattern(wanted))
    return re.fullmatch(regex, name, re.IGNORECASE | re.DOTALL) is not None


def doctest_filter(wanted, whole=False):
    """The -tc argument for `wanted`, as a `whole` name if told so. A bare comma would separate two patterns."""
    return '-tc=' + (wanted if whole else pattern(wanted)).replace('\\', '\\\\').replace(',', '\\,')


def case_count(output):
    """The number that doctest's --count prints."""
    found = re.search(r'passing the current filters: (\d+)', output)
    return int(found.group(1)) if found else 0


def programs_with(build_dir, wanted):
    """The programs holding a test case that `wanted` names, in build.ninja's order."""
    found = []
    for program, sources in programs(build_dir).items():
        names = (name for source in sources if source.is_file()
                 for name in case_names(source.read_text(encoding='utf-8', errors='replace')))
        if any(matches(name, wanted) for name in names):
            found.append(program)
    return found


def ctest_commands(build_dir):
    """{CTest name: its command's words}, over the folder's CTestTestfile.cmake files."""
    commands = {}
    for file in sorted(Path(build_dir).rglob('CTestTestfile.cmake')):
        for _, bracketed, plain, words in ADD_TEST.findall(file.read_text(encoding='utf-8')):
            commands[bracketed or plain] = [re.sub(r'\\(.)', r'\1', quoted) or bare for quoted, bare
                                            in re.findall(r'"((?:[^"\\]|\\.)*)"|([^\s"]+)', words)]
    return commands


def ctest_names(listing):
    """The test names of `ctest --show-only=json-v1` output."""
    return [test['name'] for test in json.loads(listing)['tests']]


def programs_of(build_dir, names):
    """The programs of this build that the CTest tests `names` run or are given, in build.ninja's order.

    A name without a command raises LookupError: its program would not be built and an old one could run."""
    commands = ctest_commands(build_dir)
    unknown = sorted(set(names) - set(commands))
    if unknown:
        raise LookupError(f"no command in {build_dir}'s CTestTestfile.cmake files for {', '.join(unknown)}")
    words = {Path(word) for name in names for word in commands[name]}
    return [program for program in programs(build_dir) if Path(build_dir) / program in words]
