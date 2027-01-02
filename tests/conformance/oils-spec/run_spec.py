#!/usr/bin/env python3

# run_spec.py
#
# This file is part of cjsh, CJ's Shell
#
# MIT License
#
# Copyright (c) 2027 Caden Finley
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in all
# copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
# SOFTWARE.

"""Run Oils specs with the dialect expectations in tests/README.md."""
import concurrent.futures as cf
import json
import os
import re
import shutil
import subprocess
import sys

KV = re.compile(r'##\s+(?:(OK(?:-\d)?|BUG(?:-\d)?|N-I)\s+([\w+/]+)\s+)?([\w\-]+):\s*(.*)')
END = re.compile(r'##\s+END')
# The LLVM profile runtime of a coverage build sets this variable in each process of the
# shell. A case that lists the variables then prints one more line.
PROFILE_RUNTIME_LINE = re.compile(r'^__LLVM_PROFILE_RT_INIT_ONCE=.*\n?', re.M)

# A case passes when the result equals the default expectation of the suite, or the default
# expectation with the values that an OK, BUG, or N-I annotation gives for the reference shell.
# Keep the upstream annotation key for the pinned POSIX pass list.
REFERENCE_SHELL = {'cjsh': 'bash', 'cjsh_bash': 'bash', 'cjsh_posix': 'dash',
                   'cjsh_zsh': 'zsh'}

# Each entry replaces the accepted results of one case. The comment gives the evidence.
NATIVE_AND_BASH_RESULTS = {
    # Bash 5.3.20 keeps an unset name local until its declaring function returns. The suite
    # records an older result for Bash.
    ('assign', 281): {'stdout': 'x=temp-binding\nx=mutated-temp\nx=local\nx=\nx=global\n'},
    ('assign', 397): {'stdout': 'x=temp-binding\nx=local\n- operator = default\n:- operator = default\n'},
    # The case turns POSIX mode on. An assignment to a readonly variable then ends the shell with
    # status 2, as in yash.
    ('bugs', 45): {'status': 2},
    # A nameref subscript cannot run a command, although Bash allows it. The section about
    # subscripts in docs/src/reference/language-compatibility.md describes this difference.
    ('nameref', 546): {'status': 1, 'stdout': ''},
    # Bash 5.3.20 sets status 2 after exit with too many operands in a script file. The suite
    # records status 1 for Bash, as in Bash 5.2.21.
    ('builtin-process', 59): {'status': 0, 'stdout': 'status=2\n'},
    # Bash 5.3.20 repeats status 0 for a process that an earlier wait -n reported. The suite
    # records status 127, as in Bash 5.2.21. Bash 5.3.20 prints no message about the invalid
    # operand "bad" here. cjsh does, as docs/src/reference/compatibility/cjsh.md describes.
    ('background', 19): {'stdout': 'x\nstatus=0\nstatus=0\n\ngot error lines\n'},
}
BASH_RESULTS = {
    # Bash 5.3 rejects a single-quoted operand in arithmetic. Older releases removed the quotes.
    ('dparen', 130): {'stdout': '42\n'},
    ('for-expr', 96): {'stdout': '3\n4\n3\n4\n'},
    ('type-compat', 92): {'stdout': '||\n'},
}
POSIX_RESULTS = {
    # cjsh enables hashall by default, including in POSIX mode.
    ('sh-options', 15): {'stdout': 'hu\n'},
    # POSIX mode fails with status 1 for pwd in a deleted directory, as bash --posix does.
    ('builtin-cd', 194): {'stdout': '/tmp/oil-spec-test/pwd\nstatus=0\nstatus=1\n'},
    # The upstream annotation omits these results. POSIX mode lacks "builtin", "read -t" and "read -n".
    ('builtin-kill', 102): {'stdout': '127\n'},
    ('builtin-read', 605): {'stdout': '2\n'},
    ('builtin-read', 794): {'stdout': 'status=2\n'},
    # The commands "builtin write" fail. The suite expects status 1, and POSIX mode has no "builtin".
    ('extglob-files', 293): {'status': 127, 'stdout': ''},
}
EXCEPTIONS = {
    'cjsh': NATIVE_AND_BASH_RESULTS,
    'cjsh_bash': {**NATIVE_AND_BASH_RESULTS, **BASH_RESULTS},
    'cjsh_posix': POSIX_RESULTS,
}


