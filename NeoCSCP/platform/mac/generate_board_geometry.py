#!/usr/bin/env python3
"""Regenerate board geometry from the active Windows VM tables.

Supersedes the conditional-blind MacroTable in the TEM-0066 extraction fixture.
Only placements are regenerated; resource declarations and input policy stay
intact. Run --write after a source change, and --check before packaging.
"""
import argparse
import hashlib
import json
import re
import subprocess
from pathlib import Path
import xml.etree.ElementTree as ET

MACHINES = 'tk85 tk80bs ex80bs mp85 smb80te crc80 ys6464a bx1 babbage2nd trnjr'.split()
ROOT = Path(__file__).resolve().parents[3]


def table(text, name, columns):
    body = re.search(r'\b' + name + r'\s*\[\s*\]\s*=\s*\{(.*?)\};', text, re.S)
    if not body:
        raise ValueError('missing table: ' + name)
    rows = []
    for row in re.findall(r'\{([^{}]+)\}', body[1]):
        values = []
        for expr in row.split(','):
            expr = expr.strip()
            if not re.fullmatch(r'[0-9a-fA-FxX()+*/% \t\n-]+', expr):
                raise ValueError('unresolved table expression: ' + expr)
            values.append(int(eval(expr.replace('/', '//'), {'__builtins__': {}}, {})))
        if len(values) != columns:
            raise ValueError('unexpected table row: ' + row)
        rows.append(values)
    if not rows:
        raise ValueError('empty table: ' + name)
    return rows


def source_geometry(machine):
    project = ROOT / 'vc++2017' / (machine + '.vcxproj')
    names = set()
    for node in ET.parse(project).iter():
        if node.tag.split('}')[-1] == 'PreprocessorDefinitions':
            names.update(x for x in (node.text or '').split(';')
                         if re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*', x))
    header = ROOT / 'src/vm' / ('tk80bs' if machine == 'tk85' else machine)
    header = header / (header.name + '.h')
    raw = header.read_bytes()
    # No includes are needed for preprocessing these local integer tables.
    # Keep all directives and conditional branches for the real preprocessor.
    text = re.sub(r'^\s*#include[^\n]*', '', raw.decode('utf-8', 'replace'), flags=re.M)
    text += '\n#ifdef MAX_DRAW_RANGES\nint neocscp_geometry_range_limit = MAX_DRAW_RANGES;\n#endif\n'
    result = subprocess.run(['clang++', '-E', '-P', '-x', 'c++',
                             *['-D' + n for n in sorted(names)], '-'],
                            input=text, text=True, capture_output=True, check=True).stdout
    ranges = table(result, 'vm_ranges', 4)
    limit = re.search(r'int neocscp_geometry_range_limit = (\d+);', result)
    if limit:
        ranges = ranges[:int(limit[1])]
    return table(result, 'vm_buttons', 5), ranges, {
        'generator': str(Path(__file__).relative_to(ROOT)),
        'header': str(header.relative_to(ROOT)),
        'header_sha256': hashlib.sha256(raw).hexdigest(),
        'project': str(project.relative_to(ROOT)),
        'defines': sorted(names),
        'preprocessing': 'clang++ -E -P (local header, includes omitted)',
    }


def regenerated(machine, original):
    document = json.loads(json.dumps(original))
    buttons, ranges, provenance = source_geometry(machine)
    layers = {layer['id']: layer for layer in document['layers']}
    actual = [layer for layer in document['layers'] if layer['id'].startswith('button')]
    if len(actual) != len(buttons):
        raise ValueError(machine + ': button count mismatch')
    changes = []
    for prefix, rows in [('button', buttons), ('vm_region', ranges)]:
        for i, values in enumerate(rows):
            identity = f'{prefix}{i:02d}'
            if identity not in layers:
                raise ValueError(machine + ': missing layer ' + identity)
            layer = layers[identity]
            rectangle = dict(zip(('x', 'y', 'width', 'height'), values[:4]))
            if layer['destination'] != rectangle:
                changes.append({'layer': identity, 'before': layer['destination'], 'after': rectangle})
            layer['destination'] = rectangle
            if prefix == 'vm_region':
                layer['source'] = rectangle.copy()
            else:
                hit = next(h for h in document['hit_regions'] if h['placement_id'] == identity)
                if int(hit['legacy_code_literal'], 16) != values[4]:
                    raise ValueError(machine + ': code mismatch at ' + identity)
    document['geometry_derivation'] = provenance
    return document, changes


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--write', action='store_true')
    parser.add_argument('--check', action='store_true')
    parser.add_argument('--evidence', type=Path)
    args = parser.parse_args()
    records, drift, pending = [], [], []
    for machine in MACHINES:
        path = ROOT / 'persistent_datas/neo/boards' / (machine + '.json')
        original = json.loads(path.read_text())
        document, changes = regenerated(machine, original)
        records.append({'machine': machine, 'button_count': len(document['hit_regions']),
                        'changes': changes, 'provenance': document['geometry_derivation']})
        if original != document:
            drift.append(machine)
            if args.write:
                pending.append((path, document))
        print(machine + ': ' + str(len(changes)) + ' geometry differences')
    for path, document in pending:
        path.write_text(json.dumps(document, ensure_ascii=False, indent=2, sort_keys=True) + '\n')
    if args.evidence:
        args.evidence.parent.mkdir(parents=True, exist_ok=True)
        args.evidence.write_text(json.dumps(records, ensure_ascii=False, indent=2) + '\n')
    if args.check and drift:
        raise SystemExit('board data requires regeneration: ' + ', '.join(drift))


if __name__ == '__main__':
    main()
