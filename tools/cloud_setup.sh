#!/bin/sh
# Install what a Claude cloud session lacks for this repo (docs/cloud.md): jscpd for
# the `dup` check, pyserial and the tools of the `lint` check. The SessionStart hook in .claude/settings.json runs it
# at the start of every cloud session; when all is there it takes under a second.
# What it prints becomes part of the session's context, so it prints one line.
# It never fails: a session must start without a package, and the check that needs
# it says how to install it. The CI images are pulled when a command first needs one.
if [ "${CLAUDE_CODE_REMOTE:-}" != true ]; then
    echo "cloud_setup.sh: only for Claude cloud sessions; see docs/setup.md for a PC" >&2
    exit 0
fi

cd "$(dirname "$0")/.." || exit 0
log=/tmp/drivelink_cloud_setup.log
: > "$log"
failed=""

if ! sh tools/setup_linux.sh --check dup >> "$log" 2>&1; then
    sh tools/setup_linux.sh dup >> "$log" 2>&1 || failed="$failed jscpd"
fi
if ! python3 -c 'import serial' >> "$log" 2>&1; then
    python3 -m pip install --quiet "$(grep '^pyserial==' tools/requirements-dev.txt)" >> "$log" 2>&1 || failed="$failed pyserial"
fi
pinned='import sys; sys.path.insert(0, "tools"); from validation import workspace as w; [w.lint_program(t) for t in w.LINT_PACKAGES]'
if ! python3 -c "$pinned" >> "$log" 2>&1; then
    python3 -m pip install --quiet -r tools/requirements-lint.txt >> "$log" 2>&1 || failed="$failed the lint tools"
fi

if [ -n "$failed" ]; then
    echo "DriveLink cloud setup could not install:$failed (log: $log). Read docs/cloud.md before building or using GitHub."
else
    echo "DriveLink cloud setup is done. Read docs/cloud.md before building or using GitHub."
fi
exit 0
