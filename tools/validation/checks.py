"""Check registry, input pathspecs, and check selection."""
import dup
import faults
import s3_images
from handbook.settings import KCONFIG_TARGETS
import version

from . import config, plans, workspace

VALIDATE_INPUTS = ('tools/validate.py', 'tools/validation')

# Per-check input pathspecs so unchanged subsystems reuse their last pass.
AUX_MOTOR_INPUTS = (
    'firmware/components/cascade', 'firmware/components/pid', 'firmware/components/velocity_estimator',
)
# The module hardware seams the aux runtime's SeamHal builds against (aux controller 9b).
AUX_SEAM_INPUTS = (
    'firmware/components/mod_motor/include/mod_motor/hardware.hpp',
    'firmware/components/mod_servo/include/mod_servo/hardware.hpp',
    # what those headers include
    'firmware/components/os_base/include/core_os/types.hpp',
    'firmware/components/core_os/include/core_os/hardware_open.hpp', 'firmware/components/pin_drive',
)
# The vendored fusion library that firmware/components/imu_fusion builds (imu_i2c I6).
IMU_FUSION_INPUTS = ('vendor/xio_fusion',)
# What vdev and the native tests build beside firmware/components: bus.sim's simulated aux and
# the fusion library.
SIM_INPUTS = ('aux_controller/common', 'aux_controller/bootloader', *IMU_FUSION_INPUTS)
# The raw smokes, which the HIL suite runs on vdev, with the frame reference.
RAW_SMOKE_INPUTS = (':(glob)firmware/test/uart_comm/*.py',)
# How the sanitizer builds are made and run.
SANITIZER_INPUTS = ('cmake', 'tools/sanitizers.py', 'tools/setup_linux.sh', *VALIDATE_INPUTS)
# What host/update is built from outside host/, and what its tests read besides: the vectors, and the Python
# readers that they compare it with.
UPDATE_LIBRARY_INPUTS = (
    'packaging/channels/package.schema.json', 'packaging/channels/index.schema.json', 'packaging/channels/keys.json',
    'vendor/monocypher', 'vendor/miniz', 'vendor/esp_serial_flasher',
)
UPDATE_TEST_INPUTS = (
    *UPDATE_LIBRARY_INPUTS, 'packaging/channels', 'tools/channel_index.py', 'tools/ed25519.py', 'tools/package_record.py',
    'tools/json_schema.py', 'tools/package_common.py', 'tools/version.py',
)
HOST_COMMON_INPUTS = (
    *UPDATE_LIBRARY_INPUTS, 'host/update',
    'host/superbuild', 'host/cmake', 'host/libdrivelink', 'host/config_yaml', 'host/vdev', 'host/cli', 'host/test',
    'protocol', 'hwcaps', 'firmware/components', *SIM_INPUTS, *RAW_SMOKE_INPUTS,
    'firmware/test/native/third_party/doctest', 'cmake', 'VERSION', 'LICENSE', 'NOTICE', *VALIDATE_INPUTS,
)
FW_PROJECT_INPUTS = (
    config.FW_S3, 'firmware/components', 'firmware/platforms/esp_idf', 'protocol', 'hwcaps',
    'cmake', 'tools/stamp_app_descriptor.py', 'tools/s3_images.py', 'VERSION',
    'aux_controller/common/include',  # the claim table of mod_aux_link
    *IMU_FUSION_INPUTS, *VALIDATE_INPUTS,
)
FW_APP_INPUTS = (*FW_PROJECT_INPUTS, f':(exclude){config.FW_S3}/notices')
FW_BENCH_BUILD = f'{config.FW_S3}/build_bench'  # bench_fw.py's folder of the generic bench image
# What the smoke tests in QEMU read: the S3 images, the runner, the scripts with the modules
# they load, and the code that flashes over a cable, whose tests they are. The rest of the host library and the
# CLI, which they also use, is left out on purpose (simulation/D-47): a change to those alone has its own tests, and
# would run this job on every host PR.
QEMU_S3_INPUTS = (
    *FW_APP_INPUTS, 'tools/package_fw.py', 'tools/package_common.py', 'tools/bench_fw.py',
    'tools/qemu_s3.py', 'tools/qemu_s3.json', 'tools/qemu_s3_older.json', 'tools/emulator_run.py', 'tools/pinned_download.py',
    'tools/setup_linux.sh',  # the packages that the CLI is built with
    'host/test/hardware_smoke.py', 'host/test/capture_smoke.py', 'host/test/motor_smoke.py',
    'host/test/older_core_smoke.py', 'host/test/ota_smoke.py', 'host/test/ota_fixture.py',
    *(f'host/test/bench/{module}.py' for module in (
        '__init__', 'boards', 'cli', 'console', 'endpoints', 'evidence', 'feed', 'fixture', 'h723_pins', 'inventory',
        'layout', 'lock', 'measured_fixture', 'ota_return', 'runner', 'scenario', 'stacks', 'swd', 'swd_dump',
        'vdev', 'wait')),
    'firmware/test/uart_comm/smoke_core_firmware.py', 'firmware/test/uart_comm/protocol.py',
    'host/test/cable_qemu_smoke.py', 'host/test/fake_rom.py', 'packaging/channels/keys.json',
    *(f'host/update/src/{name}' for name in ('board_port.cpp', 'board_port.hpp', 'rom_loader.cpp', 'rom_loader.hpp', 'serial_rom.cpp',
                                             'serial_rom.hpp')),
    'host/update/esp_serial_flasher', 'vendor/esp_serial_flasher',
)
# What a package record is made with: it reads the version numbers in the code and the boards' names.
RECORD_INPUTS = (
    'tools/package_record.py', 'tools/json_schema.py', 'tools/package_common.py', 'tools/version.py',
    'packaging/channels/package.schema.json', 'hwcaps/defs', 'host/libdrivelink/include/drivelink/agent.hpp',
    'protocol/include', 'firmware/components/core/include/core/config_blob.hpp',
)
# What every firmware package is made with (tools/firmware_package.py).
PACKAGE_INPUTS = (*RECORD_INPUTS, 'LICENSE', 'NOTICE', 'tools/firmware_package.py', 'tools/stamp_h723_descriptor.py')

