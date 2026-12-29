"""Shared paths, constants, exceptions, dataclasses, and lightweight helpers."""
import dataclasses
import datetime
import hashlib
import os
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
FW_S3 = 'firmware/targets/esp32s3'
FW_H723 = 'firmware/targets/stm32h723'
AUX_F411 = 'aux_controller/targets/stm32f411'
FIXTURE_DIR = 'fixture'
# The H723 app's build modes: the normal image, then the bare-board test images.
H723_STARTUP_TESTS = ('off', 'fault', 'hang', 'selftest', 'starve', 'late-start', 'tim5-stall', 'crash', 'variant')
# The F411 aux skeleton's build modes: the normal image and the IWDG hang image (phase 9a, B1).
F411_STARTUP_TESTS = ('off', 'hang')
# The F411 aux's links (DRIVELINK_F411_LINK, aux_controller/D-20): the SPI image builds in `build`
# (and its bench modes in `build/startup-<mode>`), each I2C image in its own folder.
F411_LINK_IMAGES = ('spi', 'i2c', 'i2c_100khz')
F411_I2C_BUILD_DIRS = {'i2c': 'build/i2c', 'i2c_100khz': 'build/i2c-100khz'}
# The hang image with the I2C bootloader, for updates of a hung app over I2C (aux_controller 10b1).
F411_I2C_HANG_BUILD_DIR = 'build/startup-hang-i2c'
OUT_VARIABLE = 'DRIVELINK_VALIDATE_OUT'  # set for a run inside another one (containers.py)
OUT = ROOT / (os.environ.get(OUT_VARIABLE) or 'build/validate')  # ignored by .gitignore (build/)
WINDOWS = os.name == 'nt'
CI = bool(os.environ.get('CI') or os.environ.get('GITHUB_ACTIONS'))
GROUPS = bool(os.environ.get('GITHUB_ACTIONS'))
CI_IMAGE_VARIABLE = 'DRIVELINK_CI_IMAGE'  # set in a container of containers.py
CLOUD = os.environ.get('CLAUDE_CODE_REMOTE') == 'true'  # a Claude cloud session (docs/cloud.md)

SHARED_PASSES_DIR = 'drivelink-validate'
SHARED_PASSES_FILE = 'passes.json'
SHARED_PASSES_LOCK = 'passes.lock'
SHARED_PASSES_MAX_PER_CHECK = 64

STEP_KINDS = ('build', 'test')
CONCURRENCY_LEVELS = ('serial', 'builds', 'full')
DEFAULT_MAX_BUILDS = 2

# Qt, MSYS2 and ESP-IDF are found by workspace.py (variable, local file, detection).
CCACHE_WIN_VERSION = '4.14.4'
CCACHE_WIN_SHA256 = 'e3084bd3660319dd27d561edb95e33a926b11ca1617985ea50ed8a2ec24fe80e'
CCACHE_WIN_URL = (
    f'https://github.com/ccache/ccache/releases/download/'
    f'v{CCACHE_WIN_VERSION}/ccache-{CCACHE_WIN_VERSION}-windows-x86_64.zip'
)
# One local cache holds Qt MinGW Debug, UCRT64, Arm and Xtensa objects for every
# worktree; 5G kept evicting.
CCACHE_LOCAL_MAXSIZE = '20G'

# Pinned Arm GNU Toolchain release (shared by stm32h723 and aux-f411).
ARM_TOOLCHAIN_VERSION = '14.3.rel1'
ARM_GCC_VERSION = '14.3.1'
ARM_BASE_URL = (
    f'https://armkeil.blob.core.windows.net/developer/Files/downloads/gnu/'
    f'{ARM_TOOLCHAIN_VERSION}/binrel'
)
ARM_WIN_URL = (
    f'{ARM_BASE_URL}/arm-gnu-toolchain-{ARM_TOOLCHAIN_VERSION}-mingw-w64-x86_64-arm-none-eabi.zip'
)
ARM_WIN_SHA256 = '864c0c8815857d68a1bbba2e5e2782255bb922845c71c97636004a3d74f60986'
ARM_LINUX_X86_64_SHA256 = '8f6903f8ceb084d9227b9ef991490413014d991874a1e34074443c2a72b14dbd'
ARM_LINUX_AARCH64_SHA256 = '2d465847eb1d05f876270494f51034de9ace9abe87a4222d079f3360240184d3'
ARM_LINUX_PREFIX = f'/opt/arm-gnu-toolchain-{ARM_TOOLCHAIN_VERSION}'

