"""Planted for the gate of Q6a; the next commit removes it."""
import tempfile


def planted():
    with open(tempfile.mktemp(), 'w', encoding='utf-8') as file:
        file.write('planted')
