#!/usr/bin/env python3
"""Verify that supplied files and completed starter functions remain unchanged."""
import hashlib
import json
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
PATTERN = re.compile(r'(?m)^(?:const\s+(?:Status|int|bool)\s+)?(?P<name>(?:\w+::~?\w+)|createHeapFile|destroyHeapFile)\s*\(')


def definitions(source):
    # Mask comments and literals without changing offsets before matching braces.
    clean = re.sub(r'//[^\n]*|/\*[\s\S]*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'',
                   lambda m: ''.join('\n' if c == '\n' else ' ' for c in m.group()), source)
    found = {}
    for match in PATTERN.finditer(source):
        begin = clean.index('{', match.end())
        depth, end = 1, begin + 1
        while depth:
            depth += (clean[end] == '{') - (clean[end] == '}')
            end += 1
        found[match.group('name')] = source[match.start():end]
    return found


def verify(root=ROOT):
    baseline = json.loads((root / 'tests/starter_manifest.json').read_text())
    errors = []
    for name, expected in baseline['protected_files'].items():
        path = root / name
        if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != expected:
            errors.append('Supplied file changed: ' + name)
    functions = definitions((root / 'heapfile.C').read_text())
    expected_functions = set(baseline['protected_functions']) | set(baseline['editable_functions'])
    if set(functions) != expected_functions:
        errors.append('Unexpected heapfile.C function definitions')
    for name, expected in baseline['protected_functions'].items():
        actual = hashlib.sha256(functions.get(name, '').encode()).hexdigest()
        if actual != expected:
            errors.append('Supplied function changed: ' + name)
    if errors:
        raise RuntimeError('\n'.join(errors))
    return {'protected_files': len(baseline['protected_files']),
            'protected_functions': len(baseline['protected_functions']),
            'editable_functions': baseline['editable_functions']}


if __name__ == '__main__':
    result = verify()
    print('PASS: {protected_files} supplied files and {protected_functions} supplied functions match the starter.'.format(**result))
