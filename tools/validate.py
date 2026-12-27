#!/usr/bin/env python3
"""Run DriveLink's validation checks: one list, used locally and by CI.

    python tools/validate.py quick          # before a push: generated files, copies, firmware layers and docs; compiles nothing
    python tools/validate.py affected       # optional: the checks CI selects for your changes
    python tools/validate.py full           # optional: every check
    python tools/validate.py --only fw-s3
    python tools/validate.py --list
    python tools/validate.py --affected origin/main   # CI job and matrix filter for PRs

Standard library only. Implementation lives in tools/validation/;
the guide is in docs/development.md ("Validation").
"""
import sys

from validation.cli import main

if __name__ == '__main__':
    sys.exit(main())