# What the H723 loader and app builds read. fw_update is the loader's update engine and the
# app's OTA backend; the stamper runs as a post-build step. The app also compiles core, diag
# and the module types it registers.
H723_INPUTS = (
    config.FW_H723, 'firmware/platforms/stm32', 'firmware/components/core_os', 'firmware/components/fw_update',
    'firmware/components/link', 'firmware/components/rtos_util', 'firmware/components/core',
    'firmware/components/diag', 'firmware/components/mod_mock', 'firmware/components/mod_motor',
    'firmware/components/mod_servo', 'firmware/components/mod_imu_i2c', 'firmware/components/imu_fusion',
    'firmware/components/cascade',
    'firmware/components/pid', 'firmware/components/velocity_estimator',
    # the bus types, the aux link and its claim table (M11)
    'firmware/components/bus_master', 'firmware/components/mod_bus', 'firmware/components/mod_aux_link',
    'aux_controller/common', 'protocol', 'vendor', 'hwcaps', 'cmake',
    'VERSION', 'tools/stamp_h723_descriptor.py', 'tools/setup_linux.sh', *VALIDATE_INPUTS,
    'firmware/components/module_catalog', 'firmware/components/pin_drive', 'firmware/components/os_base',
)
# What of the H723 builds the scenarios in Renode take.
H723_IMAGES = ('*.bin', '*.bin.mode', 'CMakeCache.txt',
               'startup-*/*.bin', 'startup-*/*.bin.mode', 'startup-*/CMakeCache.txt')
# What they read: the images, the seed with what it links, and the runner, which loads much of tools/ through bench_fw.py.
# The host library and the CLI are left out as for qemu-s3.
RENODE_H723_INPUTS = (
    *H723_INPUTS, f':(exclude){config.FW_H723}/notices', 'firmware/test/native/h723_kv_seed',
    'firmware/test/native/CMakeLists.txt', 'tools', 'host/test/bench',
)
# What the F411 aux build reads: the platform, the components it builds (link, rtos_util,
# os_base, core_os's interface) and the module headers module_adapters compiles.
AUX_F411_INPUTS = (
    config.AUX_F411, 'firmware/platforms/stm32',
    # the aux link (9c): aux_common with its motor control and the runtime
    'aux_controller/common', 'aux_controller/runtime', *AUX_MOTOR_INPUTS,
    # the bootloader images (10a): its pure part, fw_update's flash interface,
    # CRC-32 and descriptor check, and the descriptor stamper
    'aux_controller/bootloader', 'firmware/components/fw_update', 'tools/stamp_h723_descriptor.py',
    'firmware/components/core_os', 'firmware/components/os_base', 'firmware/components/link',
    'firmware/components/rtos_util', 'firmware/components/mod_motor/include', 'firmware/components/mod_servo/include',
    'firmware/components/mod_aux_link/include', 'firmware/components/pin_drive', 'protocol', 'hwcaps', 'cmake',
    'vendor/cmsis_core', 'vendor/cmsis_device_f4', 'vendor/stm32f4xx_hal_driver', 'vendor/freertos_kernel',
    'vendor/tinyusb',
    'VERSION', 'tools/setup_linux.sh', *VALIDATE_INPUTS,
)

# What the duplication gate scans: every file in a format jscpd reads, less the
# vendored and generated folders tools/dup/jscpd.json ignores, and its own files.
DUP_OWN_INPUTS = ('tools/dup.py', 'tools/dup', 'tools/tests/dup', 'tools/requirements-dev.txt',
                  '.github/workflows/dup.yml')      # its tests read the workflow
DUP_INPUTS = (
    *(f':(glob)**/*{suffix}' for suffix in dup.SCANNED_SUFFIXES), *DUP_OWN_INPUTS,
    *(f':(exclude){folder}' for folder in dup.ignored_folders() if not folder.startswith(DUP_OWN_INPUTS)),
)

# What lint reads: every source file, for the suppressions, and the scripts without a suffix. A
# pathspec can't name those, so this is the whole tree less the vendored code (tools/lint.py,
# VENDORED), the documents and the formats lint has no rule for.
LINT_INPUTS = (
    '.', ':(exclude)vendor', ':(exclude)firmware/test/native/third_party',
    *(f':(exclude,glob)**/*{suffix}' for suffix in ('.md', '.mdx', '.json', '.csv', '.xml', '.astro', '.css',
                                                    '.svg', '.png', '.ttf')),
)

