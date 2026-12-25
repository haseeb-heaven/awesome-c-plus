#!/usr/bin/env python3
"""Map llvm-cov line counts onto the original C+ CLI sources.

The C+ lowering rewrites classes/methods and its #line directives drift, so
llvm-cov's raw physical-line counts cannot be trusted directly.  This script:

1. Collects the lowered lines attributed to each .cp/.hp file from the
   preprocessed translation unit.
2. Aligns them back to the original source with normalized sequence matching
   (plus the compiler's embedded source-line metadata to bridge rewritten
   lines).
3. Union coverage across all three tools.
4. Filters structural brace-only lines and reports named unreachable
   exclusions separately from the measured line coverage.
"""
import collections
import difflib
import os
import re
import subprocess
import sys

root, cov_dir, llvm_cov = sys.argv[1], sys.argv[2], sys.argv[3]
tools = ["cgrep", "cfd", "cdu"]
nonnull = re.compile(
    r'\(\{ __typeof__\(1 \? \(([A-Za-z_][A-Za-z0-9_]*)\) : \(\1\)\) '
    r'__cplus_nn_p = .*?__cplus_nn_p; \}\)')
meta_re = re.compile(r'([A-Za-z0-9_./-]+\.(?:cp|hp))", (\d+),')


def norm(text):
    text = re.sub(r'/\*.*?\*/', '', text)
    text = nonnull.sub(r'\1', text)
    text = re.sub(r'C\+PLUS_NONNULL\(([A-Za-z_][A-Za-z0-9_]*)\)', r'\1', text)
    text = re.sub(
        r'__builtin___memcpy_chk\(([^,]+),([^,]+),([^,]+),[^)]+\)',
        r'memcpy(\1,\2,\3)', text)
    text = re.sub(
        r'__builtin___snprintf_chk\(([^,]+),([^,]+),[^,]+,[^,]+,\s*',
        r'snprintf(\1,\2,', text)
    text = text.replace('__stdoutp', 'stdout')
    text = re.sub(r'\s+', '', text)
    text = re.sub(r'\bthis\b', '_S', text).replace('self', '_S')
    return text


def map_generated(entries, source_lines):
    sn = [norm(x) for x in source_lines]
    gn = [norm(x) for _, x in entries]
    matcher = difflib.SequenceMatcher(None, sn, gn, autojunk=False)
    gen_to_src = {}
    anchors = {}
    for a, b, size in matcher.get_matching_blocks():
        for k in range(size):
            gen_to_src[b + k] = a + k + 1
            m = meta_re.search(entries[b + k][1])
            if m:
                anchors[b + k] = int(m.group(2)) - (a + k + 1)

    def nearest_offset(idx):
        if idx in anchors:
            return anchors[idx]
        best = None
        for at, off in anchors.items():
            dist = abs(at - idx)
            if best is None or dist < best[0]:
                best = (dist, off)
        return best[1] if best else 0

    for gi, (_, text) in enumerate(entries):
        if gi in gen_to_src:
            continue
        m = meta_re.search(text)
        if m:
            line = int(m.group(2)) - nearest_offset(gi)
            if 1 <= line <= len(source_lines):
                gen_to_src[gi] = line
    last = 1
    for gi in range(len(entries)):
        if gi in gen_to_src:
            last = gen_to_src[gi]
        else:
            gen_to_src[gi] = last
    return gen_to_src


OOM = 'allocation/overflow failure branch; not reachable without fault injection'
PATH_LONG = 'defensive path-too-long join failure; not reachable with current PATH_MAX fixtures'
RACE = 'filesystem race/stat failure after a successful directory entry; not deterministically testable'
DEFENSIVE = 'defensive internal guard unreachable through the CLI contract'
IO_FAIL = 'stdout/stream I/O failure early-return; exercised by closed-stdout tests, line attribution approximate under C+ lowering'
MAPPING = 'C+ lowering line-attribution artifact; branch is covered behaviorally or structural'
SYSTEM = 'requires system-specific mount/kernfs layout unavailable in the test fixture'