def accepted_results(case, spec, label):
    """Name each accepted result. Prefer the default when two rules match."""
    exception = EXCEPTIONS.get(label, {}).get((spec, case['line']))
    if exception is not None:
        return {'exception': {**case['expect'], **exception}}
    # A new module uses its own annotation name unless a pinned suite defines another name.
    reference = REFERENCE_SHELL.get(label, label.removeprefix('cjsh_'))
    results = {'default': case['expect']}
    for rule, variant in case['variants'].get(reference, {}).items():
        results[f'{reference}:{rule}'] = {**case['expect'], **variant}
    return results


def matches(expected, status, out, err):
    return (status == expected.get('status', 0) and out == expected.get('stdout', out)
            and err == expected.get('stderr', err))


def parse(path):
    cases, cur = [], None
    with open(path, encoding='utf-8', errors='surrogateescape') as f:
        lines = f.read().split('\n')
    lines = [l + '\n' for l in lines[:-1]] + ([lines[-1]] if lines[-1] else [])
    i = 0
    state = 'outer'  # outer -> code -> meta
    buf = None

    def store(qual, shells, key, value):
        if qual is None:
            cur['expect'][key] = value
            return
        for shell in shells.split('/'):
            # One shell can have more than one annotation, such as OK and OK-2.
            cur['variants'].setdefault(shell, {}).setdefault(qual, {})[key] = value

    while i < len(lines):
        line = lines[i]
        if buf is not None:  # inside multiline STDOUT/STDERR
            if line.startswith('##'):
                store(*target, ''.join(buf))
                buf = None
                if END.match(line):
                    i += 1
                continue
            buf.append(line)
            i += 1
            continue
        if line.startswith('####'):
            cur = {'desc': line[4:].strip(), 'code': [], 'line': i + 1, 'expect': {}, 'variants': {}}
            cases.append(cur)
            state = 'code'
            i += 1
            continue
        m = KV.match(line)
        if m and cur is not None:
            qual, shells, key, val = m.groups()
            state = 'meta'
            if key in ('STDOUT', 'STDERR'):
                buf, target = [], (qual, shells, key.lower())
            elif key in ('stdout', 'stderr'):
                store(qual, shells, key, val + '\n')
            elif key in ('stdout-json', 'stderr-json'):
                store(qual, shells, key[:-5], json.loads(val))
            elif key == 'status':
                store(qual, shells, key, int(val))
            i += 1
            continue
        if cur is not None and state == 'code':
            if not line.lstrip().startswith('#') or line.startswith('#!'):
                cur['code'].append(line)
        i += 1
    for c in cases:
        c['code'] = ''.join(c['code'])
    return cases


def run_case(sh_label, argv, case, idx, spec, tmp_root, home, path_env, full_output=False):
    d = os.path.join(tmp_root, sh_label, '%s-%03d' % (spec, idx))
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    if full_output:
        # A paired run must isolate both shells from other cases and from each other.
        home = d + '.home'
        shutil.rmtree(home, ignore_errors=True)
        os.mkdir(home)
    if '_tmp/' in case['code'] and 'mkdir' not in case['code']:
        # The suite runs from its own repository, which has this directory.
        os.mkdir(os.path.join(d, '_tmp'))
    env = {
        'PATH': path_env, 'HOME': home, 'TMP': d, 'SH': argv[0],
        'LC_ALL': os.environ.get('LOCALE', 'en_US.UTF-8'), 'REPO_ROOT': os.environ['OILS_ROOT'],
    }
    code = case['code']
    # These two cases expect an order from the sleeps of concurrent jobs. A loaded runner
    # starts a job late, so each sleep is longer here. The expected output is the same.
    if spec == 'background' and case['line'] == 85:
        # The three jobs end 1 s apart. With sleeps of 0.3, 0.2, and 0.1 s, the job with the
        # sleep of 0.2 s ended last in a coverage run on macOS.
        code = code.replace('sleep 0.0$i', 'sleep $i')
    if spec == 'background' and case['line'] == 261:
        code = code.replace('sleep 0.0', 'sleep 0.')
    if spec == 'builtin-trap' and '/spec/testdata/' in code:
        # The script sends a signal after 0.1 s to a shell that ends after 0.2 s. In a coverage
        # run on macOS the shell ended first. This copy of the script gives the signal 1.5 s.
        name = os.path.basename(code.strip())
        with open(os.path.join(env['REPO_ROOT'], 'spec', 'testdata', name)) as f:
            text = f.read().replace('sleep 0.1', 'sleep 0.5').replace('sleep 0.2', 'sleep 2')
        with open(os.path.join(d, name), 'w') as f:
            f.write(text)
        code = '/bin/sh "$TMP/%s"\n' % name
    accepted = accepted_results(case, spec, sh_label)
    if spec == 'builtin-type-bash' and 'touch /tmp/{mv,tar,grep}\n' in code:
        # Both type cases need three executables. POSIX shells keep the fixture braces literal.
        code = code.replace('/tmp/{mv,tar,grep}', '"$TMP/mv" "$TMP/tar" "$TMP/grep"')
        code = code.replace('PATH=/tmp:$PATH', 'PATH="$TMP:$PATH"')
        accepted = {rule: {**expected, 'stdout': expected['stdout'].replace('/tmp/', d + '/')}
                    for rule, expected in accepted.items()}
    run_argv, stdin_data = argv, code.encode('utf-8', 'surrogateescape')
    if os.environ.get('MODE') == 'file':
        # Some cases list the files of their directory. Keep the script in another one.
        script = d + '.sh'
        with open(script, 'wb') as f:
            f.write(stdin_data)
        run_argv, stdin_data = argv + [script], b''
    try:
        p = subprocess.run(run_argv, input=stdin_data,
                           cwd=d, env=env, capture_output=True, timeout=5)
        out = PROFILE_RUNTIME_LINE.sub('', p.stdout.decode('utf-8', 'surrogateescape'))
        err = p.stderr.decode('utf-8', 'surrogateescape')
        status = p.returncode
    except subprocess.TimeoutExpired:
        return 'TIMEOUT', None
    match = next((rule for rule, expected in accepted.items() if matches(expected, status, out, err)), None)
    # A case can expect that a signal ends the shell, as for "ulimit -f 1".
    verdict = 'PASS' if match else 'CRASH' if status < 0 else 'FAIL'
    limit = 300 if verdict == 'CRASH' else 400
    return verdict, {'status': status, 'stdout': out if full_output else out[-limit:],
                     'stderr': err if full_output else err[-300:], 'match': match}