# What clang-tidy reads: the product files, what they include, and the CMake files of the builds that
# tools/tidy.py configures. Whole folders, since a product file that no build compiles fails it too, but not
# what only ESP-IDF builds read. The fixture's and the host's sources belong to the native tests: CMake fails
# without them.
CLANG_TIDY_TOOL = ('.clang-tidy', 'tools/tidy.py', 'tools/tidy.json', 'tools/pinned_download.py', 'tools/lint.py',
                   'tools/setup_linux.sh', *VALIDATE_INPUTS)
CLANG_TIDY_INPUTS = (
    'firmware', ':(exclude)firmware/platforms/esp_idf', f':(exclude){config.FW_S3}', ':(exclude)firmware/test/uart_comm',
    'aux_controller', ':(exclude)aux_controller/runtime/idf', ':(exclude)aux_controller/targets/esp32s3/main',
    ':(exclude)aux_controller/targets/esp32s3/CMakeLists.txt', ':(exclude,glob)aux_controller/targets/esp32s3/sdkconfig.*',
    f':(exclude){config.FW_H723}/notices', f':(exclude){config.AUX_F411}/notices',
    'fixture/common', 'fixture/test/native', ':(glob)host/libdrivelink/src/allocation_*.cpp',
    'host/test/test_allocation_solver.cpp',
    'protocol', 'hwcaps', 'vendor', 'cmake', 'VERSION', *CLANG_TIDY_TOOL,
)
# The same for the host and the ROS packages. Their tests and the QML are not analysed, and host-linux and ros
# fail when CMake misses one of those files.
CLANG_TIDY_HOST_INPUTS = (
    'host', ':(exclude)host/ros', ':(exclude)host/test', ':(exclude)host/gui/tests', ':(exclude,glob)host/**/*.qml',
    'protocol', 'hwcaps', 'firmware/components', *SIM_INPUTS, *UPDATE_LIBRARY_INPUTS, 'cmake', 'VERSION', 'LICENSE', 'NOTICE',
    *CLANG_TIDY_TOOL,
)
CLANG_TIDY_ROS_INPUTS = (
    'host/ros', ':(exclude,glob)host/ros/*/test/**', 'host/libdrivelink', 'host/cmake', 'protocol', 'hwcaps', 'cmake',
    'VERSION', 'LICENSE', 'NOTICE', 'tools/tidy_ros.cmake', *CLANG_TIDY_TOOL,
)

# What tools/codeql.py reads for a pull request's languages, and for the C++.
CODEQL_TOOL = ('tools/codeql.py', 'tools/codeql.json', 'tools/pinned_download.py', 'tools/lint.py', *VALIDATE_INPUTS)
CODEQL_INPUTS = (
    *(f':(glob)**/*{suffix}' for suffix in ('.py', '.js', '.mjs', '.cjs', '.jsx', '.ts', '.tsx', '.html')),
    ':(glob)**/package.json', ':(glob)**/tsconfig.json', '.github/workflows', '.github/actions',
    ':(exclude)vendor', ':(exclude)guide/vendor', ':(exclude)firmware/test/native/third_party', *CODEQL_TOOL,
)
CODEQL_CPP_INPUTS = (
    *(f':(glob)**/*{suffix}' for suffix in ('.c', '.cc', '.cpp', '.cxx', '.h', '.hh', '.hpp', '.hxx')), *CODEQL_TOOL,
)

# The tool, the catalog and every file that an entry names. Without those names every change selects the check.
FAULTS_NAMED = faults.named_files()
FAULTS_INPUTS = None if FAULTS_NAMED is None else ('tools/faults.py', 'tools/faults', *FAULTS_NAMED,
                                                          'tools/setup_linux.sh', *VALIDATE_INPUTS)

# The workspace.py items each check builds with (their paths join the pass fingerprint).
QT_KIT = ('qt.root', 'qt.tools')
HOST_WIN_TOOLS = (*QT_KIT, 'qt.lld')  # the linker joins the fingerprint: lld or GNU ld
NATIVE_TOOLS = ('qt.tools', 'msys2.ucrt_bin')
FAULTS_TOOLS = (*QT_KIT, 'msys2.ucrt_bin')
IDF_TOOLS = ('esp_idf.path', 'esp_idf.tools_path', 'esp_idf.python')

# Inputs read when Guide preparation generates the two handbook sections.
HANDBOOK_GUIDE_INPUTS = (
    'tools/handbook', 'tools/hwcaps', 'hwcaps/defs', 'vendor/stm32_open_pin_data', *KCONFIG_TARGETS,
    *(f'{config.FW_S3}/{path}' for path in ('sdkconfig.defaults', *filter(None, s3_images.IMAGES.values()))),
    f'{config.FW_H723}/memory_map.json', f'{config.FW_H723}/platform.json',
    'firmware/components/core_os/capture_limits.json',
)

