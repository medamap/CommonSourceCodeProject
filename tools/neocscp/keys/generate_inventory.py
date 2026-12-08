#!/usr/bin/env python3
"""Create a deterministic, source-backed *partial* key inventory.

This tool never edits source.  It refuses symlinks, an existing destination, and
atomically publishes its data only after all content digests are known.
"""
import argparse, base64, hashlib, json, os, re, shutil, tempfile, subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
def tracked_source_files():
    names = subprocess.check_output(["git", "ls-files", "-z"], cwd=ROOT).split(b"\0")
    return [Path(name.decode("utf-8")) for name in names if name and name.startswith(b"src/")
            and Path(name.decode("utf-8")).suffix.lower() in {".c", ".cc", ".cpp", ".h", ".hpp"}]

def digest(b): return hashlib.sha256(b).hexdigest()
def b64(b): return base64.b64encode(b).decode("ascii")
def blob_oid(rel):
    return subprocess.check_output(["git", "rev-parse", "HEAD:" + str(rel)], cwd=ROOT, text=True).strip()
def evidence(rel, data, start, end, line, occurrence):
    raw=data[start:end]
    return {"path": str(rel), "path_bytes_base64":b64(os.fsencode(str(rel))), "blob_oid":blob_oid(rel), "sha256": digest(data), "byte_start": start, "byte_end": end,
            "line": line, "occurrence": occurrence, "raw_bytes_base64":b64(raw), "raw_utf8_display":raw.decode("utf-8", "replace")}
def rows_for(rel):
    path = ROOT / rel
    if path.is_symlink() or not path.is_file(): raise RuntimeError("refuse non-regular source: " + str(rel))
    data = path.read_bytes(); out=[]; off=0; occ=0
    for line_no, raw in enumerate(data.splitlines(keepends=True), 1):
        if b"VK_" in raw or b"key_down(" in raw or b"key_up(" in raw or b"HAS_TENKEY" in raw or b"androidToAndroidToVk" in raw:
            out.append(evidence(rel, data, off, off+len(raw), line_no, occ)); occ += 1
        off += len(raw)
    return data, out
def android_table():
    """Extract ordered androidToAndroidToVk rows; 0 remains explicitly unmapped."""
    rel=Path("src/Android/osd.h"); data=(ROOT/rel).read_bytes(); text=data.decode("utf-8", "surrogateescape")
    define_text=(ROOT/"src/Android/windows_define.h").read_text(encoding="utf-8",errors="surrogateescape")
    defs={}
    for m in re.finditer(r"^#define\s+(VK_[A-Z0-9_]+)\s+(0x[0-9A-Fa-f]+|[0-9]+)",define_text,re.M): defs[m.group(1)]=int(m.group(2),0)
    start=text.index("static uint8_t androidToAndroidToVk")
    section=text[start:text.index("};",start)]
    rows=[]; condition="default"; order=0
    for line_no,line in enumerate(section.splitlines(), text[:start].count("\n")+1):
        if "#if defined(_HAS_TENKEY)" in line: condition="has_tenkey"
        elif line.startswith("#else") and condition=="has_tenkey": condition="no_tenkey"
        elif line.startswith("#endif"): condition="default"
        m=re.search(r"\{\s*(VK_[A-Z0-9_]+|0)\s*,\s*(AKEYCODE_[A-Z0-9_]+).*?//\s*([0-9]+)\s+(AKEYCODE_[A-Z0-9_]+)",line)
        if not m: continue
        sym, _, code, host = m.groups(); legacy=defs.get(sym) if sym != "0" else None
        rows.append({"order":order,"host_code":int(code),"host_symbol":host,"legacy_symbol":None if sym=="0" else sym,"legacy_vk":legacy,"condition":condition,"line":line_no,"unmapped":sym=="0"});order+=1
    return rows
