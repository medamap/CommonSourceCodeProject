#!/usr/bin/env python3
"""Resolve a CSCP build target's application name mechanically.

Chain (boss teaching, 2026-11-21, verified against real files):
  1. vc++2017/{machine}.vcxproj  -> preprocessor definitions (e.g. _X1TURBO)
  2. src/vm/vm.h                 -> the conditional dispatch for those
                                    definitions names the included machine
                                    header (e.g. "x1/x1.h")
  3. that header                 -> the DEVICE_NAME / CONFIG_NAME pair whose
                                    guarding conditions are satisfied by the
                                    vcxproj's definition set is the answer.
                                    DEVICE_NAME is the application name;
                                    CONFIG_NAME is expected to equal
                                    {machine} (variants that share a base
                                    config are flagged, not guessed).

Matching model: each conditional branch on a define's path is a descriptor
  ('pos', {A, B})  branch taken when any of A/B is defined (|| semantics;
                   also used for &&-joined defined() lists, which the
                   ambiguity flag backstops)
  ('neg', X)       #ifndef X: taken when X is not defined
  ('else', T)      #else of a chain that tested T: taken when no symbol
                   of T is defined
  ('any',)         condition tests no symbol (include guards etc.)
  ('never',)       #if 0
A define matches a definition set D when every descriptor on its path is
satisfied by D. Exactly one distinct matching pair resolves the machine;
zero or several pairs are flagged with the reason.

Usage:
  resolve_machine_name.py --root <tree> --machine x1turbo
  resolve_machine_name.py --root <tree> --all

Output is JSON. Stdlib only. Sources are decoded lossily (the tokens of
interest are ASCII even in Shift_JIS files).
"""

import argparse
import json
import re
import sys
from pathlib import Path

DEFINE_RE = re.compile(r'^\s*#\s*define\s+(DEVICE_NAME|CONFIG_NAME)\s+"([^"]*)"')
INCLUDE_RE = re.compile(r'^\s*#\s*include\s+"([^"]+\.h)"')
COND_RE = re.compile(r'^\s*#\s*(ifdef|ifndef|if|elif|else|endif)\b\s*(.*)$')
DEFINED_RE = re.compile(r'defined\s*\(\s*([A-Za-z_][A-Za-z0-9_]*)\s*\)')
IDENT_RE = re.compile(r'^([A-Za-z_][A-Za-z0-9_]*)$')
PREPROC_RE = re.compile(r'<PreprocessorDefinitions>([^<]*)</PreprocessorDefinitions>')


def read_lines(path):
    return path.read_bytes().decode('utf-8', errors='replace').splitlines()


def branch_descriptor(directive, rest, tested):
    """Descriptor for one branch; `tested` = symbols of earlier branches."""
    rest = rest.strip()
    if directive == 'else':
        return ('else', frozenset(tested))
    if directive == 'ifdef':
        m = IDENT_RE.match(rest)
        return ('pos', frozenset([m.group(1)])) if m else ('any',)
    if directive == 'ifndef':
        m = IDENT_RE.match(rest)
        return ('neg', m.group(1)) if m else ('any',)
    if rest == '0':
        return ('never',)
    syms = frozenset(DEFINED_RE.findall(rest))
    return ('pos', syms) if syms else ('any',)


def walk(lines):
    """Yield (kind, payload, path) for includes and DEVICE/CONFIG defines.

    path is a tuple of branch descriptors, outermost first.
    """
    stack = []  # frames: {'desc': descriptor, 'tested': set}
    for line in lines:
        m = COND_RE.match(line)
        if m:
            directive, rest = m.group(1), m.group(2)
            if directive in ('if', 'ifdef', 'ifndef'):
                stack.append({'desc': branch_descriptor(directive, rest, set()),
                              'tested': set()})
            elif directive == 'elif':
                if stack:
                    frame = stack[-1]
                    if frame['desc'][0] == 'pos':
                        frame['tested'] |= frame['desc'][1]
                    frame['desc'] = branch_descriptor(directive, rest, frame['tested'])
            elif directive == 'else':
                if stack:
                    frame = stack[-1]
                    if frame['desc'][0] == 'pos':
                        frame['tested'] |= frame['desc'][1]
                    frame['desc'] = ('else', frozenset(frame['tested']))
            elif directive == 'endif':
                if stack:
                    stack.pop()
            continue
        path = tuple(f['desc'] for f in stack)
        im = INCLUDE_RE.match(line)
        if im:
            yield ('include', im.group(1), path)
            continue
        dm = DEFINE_RE.match(line)
        if dm:
            yield ('define', (dm.group(1), dm.group(2)), path)


def descriptor_satisfied(desc, defines):
    kind = desc[0]
    if kind == 'pos':
        return bool(desc[1] & defines)
    if kind == 'neg':
        return desc[1] not in defines
    if kind == 'else':
        return not (desc[1] & defines)
    if kind == 'any':
        return True
    if kind == 'never':
        return False
    return False


def path_matches(path, defines):
    return all(descriptor_satisfied(d, defines) for d in path)