# What the tests of the scripts and generators read (tools/unit_tests.py). Those that read
# most of the tree are in tools/tests/repo, which gen and docs run (ci_gate/D-18).
TOOLS_INPUTS = (
    'tools', *(f':(exclude)tools/tests/{folder}' for folder in ('dup', 'hil', 'repo')),
    # the CI workflows and actions, the editor tasks, and the docs the tools quote or check
    '.github', ':(glob).vscode/*.json', f'{plans.VSCODE_EXTENSION}/package.json', 'docs/development.md', 'docs/setup.md', 'docs/workspace.example.toml', 'guide/.nvmrc',
    # what the generators read and write
    'protocol/defs', 'protocol/include/drivelink/protocol/gen', 'host/data', 'hwcaps', 'docs/protocol', 'docs/boards',
    *(path for path in HANDBOOK_GUIDE_INPUTS if not path.startswith('tools/')),
    # what the compiler policy covers (test_cmake_warnings.py): every CMake file and the firmware's headers
    'cmake', *(f':(glob){folder}/**/{name}' for folder in ('aux_controller', 'firmware', 'fixture', 'host', 'protocol')
               for name in ('CMakeLists.txt', '*.cmake')),
    *(f':(glob){folder}/**/*{suffix}' for folder in ('aux_controller', 'firmware') for suffix in ('.hpp', '.h')),
    # what the packagers, the bench tools and version.py read
    'LICENSE', 'NOTICE', 'VERSION', 'packaging', *version.PACKAGE_XML, *version.CMAKE_PROJECTS, *version.CMAKE_PROJECT_VER,
    *version.VERSION_SOURCES, f'{config.FW_S3}/partitions.csv', f'{config.FW_S3}/notices', f'{config.FW_H723}/notices',
    f'{config.FW_H723}/linker/loader.ld',
    'firmware/test/uart_comm/sdkconfig.defaults', 'firmware/test/uart_comm/smoke_h723_cdc.py',
    'firmware/test/uart_comm/smoke_protocol_firmware.py', 'firmware/test/uart_comm/protocol.py',
    'host/agent/deploy', 'host/cli/deploy', 'host/cmake', 'host/gui/installer', 'host/superbuild/CMakePresets.json', 'host/test/bench',
    # only checked to exist
    'guide/screenshots.json', 'host/gui/theme/gen_theme.py', 'host/test/installed_gui_smoke.py',
    'host/test/installed_packages_smoke.py',
)

