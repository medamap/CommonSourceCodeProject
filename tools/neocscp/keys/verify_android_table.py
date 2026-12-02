#!/usr/bin/env python3
"""Independent source oracle; deliberately does not share generator functions."""
import hashlib,json,re,sys
from pathlib import Path
root=Path(__file__).resolve().parents[3]; doc=json.loads(Path(sys.argv[1]).read_text()); rows=doc["rows"]
defines={m.group(1):int(m.group(2),0) for m in re.finditer(r"^#define\s+(VK_[A-Z0-9_]+)\s+(0x[0-9A-Fa-f]+|[0-9]+)",(root/"src/Android/windows_define.h").read_text(),re.M)}
text=(root/"src/Android/osd.h").read_text(errors="surrogateescape"); begin=text.index("static uint8_t androidToAndroidToVk"); part=text[begin:text.index("};",begin)]
actual=[]; state="default"
for no,line in enumerate(part.splitlines(),text[:begin].count("\n")+1):
 if "#if defined(_HAS_TENKEY)" in line: state="has_tenkey"
 elif line.startswith("#else") and state=="has_tenkey": state="no_tenkey"
 elif line.startswith("#endif"): state="default"
 m=re.search(r"\{\s*(VK_[A-Z0-9_]+|0)\s*,\s*(AKEYCODE_[A-Z0-9_]+).*?//\s*(\d+)\s+(AKEYCODE_[A-Z0-9_]+)",line)
 if m:
  sym,_,code,host=m.groups(); actual.append({"order":len(actual),"host_code":int(code),"host_symbol":host,"legacy_symbol":None if sym=="0" else sym,"legacy_vk":None if sym=="0" else defines[sym],"condition":state,"line":no,"unmapped":sym=="0"})
assert actual==rows, "source table differs (symbol/value/host/condition/line/order/multiset)"
assert doc["source_sha256"]==hashlib.sha256((root/"src/Android/osd.h").read_bytes()).hexdigest(),"stale source hash"
if "--self-test" in sys.argv:
 tampered=json.loads(json.dumps(rows)); next(row for row in tampered if row["legacy_vk"] is not None)["legacy_vk"]+=1
 assert actual!=tampered, "negative oracle mutation was not detected"
 print("negative_tamper_oracle=detected")
print("rows=%d exact_columns_multiset_order=ok"%len(rows))
