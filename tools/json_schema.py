"""Check a JSON value against a schema, for the part of JSON Schema 2020-12 that our schemas use.

Our tools run in CI containers without extra Python packages, so this takes the
place of the jsonschema package. A keyword that it doesn't know is an error in the
schema, never ignored. Standard library only.
"""
import json
import re

# Keywords that say nothing about the value.
NOTES = {'$schema', '$id', '$defs', 'title', 'description', '$comment'}
TYPES = {'object': dict, 'array': list, 'string': str, 'boolean': bool}


class SchemaError(Exception):
    """The schema itself can't be used."""


def _is(value, name):
    if name == 'integer':
        return isinstance(value, int) and not isinstance(value, bool)
    if name not in TYPES:
        raise SchemaError(f'unknown type {name!r}')
    return isinstance(value, TYPES[name])


def _resolve(ref, root):
    found = re.fullmatch(r'#/\$defs/(\w+)', ref)
    if not found or found[1] not in root.get('$defs', {}):
        raise SchemaError(f'unknown reference {ref!r}')
    return root['$defs'][found[1]]


def _object(value, schema, at, root):
    known = schema.get('properties', {})
    yield from (f'{at}: {name} is missing' for name in schema.get('required', []) if name not in value)
    for name, item in value.items():
        if name in known:
            yield from _check(item, known[name], f'{at}.{name}', root)
        elif schema.get('additionalProperties', True) is False:
            yield f'{at}: {name} is unknown'


def _array(value, schema, at, root):
    if len(value) < schema.get('minItems', 0):
        yield f'{at}: needs at least {schema["minItems"]} items'
    if schema.get('uniqueItems') and len({json.dumps(item, sort_keys=True) for item in value}) != len(value):
        yield f'{at}: has an item twice'
    for index, item in enumerate(value):
        yield from _check(item, schema.get('items', {}), f'{at}[{index}]', root)


KEYWORDS = NOTES | {'$ref', 'type', 'const', 'enum', 'pattern', 'minLength', 'maxLength', 'minimum', 'maximum', 'required',
                    'properties', 'additionalProperties', 'items', 'minItems', 'uniqueItems', 'allOf', 'if', 'then'}


def _check(value, schema, at, root):
    unknown = set(schema) - KEYWORDS
    if unknown:
        raise SchemaError(f'keywords without support: {", ".join(sorted(unknown))}')
    if '$ref' in schema:
        yield from _check(value, _resolve(schema['$ref'], root), at, root)
    if 'type' in schema and not _is(value, schema['type']):
        yield f'{at}: must be of type {schema["type"]}'
        return
    if 'const' in schema and value != schema['const']:
        yield f'{at}: must be {schema["const"]!r}, is {value!r}'
    if 'enum' in schema and value not in schema['enum']:
        yield f'{at}: {value!r} is none of {", ".join(map(str, schema["enum"]))}'
    if isinstance(value, str):
        if 'pattern' in schema and not re.fullmatch(schema['pattern'], value):
            yield f'{at}: {value!r} has the wrong form'
        if len(value) < schema.get('minLength', 0):
            yield f'{at}: is shorter than {schema["minLength"]} characters'
        if len(value) > schema.get('maxLength', len(value)):
            yield f'{at}: is longer than {schema["maxLength"]} characters'
    if _is(value, 'integer') and not schema.get('minimum', value) <= value <= schema.get('maximum', value):
        yield f'{at}: {value} is out of range'
    if isinstance(value, dict):
        yield from _object(value, schema, at, root)
    if isinstance(value, list):
        yield from _array(value, schema, at, root)
    for part in schema.get('allOf', []):
        yield from _check(value, part, at, root)
    if 'if' in schema and not any(_check(value, schema['if'], at, root)):
        yield from _check(value, schema.get('then', {}), at, root)


def problems(value, schema, name='record', later=False):
    """What is wrong with `value`, as readable lines; empty when it fits the schema. With `later` the value
    is of a later minor version: fields that the schema doesn't know are no problem."""
    return [line for line in _check(value, schema, name, schema) if not (later and line.endswith(' is unknown'))]