CHECKS = [
    config.Check('gen', 'generated files and Theme, decision IDs and other rules of the whole tree, '
                 'Python frame reference', plans.plan_gen, reads_docs=True),
    config.Check('tools', 'tests of the scripts and generators', plans.plan_tools, reads_docs=True,
                 reads_also=('.github',), inputs=TOOLS_INPUTS),
    config.Check('hil-unit', 'hardware-free bench library, pytest harness and runner tests',
                 plans.plan_hil_unit,
                 inputs=('host/test', 'tools/hil.py', 'tools/hilrun', 'tools/bench_fw.py', 'tools/s3_images.py',
                         'tools/h723_ota.py', 'tools/wsl_serial.py', 'tools/tests/hil', *VALIDATE_INPUTS, 'docs/bench.example.toml',
                         'tools/faults/cases.yaml',
                         'firmware/test/uart_comm', f'{config.FW_S3}/partitions.csv', 'protocol',
                         # the inventory test reads the S3 board's generated pin table, and the
                         # H723 pin test the WeAct board, its MCU and the vendor pin data
                         'hwcaps/defs/boards', 'hwcaps/defs/mcus', 'tools/hwcaps/stm32_xml.py',
                         'vendor/stm32_open_pin_data')),
    config.Check('vscode', 'the VS Code extension of the hardware tests: types, tests in Node, and one in a real VS Code '
                 'against a fake runner', plans.plan_vscode,
                 inputs=(plans.VSCODE_EXTENSION, 'tools/tests/hil/events.jsonl', 'tools/tests/hil/list.json',
                         *VALIDATE_INPUTS)),
    # Its component test reads the scanned files of every folder, docs and .github included.
    config.Check('dup', 'duplication gate: jscpd against tools/dup/baseline.yaml, and its tests', plans.plan_dup,
                 reads_docs=True, reads_also=config.NOT_CODE, inputs=DUP_INPUTS, toolchain=('dup.jscpd',)),
    config.Check('lint', 'Python, shell and workflow lint (ruff, shellcheck, actionlint, zizmor), and suppressions '
                 'without a rule or a reason', plans.plan_lint,
                 reads_docs=True, reads_also=config.NOT_CODE, inputs=LINT_INPUTS,
                 toolchain=tuple(workspace.LINT_PACKAGES)),
    config.Check('codeql', "CodeQL's security rules on the Python, the JavaScript and TypeScript, and the workflows "
                 '(through WSL on Windows)', plans.plan_codeql,
                 reads_docs=True, reads_also=config.NOT_CODE, inputs=CODEQL_INPUTS),
    config.Check('layers', 'firmware layers and banned calls: tools/layers.py against tools/layers.yaml, and its tests',
                 plans.plan_layers,
                 inputs=('firmware/components', 'firmware/platforms', 'firmware/targets', 'aux_controller',
                         ':(exclude)aux_controller/test', 'protocol', 'hwcaps', 'cmake',
                         'tools/layers.py', 'tools/layers.yaml', 'tools/tests/test_layers.py', *VALIDATE_INPUTS)),
    config.Check('clang-tidy', 'clang-tidy on the C++ of the firmware, the aux firmware, protocol/ and hwcaps/, in the '
                 'native and the STM32 builds', plans.plan_clang_tidy, inputs=CLANG_TIDY_INPUTS,
                 locks=('build/tidy',), toolchain=NATIVE_TOOLS),
    config.Check('clang-tidy-host', 'clang-tidy on the C++ of the host, in the Linux build with the GUI and the agent '
                 '(through WSL on Windows)', plans.plan_clang_tidy_area('host', 'host'), inputs=CLANG_TIDY_HOST_INPUTS,
                 locks=('build/tidy', 'linux-deps')),
    config.Check('clang-tidy-ros', 'clang-tidy on the C++ of the ROS 2 packages (Lyrical through WSL on Windows)',
                 plans.plan_clang_tidy_area('ros', 'ros'), inputs=CLANG_TIDY_ROS_INPUTS,
                 locks=('build/tidy', 'linux-deps')),
    # Every Markdown file but the guide's (the decision logs and their index included), and all of
    # the skills' files and .github, which gen doesn't read. gen covers the rest: tools/tests/repo/code runs
    # this check on the tree (guide/CLAUDE.md, a new component without a README, a bare decision ID
    # in code, an index that a citation in code made stale; handbook/D-34).
    config.Check('docs', 'agent docs: links and anchors, AGENTS.md symlinks, component READMEs, the index, '
                         'decision IDs and their index',
                 plans.plan_docs, reads_docs=True, reads_also=config.NOT_CODE,
                 inputs=(':(glob)**/*.md', '.claude', '.agents', '.github', '.mcp.json', '.codex', ':(exclude)guide', ':(exclude,glob)vendor/*/**',
                         'tools/agent_docs.py', 'tools/agent_docs.yaml', 'tools/decisions.py',
                         'tools/phases.py', 'tools/hwchecks.py', 'tools/pr.py', 'tools/github_rest.py',
                         'tools/cloud_setup.sh',
                         'tools/tests/repo/records', *VALIDATE_INPUTS)),
    config.Check('guide', 'user guide build, search, links and unit tests', plans.plan_guide, reads_docs=True,
                 reads_also=('plans',),
                 inputs=('guide', 'protocol/defs', 'tools/gen', 'tools/genlib', 'tools/guide.py', 'tools/s3_images.py',
                         'tools/version.py', 'tools/decisions.py', 'tools/phases.py', 'tools/pr.py', 'tools/github_rest.py', 'docs/decisions',
                         ':(glob)plans/*/decisions.md', ':(glob)plans/*/decisions/*.md',
                         'tools/setup_linux.sh', 'tools/dev.py', *VALIDATE_INPUTS, 'host/gui/theme', 'packaging/apt',
                         'VERSION', 'LICENSE', 'NOTICE', *HANDBOOK_GUIDE_INPUTS)),
    config.Check('native', 'native unit tests (firmware/test/native)', plans.plan_native,
                 inputs=('firmware/test/native', 'firmware/components', 'firmware/platforms/stm32',
                         'fixture/common', 'fixture/test/native',
                         'host/libdrivelink/include', ':(glob)host/libdrivelink/src/allocation_*',
                         'host/test/test_allocation_solver.cpp',
                         'protocol', 'hwcaps', *SIM_INPUTS, 'aux_controller/test/support',
                         # the flash fake its update driver tests share
                         'aux_controller/test/native/tests/bootloader_fakes.hpp',
                         'cmake', 'tools/gen', 'tools/hwcaps', 'tools/genlib', 'vendor/littlefs', 'vendor/cmsis_device_f4',
                         'tools/setup_linux.sh', *VALIDATE_INPUTS),
                 toolchain=NATIVE_TOOLS),
    config.Check('aux-native', 'aux firmware native tests (aux_controller/test/native)', plans.plan_aux_native,
                 inputs=('aux_controller', 'protocol', 'firmware/test/native/third_party/doctest',
                         # the bootloader's pure part builds on fw_update (10a)
                         'firmware/components/fw_update',
                         *AUX_MOTOR_INPUTS, *AUX_SEAM_INPUTS,
                         'hwcaps', 'tools/hwcaps', 'tools/genlib',
                         # the F411 target's clock plan shares the H723's checks
                         'firmware/platforms/stm32/boot/include/stm32_boot/clock_plan_checks.hpp',
                         # the F411 bootloader hands its updater the shared vector table check
                         'firmware/platforms/stm32/boot/include/stm32_boot/app_vector.hpp',
                         'firmware/platforms/stm32/boot/src/app_vector.cpp',
                         # the F411 board limits are checked against the TIM driver's math
                         'firmware/platforms/stm32/tim/include/stm32_tim/tim_math.hpp',
                         'firmware/platforms/stm32/tim/src/tim_math.cpp',
                         'cmake', 'VERSION', 'tools/setup_linux.sh', *VALIDATE_INPUTS),
                 toolchain=NATIVE_TOOLS),
    # Few entries and few files, so most changes don't select it. faults-all covers the rest of what the builds read.
    config.Check('faults', 'the planted faults that a change touches: each must make its tests fail',
                 plans.plan_faults('--changed'), inputs=FAULTS_INPUTS, locks=('linux-deps',), toolchain=FAULTS_TOOLS,
                 reusable=False),   # the commit it compares with and the rest of the builds count too
    config.Check('host-win', 'host build and tests, Qt MinGW', plans.plan_host_win, windows_only=True,
                 inputs=('host', ':(exclude)host/ros', ':(exclude)host/agent', *UPDATE_TEST_INPUTS, 'tools/package_win.py', 'protocol', 'hwcaps',
                         'firmware/components', *SIM_INPUTS, *RAW_SMOKE_INPUTS,
                         'firmware/test/native/third_party/doctest',
                         'cmake', 'VERSION', 'LICENSE', 'NOTICE', 'tools/setup_windows.py', *VALIDATE_INPUTS),
                 toolchain=HOST_WIN_TOOLS),
    config.Check('installer', 'Release staging, self-contained smoke and Inno Setup installer',
                 plans.plan_installer, windows_only=True,
                 inputs=('host', ':(exclude)host/ros', ':(exclude)host/agent', ':(exclude)host/test',
                         *UPDATE_LIBRARY_INPUTS, 'protocol', 'hwcaps', 'firmware/components', *SIM_INPUTS, 'cmake',
                         'VERSION', 'LICENSE', 'NOTICE',
                         'tools/package_win.py', *RECORD_INPUTS, 'tools/setup_windows.py',
                         'tools/version.py', *VALIDATE_INPUTS),
                 toolchain=QT_KIT),
    config.Check('host-linux', 'host build and tests, Linux (through WSL on Windows)', plans.plan_host_linux,
                 inputs=('host', ':(exclude)host/ros', *UPDATE_TEST_INPUTS, 'protocol', 'hwcaps', 'firmware/components',
                         *SIM_INPUTS, *RAW_SMOKE_INPUTS,
                         'firmware/test/native/third_party/doctest',
                         'cmake', 'VERSION', 'LICENSE', 'NOTICE', 'tools/setup_linux.sh', *VALIDATE_INPUTS),
                 locks=('linux-deps',)),
    config.Check('agent', 'agent build, unit and integration tests (through WSL on Windows)', plans.plan_agent,
                 inputs=(*HOST_COMMON_INPUTS, 'host/agent', 'tools/setup_linux.sh'),
                 locks=('linux-deps',)),
    config.Check('deb', 'Linux release, staged smoke and the .deb packages (through WSL on Windows)', plans.plan_deb,
                 inputs=('host', ':(exclude)host/ros', ':(exclude)host/test', *UPDATE_LIBRARY_INPUTS, 'protocol', 'hwcaps',
                         'firmware/components', *SIM_INPUTS, 'cmake', 'VERSION', 'LICENSE', 'NOTICE',
                         'tools/package_linux.py', *RECORD_INPUTS,
                         'tools/setup_linux.sh', *VALIDATE_INPUTS),
                 locks=('linux-deps',), artifacts_dir='build/deb', artifacts_glob=('*.deb',)),
    config.Check('apt-repo', 'apt repository from the .deb packages, checked by apt (through WSL on Windows)',
                 plans.plan_apt_repo,
                 inputs=('host', ':(exclude)host/ros', ':(exclude)host/test', *UPDATE_LIBRARY_INPUTS, 'protocol', 'hwcaps',
                         'firmware/components', *SIM_INPUTS, 'cmake', 'VERSION', 'LICENSE', 'NOTICE',
                         'packaging/apt', 'tools/package_linux.py', 'tools/package_common.py', 'tools/apt_repo.py',
                         'tools/version.py', 'tools/setup_linux.sh', *VALIDATE_INPUTS),
                 after=('deb',)),
    config.Check('ros', 'drivelink_hardware: colcon build and tests on ROS 2 (Lyrical through WSL on Windows)',
                 plans.plan_ros,
                 inputs=(*HOST_COMMON_INPUTS, 'host/agent', 'host/ros',
                         'tools/ros_check.sh', 'tools/ros.Dockerfile', 'tools/setup_linux.sh', 'tools/version.py'),
                 locks=('linux-deps',)),
    config.Check('ros-jazzy', 'drivelink_hardware: the ros check on ROS 2 Jazzy in Docker (ros:jazzy)',
                 plans.plan_ros_jazzy,
                 inputs=(*HOST_COMMON_INPUTS, 'host/agent', 'host/ros',
                         'tools/ros_check.sh', 'tools/ros.Dockerfile', 'tools/setup_linux.sh', 'tools/version.py'),
                 locks=('docker-ros-jazzy',)),
    config.Check('ros-deb', 'Bloom Debian packages for Jazzy and Lyrical in Docker', plans.plan_ros_deb,
                 inputs=('protocol', 'hwcaps', 'host/libdrivelink', 'host/ros', 'host/cmake/Dependencies.cmake',
                         'host/cmake/SharedDeps.cmake',
                         'host/notices', 'cmake', 'VERSION', 'LICENSE', 'NOTICE',
                         'tools/package_ros.py', 'tools/ros_packages.py', 'tools/package_linux.py', 'tools/package_record.py',
                         'tools/json_schema.py',
                         'tools/package_common.py', 'tools/apt_repo.py', 'tools/version.py',
                         'tools/setup_linux.sh', 'tools/ros.Dockerfile', *VALIDATE_INPUTS),
                 artifacts_dir='build/ros-debs', artifacts_glob=('**/*.deb',)),
    config.Check('ros-deb-install', 'install the signed ROS packages and run the packaged launch in Docker',
                 plans.plan_ros_deb_install,
                 inputs=('host', *UPDATE_LIBRARY_INPUTS, 'protocol', 'hwcaps', 'firmware/components', *SIM_INPUTS, 'cmake',
                         'VERSION', 'LICENSE', 'NOTICE', 'packaging/apt',
                         'tools/package_linux.py', 'tools/package_ros.py', 'tools/ros_packages.py',
                         *RECORD_INPUTS, 'tools/apt_repo.py',
                         'tools/setup_linux.sh', 'tools/ros.Dockerfile', *VALIDATE_INPUTS),
                 after=('deb', 'ros-deb'),
                 locks=('docker-ros-jazzy',)),
    # Each IDF app is built from inside its directory, so every relative path
    # (build dir, sdkconfig, defaults files) resolves against the app.
    config.Check('fw-s3', 'ESP32-S3 firmware build (generic image), zero warnings', plans.plan_fw_image('generic'),
                 build_dir=s3_images.build_dir('generic'), inputs=FW_APP_INPUTS,
                 locks=(s3_images.build_dir('generic', config.FW_S3).as_posix(),),
                 toolchain=IDF_TOOLS),
    # The XiP images, each with its fragment in its own build directory
    # (fw-s3-package builds them there too, hence the locks). Local only: CI
    # builds every image in fw-s3-package.
    *(config.Check(f'fw-s3-{image}', f'ESP32-S3 firmware build ({image} image), zero warnings',
                   plans.plan_fw_image(image),
                   build_dir=s3_images.build_dir(image), inputs=FW_APP_INPUTS,
                   locks=(s3_images.build_dir(image, config.FW_S3).as_posix(),),
                   toolchain=IDF_TOOLS)
      for image, fragment in s3_images.IMAGES.items() if fragment is not None),
    config.Check('fw-s3-hil-app', 'ESP32-S3 HIL test app build, zero warnings',
                 plans.plan_fw_s3_hil_app,
                 build_dir=config.ROOT / 'firmware/test/uart_comm/build',
                 inputs=('firmware/test/uart_comm', 'firmware/components', 'protocol',
                         'firmware/platforms/esp_idf/uart_comm', 'firmware/platforms/esp_idf/rtos_util',
                         'firmware/platforms/esp_idf/os_base',
                         'cmake', 'tools/s3_images.py', 'VERSION', *VALIDATE_INPUTS),
                 toolchain=IDF_TOOLS),
    config.Check('aux-s3', 'ESP32-S3 aux target builds (SPI and I2C at 400/100 kHz), zero warnings, and their packages',
                 plans.plan_aux_s3,
                 build_dir=config.ROOT / 'aux_controller/targets/esp32s3/build',
                 inputs=('aux_controller/targets/esp32s3', 'aux_controller/common', 'aux_controller/runtime',
                         'protocol', 'hwcaps', *AUX_MOTOR_INPUTS, *AUX_SEAM_INPUTS,
                         'firmware/components/mod_aux_link/include/mod_aux_link/reset_line.hpp',
                         'firmware/platforms/esp_idf/module_seams', 'firmware/platforms/esp_idf/module_adapters_idf',
                         'firmware/platforms/esp_idf/motor_hal', 'firmware/platforms/esp_idf/rotary_encoder_hal',
                         'firmware/platforms/esp_idf/servo_hal', 'firmware/components/rtos_util',
                         'firmware/components/os_base', 'firmware/platforms/esp_idf/rtos_util',
                         'firmware/platforms/esp_idf/os_base',
                         'cmake', 'tools/s3_images.py', 'VERSION', *VALIDATE_INPUTS,
                         'tools/stamp_app_descriptor.py', 'tools/package_fw.py', f'{config.FW_S3}/notices', *PACKAGE_INPUTS),
                 toolchain=IDF_TOOLS),
    config.Check('fw-s3-package', 'ESP32-S3 release packages of the three images (merged image, parts, '
                 'OTA app, notices, zip; app at most 75 % of its slot)',
                 plans.plan_fw_package,
                 inputs=(*FW_PROJECT_INPUTS, 'tools/package_fw.py', *PACKAGE_INPUTS),
                 locks=tuple(s3_images.build_dir(image, config.FW_S3).as_posix() for image in s3_images.IMAGES),
                 artifacts_dir='build/firmware', artifacts_glob=('drivelink-firmware-*/*',),
                 toolchain=IDF_TOOLS),
    config.Check('fw-s3-bench', 'ESP32-S3 generic bench image build (tools/bench_fw.py bench), zero warnings',
                 plans.plan_fw_bench,
                 build_dir=config.ROOT / FW_BENCH_BUILD, inputs=(*FW_APP_INPUTS, 'tools/bench_fw.py'),
                 locks=(FW_BENCH_BUILD,), artifacts_dir=FW_BENCH_BUILD,
                 artifacts_glob=('*.bin', 'flasher_args.json', 'bootloader/*.bin', 'partition_table/*.bin'),
                 toolchain=IDF_TOOLS),
    config.Check('qemu-s3', "nine smoke tests on the generic ESP32-S3 images in Espressif's QEMU, tools/qemu_s3.py "
                 '(through WSL on Windows)', plans.plan_qemu_s3,
                 inputs=QEMU_S3_INPUTS, after=('fw-s3-package', 'fw-s3-bench'),
                 locks=('linux-deps', FW_BENCH_BUILD)),
    config.Check('fw-h723', 'STM32H723 loader and firmware builds, zero warnings',
                 plans.plan_fw_h723,
                 build_dir=config.ROOT / config.FW_H723 / 'build',
                 inputs=(*H723_INPUTS, f':(exclude){config.FW_H723}/notices'),
                 locks=(f'{config.FW_H723}/build',), artifacts_dir=f'{config.FW_H723}/build',
                 artifacts_glob=H723_IMAGES, toolchain=('qt.tools',)),
    config.Check('fw-h723-package', 'STM32H723 package (loader, app, record, notices; ELFs apart)',
                 plans.plan_fw_h723_package,
                 inputs=(*H723_INPUTS, 'tools/package_h723.py', *PACKAGE_INPUTS),
                 locks=(f'{config.FW_H723}/build',), toolchain=('qt.tools',)),
    config.Check('aux-f411', 'STM32F411 aux builds (the SPI aux, IWDG hang, I2C 400 kHz and I2C 100 kHz images, '
                 'each with its bus\'s bootloader: boot_spi or boot_i2c), zero warnings, each in its flash region, '
                 'and the packages of the normal ones',
                 plans.plan_aux_f411,
                 build_dir=config.ROOT / config.AUX_F411 / 'build',
                 inputs=(*AUX_F411_INPUTS, 'tools/package_f411.py', *PACKAGE_INPUTS),
                 locks=(f'{config.AUX_F411}/build',), toolchain=('qt.tools',)),
    config.Check('fixture', 'RP2350 HIL fixture firmware build, zero warnings',
                 plans.plan_fixture,
                 build_dir=config.ROOT / config.FIXTURE_DIR / 'build',
                 inputs=(config.FIXTURE_DIR, f':(exclude){config.FIXTURE_DIR}/notices',
                         'vendor/tinyusb', 'cmake',
                         'tools/bin2uf2.py', 'VERSION', 'tools/setup_linux.sh', *VALIDATE_INPUTS),
                 toolchain=NATIVE_TOOLS),
    # Weekly (.github/workflows/codeql.yml).
    config.Check('codeql-cpp', "CodeQL's security rules on the C++, without a build (through WSL on Windows)",
                 plans.plan_codeql_cpp, nightly=True, inputs=CODEQL_CPP_INPUTS),
    # The nightly checks (.github/workflows/sanitizers.yml).
    config.Check('san-native', 'native and aux native tests with the address and undefined-behaviour sanitizers '
                 '(through WSL on Windows)', plans.plan_san_native, nightly=True,
                 inputs=('firmware', 'aux_controller', 'fixture', 'protocol', 'hwcaps', 'host/libdrivelink', 'host/test',
                         'vendor', 'tools/gen', 'tools/hwcaps', 'tools/genlib', 'VERSION', *SANITIZER_INPUTS)),
    config.Check('san-host', 'host and agent tests with the address and undefined-behaviour sanitizers '
                 '(through WSL on Windows)', plans.plan_san_host, nightly=True,
                 inputs=(*HOST_COMMON_INPUTS, *UPDATE_TEST_INPUTS, 'host/agent', 'host/data', *SANITIZER_INPUTS), locks=('linux-deps',)),
    config.Check('san-thread', 'host library unit and concurrency tests with the thread sanitizer '
                 '(through WSL on Windows)', plans.plan_san_thread, nightly=True,
                 inputs=(*HOST_COMMON_INPUTS, 'host/data', *SANITIZER_INPUTS), locks=('linux-deps',)),
    # Nightly too (.github/workflows/faults.yml).
    config.Check('faults-all', 'every planted fault of the catalog: each must make its tests fail',
                 plans.plan_faults('--all'), nightly=True,
                 inputs=('firmware', 'aux_controller', 'fixture', 'protocol', 'hwcaps', 'host', ':(exclude)host/ros',
                         'vendor', 'cmake', 'tools', 'VERSION', 'LICENSE', 'NOTICE'),
                 locks=('linux-deps',), toolchain=FAULTS_TOOLS),
    # Nightly too (.github/workflows/renode.yml).
    config.Check('renode-h723', 'update, rollback and recovery of the real STM32H723 loader and app in Renode, '
                 'tools/renode_h723.py (through WSL on Windows)', plans.plan_renode_h723, nightly=True,
                 inputs=RENODE_H723_INPUTS, after=('fw-h723',), locks=('linux-deps', f'{config.FW_H723}/build')),
]


