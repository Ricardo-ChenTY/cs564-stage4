#!/usr/bin/env python3
"""Build the complete assignment and verify official, integration, and A/B tests."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shlex
import subprocess
import sys
import tempfile

MILESTONES = [
    'inserted 10120 records into file dummy.02 successfully',
    'getRecord() tests passed successfully',
    'scan file1 saw 10120 records',
    'deleted 5060 records',
    'scan saw 5060 records',
    'inserted 10120 variable sized records successfully into dummy.03',
    'scan of dummy.03 saw 5060 records',
    'scan file1 saw 15180 records',
    'number of records deleted by scan 1000',
    'saw 9120records',
    'scan file1 saw 2530 records',
    'scan file1 saw 1011 records',
    'passed BADSCANPARAM test',
    'passed large record insert test',
    'Done testing.',
]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sanitize', action='store_true')
    parser.add_argument('--results', type=Path)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    output = (args.results or root / 'results' / ('final-sanitized' if args.sanitize else 'final-standard')).resolve()
    output.mkdir(parents=True, exist_ok=True)
    compiler = shlex.split(os.environ.get('CXX', 'c++'))
    flags = ['-std=c++98', '-O1', '-g', '-Wall', '-Wextra', '-Wno-ignored-qualifiers']
    environment = os.environ.copy()
    if args.sanitize:
        flags += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer']
        environment['ASAN_OPTIONS'] = 'detect_leaks=0:halt_on_error=1'
        environment['UBSAN_OPTIONS'] = 'halt_on_error=1:print_stacktrace=1'
    production = ['db.C', 'buf.C', 'bufHash.C', 'page.C', 'error.C', 'heapfile.C']
    headers = ['db.h', 'buf.h', 'page.h', 'error.h', 'heapfile.h']
    tests = sorted('tests/' + p.name for p in (root / 'tests').iterdir() if p.suffix in ['.py', '.C'])
    manifest = {
        'passed': False,
        'scope': 'Complete Stage 4 implementation, official driver, integration, and A/B regression tests',
        'platform': platform.platform(),
        'compiler': subprocess.check_output(compiler + ['--version'], text=True).splitlines()[0],
        'production_standard': 'C++98',
        'integration_test_standard': 'C++11',
        'sanitizers': args.sanitize,
        'sanitizer_exceptions': ['db.C only: -fwrapv', 'page.C only: -fno-sanitize=array-bounds', 'LeakSanitizer disabled'] if args.sanitize else [],
        'source_sha256': {name: hashlib.sha256((root / name).read_bytes()).hexdigest() for name in production + headers + ['Makefile', 'testfile.C']},
        'test_sha256': {name: hashlib.sha256((root / name).read_bytes()).hexdigest() for name in tests},
        'tests': {},
    }
    summary = output / 'summary.json'
    def save():
        summary.write_text(json.dumps(manifest, indent=2) + '\n')
    save()
    ab = [sys.executable, str(root / 'tests/run_ab.py'), '--results', str(output / 'ab')]
    if args.sanitize:
        ab.append('--sanitize')
    subprocess.run(ab, check=True, env=environment)
    manifest['tests']['ab'] = json.loads((output / 'ab/summary.json').read_text())
    save()
    with tempfile.TemporaryDirectory(prefix='stage4-final-') as temporary:
        work = Path(temporary)
        (work / 'tests').mkdir()
        objects = []
        with (output / 'build.log').open('w') as log:
            def build(command):
                log.write(shlex.join(command) + '\n')
                log.flush()
                subprocess.run(command, stdout=log, stderr=log, check=True)
            for name in production:
                extra = []
                if args.sanitize and name == 'db.C':
                    extra = ['-fwrapv']
                if args.sanitize and name == 'page.C':
                    extra = ['-fno-sanitize=array-bounds']
                obj = work / (name + '.o')
                build(compiler + flags + extra + ['-I', str(root), '-c', str(root / name), '-o', str(obj)])
                objects.append(str(obj))
            for label, source in [('course', 'testfile.C'), ('integration', 'tests/test_stage4.C')]:
                binary = work / label
                test_flags = flags if label == 'course' else [f for f in flags if not f.startswith('-std=')] + ['-std=c++11']
                build(compiler + test_flags + ['-I', str(root), str(root / source)] + objects + ['-o', str(binary)])
                if label == 'course':
                    (work / 'dummy.02').touch()
                execution = subprocess.run([str(binary)], cwd=work, env=environment, text=True, capture_output=True, timeout=120)
                text = execution.stdout + execution.stderr
                (output / (label + '.log')).write_text(text)
                errors = re.findall(r'^(?:FAIL\b.*|.*(?:runtime error:|ERROR: AddressSanitizer|UndefinedBehaviorSanitizer|should have returned BADSCANPARM).*)$', text, re.I | re.M)
                if label == 'course':
                    errors += re.findall(r'^.*err[0o]r.*$', text, re.I | re.M)
                    # The supplied driver returns 1 on success and some errors.
                    # Require every milestone and an absence of diagnostics too.
                    missing = [m for m in MILESTONES if m not in text]
                    passed = execution.returncode == 1 and not missing and not errors
                    result = {'passed': passed, 'exit_code': execution.returncode, 'checked_milestones': len(MILESTONES), 'missing': missing, 'errors': errors}
                else:
                    match = re.search(r'Passed all (\d+) test groups \((\d+) parent-process assertions\)', text)
                    passed = execution.returncode == 0 and match is not None and not errors
                    result = {'passed': passed, 'exit_code': execution.returncode, 'groups': int(match[1]) if match else 0, 'assertions': int(match[2]) if match else 0, 'errors': errors}
                manifest['tests'][label] = result
                save()
                print(('PASS' if passed else 'FAIL') + ': ' + label, flush=True)
                if label == 'integration' or not passed:
                    print(text, end='', flush=True)
                if not passed:
                    raise RuntimeError(label + ' failed; inspect ' + str(output))
    manifest['passed'] = True
    save()
    print('PASS complete Stage 4 validation.', flush=True)


if __name__ == '__main__':
    main()
