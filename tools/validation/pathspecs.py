"""git pathspec matching in Python, for the forms the checks and CI jobs use.

`--affected` lists the changed files once and matches every check against
that list here, rather than running `git diff` once per check and job (each
git process costs about 0.1 s on Windows). The forms are a plain path (the
path itself or anything under it, `.` for everything), `:(exclude)<path>`
and `:(exclude,glob)<pattern>`. Anything else raises ValueError, and a test
compares the result with git's own matching over the repository.
"""
import functools
import re


@functools.cache
def _glob(pattern):
    """A regex for git's glob magic: `**/` any directories, `*` and `?` within one name."""
    out, i = [], 0
    while i < len(pattern):
        if pattern.startswith('**/', i):
            out.append('(?:.*/)?')
            i += 3
        elif pattern.startswith('/**', i) and i + 3 == len(pattern):
            out.append('/.*')
            i += 3
        elif pattern[i] == '*':
            out.append('[^/]*')
            i += 1
        elif pattern[i] == '?':
            out.append('[^/]')
            i += 1
        elif pattern[i] == '[':
            raise ValueError(f'unsupported glob pathspec: {pattern}')
        else:
            out.append(re.escape(pattern[i]))
            i += 1
    return re.compile(''.join(out))


@functools.cache
def _parse(spec):
    """(exclude, glob, pattern) for one pathspec."""
    if not spec.startswith(':'):
        if any(ch in spec for ch in '*?[\\'):
            raise ValueError(f'unsupported pathspec (wildcards without glob magic): {spec}')
        return False, False, spec.rstrip('/')
    if not spec.startswith(':('):
        raise ValueError(f'unsupported pathspec magic: {spec}')
    magic, sep, pattern = spec[2:].partition(')')
    words = set(magic.split(','))
    if not sep or not words <= {'exclude', 'glob'}:
        raise ValueError(f'unsupported pathspec magic: {spec}')
    glob = 'glob' in words
    if not glob and any(ch in pattern for ch in '*?[\\'):
        raise ValueError(f'unsupported pathspec (wildcards without glob magic): {spec}')
    return 'exclude' in words, glob, pattern.rstrip('/')


def _hit(path, glob, pattern):
    if glob:
        return bool(_glob(pattern).fullmatch(path))
    return pattern in ('', '.') or path == pattern or path.startswith(pattern + '/')


def matches(path, specs):
    """True when git would list `path` (repo-relative, `/`-separated) for `specs`."""
    parsed = [_parse(spec) for spec in specs]
    includes = [(glob, pattern) for exclude, glob, pattern in parsed if not exclude]
    if includes and not any(_hit(path, glob, pattern) for glob, pattern in includes):
        return False
    return not any(_hit(path, glob, pattern) for exclude, glob, pattern in parsed if exclude)


def select(paths, specs):
    """The members of `paths` that `specs` cover, in order."""
    return [path for path in paths if matches(path, specs)]
