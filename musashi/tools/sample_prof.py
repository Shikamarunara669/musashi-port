#!/usr/bin/env python3
"""macOS `sample` output -> per-thread self time and wait call paths.
Usage: sample_prof.py sample.txt Thread1 [Thread2...]   (thread names as in the file, e.g. GSThread GameThread)"""
import re, sys, collections
lines = open(sys.argv[1]).read().split('\n')
want = sys.argv[2:]
selft = collections.defaultdict(collections.Counter); waits = collections.defaultdict(collections.Counter); tot = {}
cur = None; stack = []
def flush():
    while stack:
        d, n, nm, ch = stack.pop(); selft[cur][nm] += n - ch
for l in lines:
    m = re.match(r'\s{4}(\d+) Thread_\d+(?::\s*(.*))?', l)
    if m:
        flush(); cur = (m.group(2) or 'worker').strip().split()[0]; tot[cur] = tot.get(cur, 0) + int(m.group(1)); continue
    if 'Sort by top' in l: break
    m2 = re.match(r'^([\s\+\!\:\|]*)(\d+) (.*?)\s+\(in ', l)
    if cur and m2:
        d = len(m2.group(1)); n = int(m2.group(2)); nm = m2.group(3)[:90]
        while stack and stack[-1][0] >= d:
            dd, nn, nmm, ch = stack.pop(); selft[cur][nmm] += nn - ch
        if stack: stack[-1][3] += n
        stack.append([d, n, nm, 0])
        if nm in ('__psynch_cvwait', '__psynch_mutexwait'):
            path = ' < '.join(x[2][:60] for x in stack[-9:-1][::-1] if not x[2].startswith(('_pthread', 'std::condition', 'std::__', '-[', 'std::mutex')))
            waits[cur][path[:300]] += n
flush()
for th in want:
    print('==', th, tot.get(th))
    for nm, c in selft[th].most_common(16): print('  %5d %s' % (c, nm))
    print('  -- waits')
    for nm, c in waits[th].most_common(5): print('  %5d %s' % (c, nm))
