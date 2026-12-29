# Set up a new PC

These steps take a new PC to one where the generators, the native and host tests
and the ESP32-S3 firmware build pass.

- **Two ways:** [Windows with WSL](#windows-with-wsl), which builds and flashes
  the whole project, and [native Linux](#native-linux). macOS is not supported.
- **Each ends with** `tools/doctor.py --for setup`, which lists anything still
  missing and the command that fixes it.
- **Pinned versions:** Qt 6.12.0 with MinGW 13.1.0, MSYS2 UCRT64 GCC 16,
  ESP-IDF v5.5.2, Python 3.11 or newer and Node 22 (only for the guide).
- **Afterwards:** the daily commands are in [development.md](development.md), the
  bench and its ports in [bench.md](bench.md).
- **Tested weekly:** the
  [fresh-setup workflow](../.github/workflows/fresh-setup.yml) runs the marked
  code blocks on a clean Windows runner and a clean Ubuntu 26.04 container, so a
  change here is what it tests. Blocks it can't run (cloning, WSL, optional
  tools) say so.

## Windows with WSL

Run every block in one PowerShell window, from the repository root once
you have cloned it, so the folder names set in step 2 carry through.

### 1. Git, Python and the clone

1. Turn on Developer Mode (Settings > System > For developers), so Git can
   check out the repository's `AGENTS.md` symlinks.
2. Install [Git for Windows](https://git-scm.com/download/win),
   [Python 3.12](https://www.python.org/downloads/) (tick "Add python.exe
   to PATH") and [PowerShell 7](https://learn.microsoft.com/powershell/scripting/install/installing-powershell-on-windows),
   or with winget: `winget install Git.Git`, `winget install Python.Python.3.12`
   and `winget install Microsoft.PowerShell`. Open a new PowerShell 7 window
   (`pwsh`) afterwards and use it for the rest; Windows PowerShell 5.1 refuses
   ESP-IDF's install script by default.
3. Clone with symlinks on. Not run by the workflow, which checks out the
   repository itself:

```powershell
git config --global core.symlinks true
git clone https://github.com/drivelinkorg/drivelink_v2.git
cd drivelink_v2
```

### 2. Choose the folders

These are the usual folders, which the tools find without being told. To
put a tool somewhere else, change its line here and record the path in
[the machine config](development.md#toolchain-locations). The MSYS2 folder
must end in `msys64`, and no folder may contain a space.

```powershell setup-windows folders
$QtDir = 'C:\Qt'
$Msys2Dir = 'C:\msys64'
$IdfDir = "$HOME\esp\v5.5.2\esp-idf"
$IdfToolsDir = "$HOME\.espressif"
```

### 3. Python packages

They include jscpd for the duplication gate and the tools of the `lint` check.

```powershell setup-windows python
python -m pip install -r tools/requirements-dev.txt
```

### 4. Qt 6.12.0, its MinGW 13.1.0, CMake and Ninja

With [aqtinstall](https://github.com/miurahr/aqtinstall), at the revision CI
uses. The Qt online installer works too: pick Qt 6.12.0 "MinGW 13.1.0
64-bit", and under Developer and Designer Tools "MinGW 13.1.0 64-bit",
CMake and Ninja.

```powershell setup-windows qt
python -m pip install 'aqtinstall @ https://github.com/miurahr/aqtinstall/archive/5a49f2b391ae8ee1d3c0dd87f8b33c1d49a4deb7.zip'
python -m aqt install-qt windows desktop 6.12.0 win64_mingw -O $QtDir
python -m aqt install-tool windows desktop tools_mingw1310 qt.tools.win64_mingw1310 -O $QtDir
python -m aqt install-tool windows desktop tools_cmake qt.tools.cmake -O $QtDir
python -m aqt install-tool windows desktop tools_ninja qt.tools.ninja -O $QtDir
```

### 5. MSYS2 UCRT64 GCC 16, for the native tests

This unpacks MSYS2 into `$Msys2Dir`. If MSYS2 is already there, start at
the `$bash` line; the `pacman` lines bring it up to date.

```powershell setup-windows msys2
$sfx = Join-Path $env:TEMP 'msys2-base.sfx.exe'
Invoke-WebRequest https://github.com/msys2/msys2-installer/releases/download/nightly-x86_64/msys2-base-x86_64-latest.sfx.exe -OutFile $sfx
$unpack = Start-Process -Wait -PassThru -FilePath $sfx -ArgumentList '-y', "-o$(Split-Path $Msys2Dir)"
if ($unpack.ExitCode) { throw "unpacking MSYS2 failed ($($unpack.ExitCode))" }
$bash = Join-Path $Msys2Dir 'usr\bin\bash.exe'
# The first update may replace MSYS2's core and end its own shell, which
# reads as a failure, so its exit code is ignored; the second one finishes.
& { $PSNativeCommandUseErrorActionPreference = $false; & $bash -lc 'pacman -Syuu --noconfirm' }
& $bash -lc 'pacman -Syuu --noconfirm'
& $bash -lc 'pacman -S --needed --noconfirm mingw-w64-ucrt-x86_64-gcc'
```

### 6. ESP-IDF v5.5.2

```powershell setup-windows esp-idf
git clone -b v5.5.2 --recursive --depth 1 --shallow-submodules https://github.com/espressif/esp-idf.git $IdfDir
$env:IDF_TOOLS_PATH = $IdfToolsDir
& (Join-Path $IdfDir 'install.ps1') esp32s3
if ($LASTEXITCODE) { throw "ESP-IDF's install.ps1 failed ($LASTEXITCODE)" }
```

### 7. Write `workspace.local.toml`

This gitignored file sets the paths for this checkout only. To share them across
worktrees, put them in the [machine config](development.md#toolchain-locations)
instead.

```powershell setup-windows local-file
function Slashes($path) { $path -replace '\\', '/' }
$text = @"
[qt]
root = "$(Slashes "$QtDir\6.12.0\mingw_64")"
tools = "$(Slashes "$QtDir\Tools")"

[msys2]
ucrt_bin = "$(Slashes "$Msys2Dir\ucrt64\bin")"

[esp_idf]
path = "$(Slashes $IdfDir)"
tools_path = "$(Slashes $IdfToolsDir)"
"@
[IO.File]::WriteAllText((Join-Path $PWD 'workspace.local.toml'), $text)
```

### 8. WSL with Ubuntu 26.04

The Linux host build, the agent and the `.deb` checks run in WSL. Not run
by the workflow, because hosted runners can't run WSL.

```powershell
wsl --install -d Ubuntu-26.04
```

Restart if it asks, open Ubuntu 26.04 once from the Start menu to create
its user, then, back in this folder:

```powershell
wsl -d Ubuntu-26.04 -u root sh tools/setup_linux.sh host
```

- **Another distro already installed:** make `Ubuntu-26.04` the default
  (`wsl -s Ubuntu-26.04`) or set `DRIVELINK_WSL_DISTRO=Ubuntu-26.04`.
- **For the check `qemu-s3`,** which boots the S3 images in QEMU: `python3-serial` and
  QEMU's libraries ([qemu.md](qemu.md#run-it)), with
  `wsl -d Ubuntu-26.04 -u root apt-get install -y python3-serial libgcrypt20 libglib2.0-0 libpixman-1-0 libsdl2-2.0-0 libslirp0`.
  Without them it is left to CI.
- **Only to run `python3 tools/doctor.py` inside WSL** (the other Windows checks don't
  need it): `wsl -d Ubuntu-26.04 -u root apt-get install -y python3-serial` and
  `wsl -d Ubuntu-26.04 -u root sh tools/setup_linux.sh dup`, then the same with `lint`.

### 9. Optional tools

Only for the checks and jobs that need them:

- **Installer** (`validate.py --only installer`): [Inno Setup 6](https://jrsoftware.org/isinfo.php)
  (`winget install --id JRSoftware.InnoSetup -e`).
- **STM32H723 firmware and the RP2350 fixture:** `python tools/setup_windows.py arm`,
  then `pico` and `picotool` for the fixture; to flash the H723,
  [STM32CubeProgrammer](https://www.st.com/en/development-tools/stm32cubeprog.html)
  (set `stm32.programmer` in the machine config if doctor cannot find it).
- **Compiler cache:** `python tools/setup_windows.py ccache`.
- **The guide** (`guide/`): Node 22.23.4 or a later 22.x (`guide/.nvmrc`), from
  [nodejs.org](https://nodejs.org/en/download), then
  `python tools/dev.py guide setup`.
- **Bench:** follow [the bench inventory instructions](bench.md#hil-runner-and-recovery),
  then check with `python tools/doctor.py --for bench`.

### 10. Check

```powershell setup-windows check
python tools/doctor.py --for setup
```

Every line should be `ok` or `info`. If Qt is not in `C:\Qt`, run
`python tools/doctor.py --write-presets` for an IDE; for VS Code JTAG
debugging, run `python tools/doctor.py --write-jtag`, and for
[vdev and the native tests](development.md#debugging-vdev-and-the-native-tests)
`python tools/doctor.py --write-debug`. Then run the checks:

```powershell setup-windows validate
python tools/validate.py quick
python tools/validate.py --only native aux-native host-win hil-unit
python tools/validate.py --only fw-s3
```

For `idf.py` by hand, run `python tools/devenv.py s3 -- idf.py` with the
desired arguments. The launcher and validator use the same IDF export.

## Native Linux

Ubuntu 26.04, as CI uses. Run the blocks in one terminal, from the repository
root once you have cloned it.

### 1. Git and the clone

Not run by the workflow, which checks out the repository itself:

```bash
sudo apt-get update && sudo apt-get install -y git ca-certificates
git clone https://github.com/drivelinkorg/drivelink_v2.git
cd drivelink_v2
```

### 2. Packages

`setup_linux.sh host` installs the compilers, CMake, Ninja, Qt 6 from Ubuntu
and Python with pytest and PyYAML; pyserial comes from Ubuntu too, because
Ubuntu's Python doesn't take `pip install` outside a virtual environment.
`setup_linux.sh dup` installs jscpd for the duplication gate with pipx, and
`setup_linux.sh lint` the tools of the `lint` check. CodeQL is
[optional](development.md#codeql-toolscodeqlpy).

```bash setup-linux packages
sudo sh tools/setup_linux.sh host
sudo sh tools/setup_linux.sh dup
sudo sh tools/setup_linux.sh lint
sudo DEBIAN_FRONTEND=noninteractive apt-get install -y python3-serial
```

### 3. ESP-IDF v5.5.2

ESP-IDF's own prerequisites, then ESP-IDF in the folder the tools look in
first.

```bash setup-linux esp-idf
sudo DEBIAN_FRONTEND=noninteractive apt-get install -y git wget flex bison gperf python3-pip python3-venv cmake ninja-build ccache \
  libffi-dev libssl-dev dfu-util libusb-1.0-0
mkdir -p ~/esp/v5.5.2
git clone -b v5.5.2 --recursive --depth 1 --shallow-submodules https://github.com/espressif/esp-idf.git ~/esp/v5.5.2/esp-idf
~/esp/v5.5.2/esp-idf/install.sh esp32s3
```

To put it elsewhere, set `esp_idf.path` in the machine config (see
[workspace.example.toml](workspace.example.toml)) or `IDF_PATH`.

### 4. Optional tools

- **STM32H723 firmware and the RP2350 fixture:** `sudo sh tools/setup_linux.sh arm`.
- **ROS 2:** `sudo sh tools/setup_linux.sh ros`.
- **The guide:** Node 22.23.4 or a later 22.x (`guide/.nvmrc`; for example with
  [nvm](https://github.com/nvm-sh/nvm): `nvm install` in `guide/`), then
  `sudo sh tools/setup_linux.sh guide` and `python3 tools/dev.py guide setup`.
- **Bench:** follow [the bench inventory instructions](bench.md#hil-runner-and-recovery).

### 5. Check

```bash setup-linux check
python3 tools/doctor.py --for setup
```

Every line should be `ok` or `info`. Then run the checks; on Linux, export
ESP-IDF before a firmware build:

```bash setup-linux validate
python3 tools/validate.py quick
python3 tools/validate.py --only native aux-native host-linux agent hil-unit
. ~/esp/v5.5.2/esp-idf/export.sh
python3 tools/validate.py --only fw-s3
```

## When the doctor or a check fails

The doctor's `fix:` line names the command. Known cases:

- **`export.ps1` reports a missing `py3.14` env, or "ESP-IDF Python virtual
  environment ... not found".** ESP-IDF's Python env was built with another
  Python, or under another tools folder than the one export uses. Point
  `esp_idf.tools_path` at the folder that has `python_env`, and
  `esp_idf.python` at the Python that built it (for example
  `C:/Espressif/tools/idf-python/3.11.2`), in the machine config. An
  `IDF_TOOLS_PATH` variable comes before the file, so clear it if it names
  another folder and open a new terminal (or restart VS Code) so running shells
  stop inheriting the old value.
- **`AGENTS.md` files are plain text, not links.** Git checked them out
  without symlinks: turn on Developer Mode, run `git config core.symlinks true`,
  then `git checkout -- <files>` for the files the doctor names.
- **MSYS2's GCC is older than 16.** Update MSYS2 (step 5's `pacman -Syuu` lines).