def vm_dispatch(vm_h):
    """Map symbol -> included header paths (relative to src/vm/)."""
    dispatch = {}
    for kind, payload, path in walk(read_lines(vm_h)):
        if kind != 'include' or '/' not in payload:
            continue
        for desc in path:
            if desc[0] == 'pos':
                for sym in desc[1]:
                    dispatch.setdefault(sym, set()).add(payload)
    return {sym: sorted(paths) for sym, paths in dispatch.items()}


def header_name_pairs(header_path):
    """Group DEVICE_NAME/CONFIG_NAME defines by their guarding path."""
    groups = {}
    for kind, payload, path in walk(read_lines(header_path)):
        if kind != 'define':
            continue
        name, value = payload
        groups.setdefault(path, {})[name] = value
    pairs = []
    for path, defines in groups.items():
        if 'DEVICE_NAME' in defines or 'CONFIG_NAME' in defines:
            pairs.append({'path': path,
                          'device_name': defines.get('DEVICE_NAME'),
                          'config_name': defines.get('CONFIG_NAME')})
    return pairs


def vcxproj_defines(vcxproj_path):
    text = vcxproj_path.read_bytes().decode('utf-8', errors='replace')
    defines = []
    for block in PREPROC_RE.findall(text):
        for token in block.split(';'):
            token = token.strip()
            if token.startswith('$(') or not token:
                continue
            if re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*', token) and token not in defines:
                defines.append(token)
    return defines


def resolve(root, machine, dispatch):
    result = {'machine': machine, 'status': 'flagged', 'reason': None,
              'symbol': None, 'header': None,
              'device_name': None, 'config_name': None}
    vcxproj = root / 'vc++2017' / f'{machine}.vcxproj'
    if not vcxproj.exists():
        result['reason'] = f'vcxproj not found: {vcxproj}'
        return result
    defines = vcxproj_defines(vcxproj)
    define_set = frozenset(defines)
    candidates = [s for s in defines if s in dispatch]
    headers = sorted({h for s in candidates for h in dispatch[s]})
    if not candidates:
        result['reason'] = 'no preprocessor definition in vcxproj is a vm.h dispatch symbol'
        result['defines'] = defines
        return result
    if len(headers) != 1:
        result['reason'] = f'dispatch symbols {candidates} map to multiple headers {headers}'
        return result
    header_rel = headers[0]
    result['symbol'] = candidates[0]
    result['header'] = header_rel
    header_path = root / 'src' / 'vm' / header_rel
    if not header_path.exists():
        result['reason'] = f'header not found: {header_path}'
        return result
    pairs = header_name_pairs(header_path)
    matched = {(p['device_name'], p['config_name'])
               for p in pairs if path_matches(p['path'], define_set)}
    if len(matched) == 0:
        result['reason'] = f'no DEVICE_NAME/CONFIG_NAME block in {header_rel} matches defines {defines}'
        return result
    if len(matched) > 1:
        result['reason'] = f'ambiguous: {len(matched)} blocks in {header_rel} match defines {defines}: {sorted(matched)}'
        return result
    device_name, config_name = next(iter(matched))
    result['device_name'] = device_name
    result['config_name'] = config_name
    if not device_name or not config_name:
        result['reason'] = f'incomplete pair in {header_rel} for defines {defines}'
        return result
    if config_name != machine:
        result['status'] = 'flagged'
        result['reason'] = (f"CONFIG_NAME '{config_name}' != machine '{machine}' "
                            f"(pair extracted; variant sharing a base config?)")
        return result
    result['status'] = 'resolved'
    return result


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--root', required=True, help='CSCP tree root (contains src/vm/vm.h and vc++2017/)')
    ap.add_argument('--machine', help='single build target name (vcxproj basename)')
    ap.add_argument('--all', action='store_true', help='resolve every vc++2017/*.vcxproj')
    args = ap.parse_args(argv)

    root = Path(args.root)
    vm_h = root / 'src' / 'vm' / 'vm.h'
    if not vm_h.exists():
        print(json.dumps({'error': f'vm.h not found: {vm_h}'}))
        return 2
    dispatch = vm_dispatch(vm_h)

    if args.all:
        machines = sorted(p.stem for p in (root / 'vc++2017').glob('*.vcxproj'))
        results = [resolve(root, m, dispatch) for m in machines]
        resolved = [r for r in results if r['status'] == 'resolved']
        flagged = [r for r in results if r['status'] != 'resolved']
        print(json.dumps({
            'total': len(results),
            'resolved': len(resolved),
            'flagged': len(flagged),
            'flagged_machines': [{'machine': r['machine'], 'reason': r['reason'],
                                  'device_name': r['device_name'],
                                  'config_name': r['config_name']} for r in flagged],
        }, ensure_ascii=False, indent=2))
        return 0
    if args.machine:
        print(json.dumps(resolve(root, args.machine, dispatch), ensure_ascii=False, indent=2))
        return 0
    ap.error('either --machine or --all is required')
    return 2


if __name__ == '__main__':
    sys.exit(main())