# Pinned Raspberry Pi Pico SDK and picotool releases (RP2350 fixture).
PICO_SDK_VERSION = '2.2.0'
PICO_SDK_WIN_URL = f'https://github.com/raspberrypi/pico-sdk/archive/refs/tags/{PICO_SDK_VERSION}.zip'
PICO_SDK_WIN_SHA256 = '848afc05f3af55e475a083f2d0533ac3c845341eb4ea6a35acf77a0897be3f3c'
PICO_SDK_LINUX_URL = f'https://github.com/raspberrypi/pico-sdk/archive/refs/tags/{PICO_SDK_VERSION}.tar.gz'
PICO_SDK_LINUX_SHA256 = 'dbd8db79015aced4ef35cbaa88051b0d451775010d20202e1c7d2bee69c25b35'
PICO_SDK_LINUX_PREFIX = f'/opt/pico-sdk-{PICO_SDK_VERSION}'

PICOTOOL_WIN_TAG = 'v2.3.1-0'
PICOTOOL_WIN_VERSION = '2.3.1'
PICOTOOL_WIN_URL = (
    f'https://github.com/raspberrypi/pico-sdk-tools/releases/download/'
    f'{PICOTOOL_WIN_TAG}/picotool-{PICOTOOL_WIN_VERSION}-x64-win.zip'
)
PICOTOOL_WIN_SHA256 = '68730be0813f8f35be2cca147cf7f1572662d5dcf0f5ba468e02a6dd9e85db2b'

# Folders that no check reads unless its `reads_also` names them (docs: all of them;
# tools: .github; dup and lint: the code in all of them), and paths read only with `reads_docs`.
AGENT_FILES = ('plans', '.claude', '.agents')
NOT_CODE = (*AGENT_FILES, '.github')
DOCS = [':(exclude)docs', ':(exclude,glob)**/*.md']


class Unavailable(Exception):
    """A prerequisite of the check is missing on this machine."""


class GhcrError(Exception):
    """Querying GHCR for prebuilt CI image metadata failed."""


class Failed(Exception):
    def __init__(self, message, detail='', warned=False):
        super().__init__(message)
        self.detail = detail
        self.warned = warned


@dataclasses.dataclass
class Step:
    title: str
    argv: list
    cwd: Path = ROOT
    env: dict = None
    warning_free: bool = False  # fail on any "warning:" in the output, like CI
    kind: str = 'test'          # 'build' or 'test'; default 'test' is the safe choice
    inner_report: Path = None   # the summary.json of the validate.py this step runs (containers.py)

    def __post_init__(self):
        if self.kind not in STEP_KINDS:
            raise ValueError(f'invalid step kind: {self.kind!r}')


@dataclasses.dataclass
class Check:
    name: str
    about: str
    plan: object                 # (jobs) -> [Step]; raises Unavailable
    windows_only: bool = False
    nightly: bool = False        # only --only and a nightly or weekly workflow run it (static_analysis/D-43)
    reads_docs: bool = False
    reads_also: tuple = ()       # the NOT_CODE folders it does read
    build_dir: Path = None       # removed before a run that follows a warning
    inputs: tuple = None         # git pathspecs this check reads (None = whole repo)
    after: tuple = ()            # check names that must finish before this check starts
    locks: tuple = ()            # shared directory/cache lock names held while running
    artifacts_dir: str = None    # repo-relative output directory consumed by downstream checks
    artifacts_glob: tuple = ('**/*.deb',)
    reusable: bool = True        # False: its result also depends on more than the inputs, so each run runs it
    toolchain: tuple = ()        # workspace.py items it builds with; their paths join the pass fingerprint


@dataclasses.dataclass(frozen=True)
class CiJob:
    checks: tuple
    needs: tuple = ()
    inputs: tuple = ()  # pathspecs of the job's own steps that are not validate.py checks
    pr_checks: bool = True  # False: on a PR its checks don't select it (only its inputs or ci:full)
    draft: bool = True  # False: not on a draft PR, unless it is labelled ci:affected or ci:full


@dataclasses.dataclass(frozen=True)
class CiImage:
    key: str
    profile: str
    base: str
    stock: str
    dockerfile: str
    build_args: tuple
    arches: tuple
    jobs: tuple


def default_concurrency():
    return 'serial' if CI else 'builds'


def utc_now():
    return datetime.datetime.now(datetime.timezone.utc).isoformat()


def python():
    return Path(sys.executable).as_posix()


def worktree_key():
    return f'{ROOT.name}-{hashlib.sha256(str(ROOT).encode()).hexdigest()[:8]}'
