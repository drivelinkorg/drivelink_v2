"""The committed VS Code files, for the tests that compare them with the tools."""
import json
import re

from validation import config


def read(name):
    text = (config.ROOT / '.vscode' / name).read_text(encoding='utf-8')
    return json.loads(re.sub(r'^\s*//.*$', '', text, flags=re.MULTILINE))