def run_pair(label, argv, reference, case, idx, spec, tmp_root, home, path_env):
    # Each shell starts in a clean copy of the same directory. Some scripts print its path.
    args = case, idx, spec, tmp_root, home, path_env
    verdict, detail = run_case(label, argv, *args, full_output=bool(reference))
    result = {'verdict': verdict, 'detail': detail}
    if reference:
        outcome, expected = run_case(label, reference, *args, full_output=True)
        result['reference'] = {'verdict': outcome, 'detail': expected}
        result['match'] = None
        if outcome not in ('CRASH', 'TIMEOUT'):
            result['match'] = verdict not in ('CRASH', 'TIMEOUT') and all(
                detail[key] == expected[key] for key in ('status', 'stdout'))
    return result


def main():
    shells = json.loads(os.environ['SHELLS'])  # {"label": ["argv0", ...]}
    reference = json.loads(os.environ.get('CJSH_OILS_REFERENCE_ARGV', 'null'))
    specs = sys.argv[1:]
    tmp_root = os.environ.get('WORK', '/tmp/cjsh-spec/work')
    home = os.path.join(tmp_root, '_home')
    os.makedirs(home, exist_ok=True)
    # SPEC_BIN holds the Oils helper programs (argv.py and others) that the specs call by name.
    spec_bin = os.environ.get('SPEC_BIN') or os.path.join(os.path.dirname(os.path.abspath(__file__)), 'bin')
    path_env = spec_bin + ':/opt/homebrew/bin:/usr/bin:/bin:/usr/sbin:/sbin'
    results = {}
    jobs = []
    with cf.ThreadPoolExecutor(max_workers=int(os.environ.get('JOBS', '8'))) as ex:
        for spec_path in specs:
            spec = os.path.basename(spec_path).replace('.test.sh', '')
            for idx, case in enumerate(parse(spec_path)):
                for label, argv in shells.items():
                    fut = ex.submit(run_pair, label, argv, reference, case, idx, spec, tmp_root, home, path_env)
                    jobs.append((spec, idx, case, label, fut))
        for spec, idx, case, label, fut in jobs:
            key = '%s#%d' % (spec, idx)
            r = results.setdefault(key, {'spec': spec, 'desc': case['desc'], 'line': case['line'],
                                         'code': case['code'][:600],
                                         'expect': case['expect'],
                                         'shells': {}})
            r['shells'][label] = fut.result()
    if reference:
        for label in shells:
            matches = [case['shells'][label]['match'] for case in results.values()]
            skipped = matches.count(None)
            print(f'{label} matched {matches.count(True)}/{len(matches) - skipped} cases on stdout and status. '
                  f'The reference shell crashed or timed out in {skipped} cases.')
    json.dump(results, open(os.environ['OUT'], 'w'), indent=1)


if __name__ == '__main__':
    main()
