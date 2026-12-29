"""Stands in for tools/devenv.py in the test's workspace: starts the command, as a child of its own."""
import subprocess
import sys

assert sys.argv[1:3] == ['bench', '--'], sys.argv
sys.exit(subprocess.call(sys.argv[3:]))
