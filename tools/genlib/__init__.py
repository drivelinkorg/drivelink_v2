"""Code the two generators share (tools/gen/gen.py and tools/hwcaps/gen.py).

- driver: the write-or-check loop with its owned-folder orphan sweep, and the
  text helpers it uses (normalize, read_text);
- unique_yaml: a PyYAML loader that refuses a mapping holding the same key twice.

The module names don't match any generator module (model, emit_cpp, emit_docs ...),
so `from genlib import driver` can't pick up a generator's own file. README.md has
the details.
"""