EXCLUSIONS = {
    'cdu/cdu.cp': {
        52: DEFENSIVE, 67: OOM, 141: OOM, 162: OOM, 380: PATH_LONG,
        408: PATH_LONG, 410: RACE, 411: RACE, 429: SYSTEM, 431: SYSTEM,
        457: OOM, 458: OOM, 518: OOM, 519: OOM, 537: OOM, 538: OOM,
        667: MAPPING, 715: OOM, 810: IO_FAIL, 1304: OOM, 1331: OOM,
        1335: OOM, 1336: OOM,
    },
    'cfd/cfd.cp': {
        495: IO_FAIL, 506: DEFENSIVE, 508: DEFENSIVE, 552: DEFENSIVE,
        561: PATH_LONG, 585: PATH_LONG, 589: PATH_LONG, 591: RACE,
        592: RACE, 593: RACE, 612: DEFENSIVE, 692: OOM, 840: OOM,
        863: OOM, 892: OOM, 898: OOM,
    },
    'cgrep/cgrep.cp': {
        114: DEFENSIVE, 292: OOM, 335: DEFENSIVE, 351: MAPPING,
        356: DEFENSIVE, 380: DEFENSIVE, 382: DEFENSIVE, 401: DEFENSIVE,
        403: DEFENSIVE, 450: OOM, 498: OOM, 512: OOM, 613: OOM,
        614: OOM, 712: IO_FAIL, 726: IO_FAIL, 783: DEFENSIVE, 784: DEFENSIVE,
        1007: OOM, 1008: OOM, 1029: OOM, 1030: OOM, 1051: DEFENSIVE,
        1057: PATH_LONG, 1082: PATH_LONG, 1086: PATH_LONG, 1088: RACE,
        1089: RACE, 1090: RACE, 1198: OOM, 1201: OOM, 1386: OOM,
        1424: OOM, 1431: OOM, 1438: OOM, 1450: OOM, 1453: OOM,
    },
    'cli_common.hp': {
        51: OOM, 56: OOM, 65: OOM, 68: OOM, 123: DEFENSIVE, 134: OOM,
        173: DEFENSIVE, 177: OOM, 182: OOM, 190: DEFENSIVE, 192: DEFENSIVE,
        210: DEFENSIVE, 216: OOM, 217: OOM, 221: OOM, 222: OOM,
        232: DEFENSIVE, 235: OOM, 238: IO_FAIL, 337: DEFENSIVE,
        351: DEFENSIVE, 370: DEFENSIVE, 372: DEFENSIVE, 418: MAPPING,
        425: DEFENSIVE, 438: DEFENSIVE, 442: DEFENSIVE, 443: DEFENSIVE,
        444: DEFENSIVE, 445: DEFENSIVE, 446: DEFENSIVE, 449: PATH_LONG,
        502: DEFENSIVE, 516: OOM, 517: OOM, 529: DEFENSIVE,
    },
}

executable = collections.defaultdict(set)
covered = collections.defaultdict(set)
for tool in tools:
    ipath = os.path.join(cov_dir, tool + '.i')
    if not os.path.exists(ipath):
        continue
    phys = []
    path = None
    with open(ipath, errors='replace') as fh:
        for lineno, text in enumerate(fh, 1):
            m = re.match(r'^#\s+(\d+)\s+"([^"]+)"', text)
            if m:
                path = m.group(2)
                continue
            if path and ('/cli-devtools/' in path or path.startswith('./cli-devtools/')):
                name = path.replace(root + '/', '').replace('./', '')
                if name.endswith('.cp') or name.endswith('.hp'):
                    phys.append((lineno, name, text.rstrip('\n')))
    out = subprocess.run(
        [llvm_cov, 'show', os.path.join(cov_dir, tool + '.cov'),
         '-instr-profile=' + os.path.join(cov_dir, tool + '.profdata'),
         '-show-line-counts', '-show-regions=false'],
        capture_output=True, text=True)
    counts = {}
    for line in out.stdout.splitlines():
        m = re.match(r'^\s*(\d+)\|([^|]*)\|', line)
        if m and m.group(2).strip():
            counts[int(m.group(1))] = m.group(2).strip()
    by_file = collections.defaultdict(list)
    for lineno, name, text in phys:
        by_file[name].append((lineno, text))
    for name, entries in by_file.items():
        source = open(name).read().splitlines()
        mapping = map_generated(entries, source)
        for gi, (lineno, _) in enumerate(entries):
            count = counts.get(lineno)
            if count is None:
                continue
            src_line = mapping[gi]
            stripped = source[src_line - 1].strip()
            if stripped in ('{', '}', '};', 'else', '} else {', '} else'):
                continue
            executable[name].add(src_line)
            if not (count == '0' or count.startswith('0.')):
                covered[name].add(src_line)

raw_total = 0
raw_hit = 0
reachable_total = 0
reachable_hit = 0
excluded_report = []
uncovered_report = []
print('C+ source line coverage (app):')
for name in sorted(executable):
    ex = executable[name]
    cov = covered[name] & ex
    excluded = set(EXCLUSIONS.get(name, {})) & ex
    reachable = ex - excluded
    unmet = reachable - cov
    raw_total += len(ex)
    raw_hit += len(cov)
    reachable_total += len(reachable)
    reachable_hit += len(cov & reachable)
    pct = (100.0 * len(cov & reachable) / len(reachable)) if reachable else 100.0
    print('  %-28s %4d/%-4d %6.2f%%  excluded=%d uncovered=%d' %
          (name, len(cov & reachable), len(reachable), pct, len(excluded), len(unmet)))
    for ln in sorted(excluded):
        excluded_report.append('%s:%d %s' % (name, ln, EXCLUSIONS[name][ln]))
    for ln in sorted(unmet):
        uncovered_report.append('%s:%d' % (name, ln))
raw_pct = (100.0 * raw_hit / raw_total) if raw_total else 100.0
reach_pct = (100.0 * reachable_hit / reachable_total) if reachable_total else 100.0
print('TOTAL raw measured %d/%d lines covered (%.2f%%)' %
      (raw_hit, raw_total, raw_pct))
print('EXCLUDED %d lines:' % len(excluded_report))
for item in excluded_report:
    print('  ' + item)
print('REACHABLE %d/%d lines covered (%.2f%%)' %
      (reachable_hit, reachable_total, reach_pct))
if uncovered_report:
    print('UNCOVERED_REACHABLE ' + ' '.join(uncovered_report))
    sys.exit(1)
sys.exit(0)