# The check before a push (ci_gate/D-2): about a minute, on every OS, with no compiler.
QUICK = ('gen', 'dup', 'lint', 'layers', 'docs')


def check_pathspec(check):
    """The git pathspecs of the files a check covers (as `fingerprint` hashes them)."""
    roots = list(check.inputs) if check.inputs is not None else ['.']
    not_code = [path for path in config.NOT_CODE if path not in check.reads_also]
    return [*roots, *(f':(exclude){path}' for path in not_code),
            *([] if check.reads_docs else config.DOCS)]


def select(mode, only, skip, windows=None):
    """The names to run, in order, and the names left out of a full run (the nightly checks aren't part of one)."""
    if windows is None:
        windows = config.WINDOWS
    here = [c.name for c in CHECKS if windows or not c.windows_only]
    unknown = [name for name in [*(only or []), *(skip or [])] if name not in here]
    if unknown:
        raise SystemExit(f"unknown check on this OS: {', '.join(unknown)} (have: {', '.join(here)})")
    nightly = {c.name for c in CHECKS if c.nightly}
    wanted = only or (QUICK if mode == 'quick' else [name for name in here if name not in nightly])
    chosen = [name for name in here if name in wanted and name not in (skip or [])]
    return chosen, [name for name in here if name not in chosen and name not in nightly]