def generated_header(rows):
    useful=[r for r in rows if not r["unmapped"] and r["legacy_vk"] is not None]
    entries=",\n".join('  {%d, %d, "%s", "%s", "%s"}'%(r['host_code'],r['legacy_vk'],r['host_symbol'],r['legacy_symbol'],r['condition']) for r in useful)
    return """#pragma once
#include \"neo/input.hpp\"
#include <vector>
#include <cstring>
namespace neo::generated_android {
struct Row { unsigned host_code; int legacy_vk; const char* host_symbol; const char* legacy_symbol; const char* condition; };
static constexpr Row kRows[] = {\n%s\n};
inline ImmutableKeyProfile make_profile(bool mz_escape_to_bs, bool has_tenkey) {
 std::vector<Mapping> rows; rows.reserve(sizeof(kRows)/sizeof(kRows[0]));
 for(const auto& r:kRows) { if((std::strcmp(r.condition,\"has_tenkey\")==0&&!has_tenkey)||(std::strcmp(r.condition,\"no_tenkey\")==0&&has_tenkey)) continue; int vk=(mz_escape_to_bs && r.host_code==111)?8:r.legacy_vk; rows.push_back({{\"android\",r.host_code,0,KeyLocation::Standard},{std::string(\"Keyboard.Legacy.\")+r.legacy_symbol},vk,1}); }
 return ImmutableKeyProfile(std::move(rows));
}
} // namespace neo::generated_android
""" % entries
def main():
    ap=argparse.ArgumentParser(); ap.add_argument("--output", required=True); args=ap.parse_args()
    out=Path(args.output).resolve()
    if out.exists(): raise SystemExit("refuse existing output: " + str(out))
    if any(part == ".." for part in out.parts): raise SystemExit("unsafe output")
    collected=[]; sources=[]
    for rel in tracked_source_files():
        data, rows=rows_for(rel); sources.append({"path":str(rel), "sha256":digest(data), "bytes":len(data)}); collected.extend(rows)
    table=android_table()
    profile={"format":"neo-key-profile-v1", "status":"source-derived-partial-not-platform-approved",
      "fixture_bindings":[
        {"host":{"platform":"android","code":59,"scan":0,"location":"left"},"virtual":"Keyboard.Shift.Left","legacy_vk":16,"condition":"source table maps AKEYCODE_SHIFT_LEFT to VK_LSHIFT; bridge aggregates legacy modifier", "source":"src/Android/osd.h:1033"},
        {"host":{"platform":"android","code":60,"scan":0,"location":"right"},"virtual":"Keyboard.Shift.Right","legacy_vk":16,"condition":"source table maps AKEYCODE_SHIFT_RIGHT to VK_RSHIFT; bridge aggregates legacy modifier", "source":"src/Android/osd.h:1034"},
        {"host":{"platform":"android","code":111,"scan":0,"location":"standard"},"virtual":"Keyboard.Escape","legacy_vk":8,"condition":"MZ override changes Android Escape to BS in osd_input.cpp:47; machine-specific", "source":"src/Android/osd_input.cpp:47"},
        {"host":{"platform":"android","code":7,"scan":0,"location":"standard"},"virtual":"Keyboard.Digit0","legacy_vk":96,"condition":"_HAS_TENKEY branch maps host digit to VK_0 then machine tenkey policy; not host capability", "source":"src/Android/osd.h:968-990"}
      ], "selection_policy":"fixture-only; production mapper uses generated-android-key-table.hpp from android_table rows",
      "unsupported":["Apple native SDK integers", "baremetal mappings", "gamepad semantic bindings", "IME text-to-physical-key synthesis", "complete accepted M2 key table"]}
    inventory={"format":"neo-key-source-inventory-v1","status":"source-derived-partial","sources":sources,"occurrences":collected,
      "coverage_notes":["All tracked src C/C++ source files were scanned; occurrences are selected by VK_/key_down/key_up/HAS_TENKEY/androidToAndroidToVk.","This is a source index, not a complete all-platform approval table.","Q-KEY-01 accepted M2 inventory location was not found in datastore/m2/TEM-0011 inventory artifacts; that inventory is resource/menu scoped."]}
    table_doc={"format":"android-key-table-v1","source":"src/Android/osd.h::androidToAndroidToVk","source_sha256":digest((ROOT/"src/Android/osd.h").read_bytes()),"rows":table,"selection":{"mz_escape_to_bs":{"source":"src/Android/osd_input.cpp:47","effect":"row111 legacy VK 8 only when MZ policy selected"},"has_tenkey":{"source":"src/Android/osd.h:968","effect":"recorded branch selects Android soft-key columns; column0 legacy mapping remains source row value"}},"unsupported":["SDK integer values not defined by repository source","non-Android platform maps"]}
    payloads={"inventory.json":inventory,"android-source-profile.json":profile,"android-key-table.json":table_doc,"generated-android-key-table.hpp":generated_header(table)}
    parent=out.parent; parent.mkdir(parents=True, exist_ok=True)
    stage=Path(tempfile.mkdtemp(prefix=".keys-stage-", dir=parent))
    try:
        for name, obj in payloads.items():
            if isinstance(obj,str): (stage/name).write_text(obj,encoding="utf-8")
            else: (stage/name).write_text(json.dumps(obj, ensure_ascii=False, sort_keys=True, indent=2)+"\n", encoding="utf-8")
        manifest={"format":"neo-key-manifest-v1","tool":"tools/neocscp/keys/generate_inventory.py",
          "files":[{"path":n,"sha256":digest((stage/n).read_bytes()),"bytes":(stage/n).stat().st_size} for n in sorted(payloads)],
          "source_manifest_digest":digest(json.dumps(sources,sort_keys=True,separators=(",",":" )).encode())}
        (stage/"manifest.json").write_text(json.dumps(manifest,sort_keys=True,indent=2)+"\n", encoding="utf-8")
        os.replace(stage, out)
    except Exception:
        shutil.rmtree(stage, ignore_errors=True); raise
if __name__ == "__main__": main()
