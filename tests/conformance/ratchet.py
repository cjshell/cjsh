#!/usr/bin/env python3

# ratchet.py
#
# This file is part of cjsh, CJ's Shell
#
# MIT License
#
# Copyright (c) 2026 Caden Finley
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

"""Compare a conformance run with a pass-list baseline.

Exit status 1 if any case in the baseline no longer passes (a regression).
New passes are listed so the baseline can be raised.

Usage:
  ratchet.py oils RESULTS_JSON SHELL_LABEL BASELINE_TXT [--write-new NEW_BASELINE_TXT]
  ratchet.py yash RESULTS_DIR BASELINE_TXT [--write-new NEW_BASELINE_TXT]

Use --report-only in place of BASELINE_TXT to report outcomes on another platform.
"""
from collections import Counter
import glob
import json
import os
import re
import sys


def oils_matches(details):
    matches = {case: result['detail']['match'] for case, result in details.items()
               if result['verdict'] == 'PASS'}
    counts = Counter(matches.values())
    default = counts.pop('default', 0)
    exception = counts.pop('exception', 0)
    print(f'OILS_MATCHES default={default} reference={sum(counts.values())} exception={exception}')
    if counts:
        print('OILS_REFERENCE ' + ' '.join(f'{rule}={counts[rule]}' for rule in sorted(counts)))
    return matches


def oils_baseline(lines):
    rules = {}
    for line in lines:
        case, _, rule = line.partition('\tmatch=')
        if case in rules:
            sys.exit(f'Duplicate Oils case {case}')
        rules[case] = rule or 'default'
    return rules


def yash_results(reports):
    ok = set()
    passed = failed = skipped = interrupted = 0
    for report in reports:
        pending = False
        with open(report, errors='replace') as stream:
            for line in stream:
                if line.startswith('%%% START:'):
                    interrupted += pending
                    pending = True
                elif line.startswith('%%% ERROR[PASSED_UNEXPECTEDLY]: '):
                    # The suite expects yash to fail this check. A shell that meets it passes.
                    ok.add(line.rstrip('\n').partition(': ')[2])
                    passed += 1
                    pending = False
                elif line.startswith('%%% ERROR['):
                    failed += 1
                    pending = False
                elif line.startswith('%%% SKIPPED:'):
                    skipped += 1
                    pending = False
                else:
                    m = re.match(r'%%% OK\[[^\]]*\]: (.*)$', line.rstrip('\n'))
                    if m:
                        ok.add(m.group(1))
                        passed += 1
                        pending = False
        interrupted += pending
    return ok, passed, failed + interrupted, skipped, interrupted


def main():
    args = sys.argv[1:]
    write_new = None
    if '--write-new' in args:
        i = args.index('--write-new')
        write_new = args[i + 1]
        del args[i:i + 2]
    incomplete = 0
    details = {}
    changes = []
    if args[0] == 'oils':
        _, results, label, baseline = args
        with open(results) as stream:
            cases = json.load(stream)
        details = {'%s#%d\t%s' % (case['spec'], case['line'], case['desc']): case['shells'][label]
                   for case in cases.values()}
        matches = oils_matches(details)
        now = set(matches)
        passed, failed, skipped, interrupted = len(now), len(cases) - len(now), 0, 0
        if baseline == '--report-only':
            incomplete = sum(case['shells'][label]['verdict'] in ('CRASH', 'TIMEOUT')
                             for case in cases.values())
    elif args[0] == 'yash':
        _, results, baseline = args
        now, passed, failed, skipped, interrupted = yash_results(
            glob.glob(os.path.join(results, '*-p.trs')))
    else:
        sys.exit(__doc__)
    if baseline == '--report-only':
        if write_new:
            sys.exit('--report-only cannot update a pass list')
        print(f'CJSH_TEST_COUNTS passed={passed} failed={failed} skipped={skipped}')
        if incomplete or interrupted or passed + failed + skipped == 0:
            sys.exit(f'Incomplete run: {incomplete} crashes or timeouts, {interrupted} interrupted cases, '
                     f'{passed + failed + skipped} total cases')
        return
    base = {l for l in open(baseline).read().split('\n') if l}
    if args[0] == 'oils':
        previous = oils_baseline(base)
        base = set(previous)
        changes = sorted(case for case in base & now if previous[case] != matches[case])
    lost = sorted(base - now)
    gained = sorted(now - base)
    regressions = len(lost) + len(changes)
    print('baseline=%d now=%d regressions=%d new_passes=%d' % (len(base), len(now), regressions, len(gained)))
    for case in changes:
        print(f'MATCH_CHANGED\t{case}\t{previous[case]} -> {matches[case]}')
    for l in lost:
        print('REGRESSION\t' + l)
        if l in details:
            # The result shows why a case that passes on other machines fails here.
            print('RESULT\t' + json.dumps(details[l]))
    for l in gained:
        print('NEW_PASS\t' + l)
    if write_new:
        if regressions:
            sys.exit('refusing to write a new baseline while regressions exist')
        rows = sorted(now)
        if args[0] == 'oils':
            rows = [case if matches[case] == 'default' else f'{case}\tmatch={matches[case]}'
                    for case in rows]
        open(write_new, 'w').write('\n'.join(rows) + '\n')
    print(f'CJSH_TEST_COUNTS passed={passed} failed={failed} skipped={skipped} '
          f'regressions={regressions} interrupted={interrupted}')
    sys.exit(1 if regressions else 0)


if __name__ == '__main__':
    main()
