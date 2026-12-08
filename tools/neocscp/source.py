"""Read an explicit Git snapshot, never follow symlinks or gitlinks."""

import os
import re
import subprocess

from .canonical import Refusal, b64, sha, canonical


def git(root, *args, data=None):
    try:
        return subprocess.run(["git", "-C", os.fspath(root), *args], input=data,
                              check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE).stdout
    except subprocess.CalledProcessError as exc:
        raise Refusal("INPUT_UNAVAILABLE", exc.stderr.decode("utf-8", "replace")) from exc


def display(path):
    try:
        return path.decode("utf-8", "strict")
    except UnicodeError:
        return None


def categories(path):
    low = path.lower()
    parts = low.split(b"/")
    result = []
    if low.endswith((b".vcxproj", b".vcproj", b".props", b".targets", b".gradle", b".gradle.kts")) or parts[-1] == b"cmakelists.txt":
        result.append("build-candidate")
    if path.startswith(b"androidstudio/app/src/main/cpp/") and low.endswith(b".txt"):
        result.append("build-candidate")
    if b"buildbatch" in parts and low.endswith(b".csv"):
        result.append("build-candidate")
    if b"res" in parts:
        result.append("resource-tree")
    if low.endswith((b".rc", b".ico")):
        result.append("resource-file")
    if low.endswith(b".cpp") and (b"menu" in parts[-1] or b"menu" in parts[:-1]):
        result.append("menu-candidate")
    if path in (b"src/config.cpp", b"src/config.h", b"src/vm/vm.h", b"src/res/resource.h", b"src/Android/menu/BaseMenu.h", b"src/win32/winmain.cpp"):
        result.append("content-anchor")
    return sorted(set(result))


def parser_role(path, mode):
    if mode not in ("100644", "100755"):
        return "opaque"
    if re.fullmatch(rb"(?:vc\+\+2017|tool/any2d88)/[^/]+\.vcxproj", path):
        return "xml"
    if path == b"androidstudio/app/build.gradle":
        return "gradle"
    if path.startswith(b"androidstudio/app/src/main/cpp/") and path.endswith(b".txt"):
        return "cmake"
    if path in (b"src/config.cpp", b"src/config.h", b"src/res/resource.h", b"src/vm/vm.h"):
        return "cpp"
    if path.startswith(b"src/vm/") and path.endswith(b".h"):
        return "cpp-header"
    if path.endswith(b".rc"):
        return "rc"
    return "opaque"


class Snapshot:
    def __init__(self, root, revision="HEAD"):
        self.root = root
        self.commit = git(root, "rev-parse", "--verify", revision + "^{commit}").strip().decode("ascii")
        self.tree = git(root, "rev-parse", self.commit + "^{tree}").strip().decode("ascii")
        self.object_format = git(root, "rev-parse", "--show-object-format").strip().decode("ascii")
        rows = git(root, "ls-tree", "-r", "-t", "-z", "--full-tree", self.commit).split(b"\0")
        self.entries, self.blobs = {}, {}
        for row in rows:
            if not row:
                continue
            meta, path = row.split(b"\t", 1)
            mode, kind, oid = meta.decode("ascii").split()
            self.entries[path] = {"path_bytes_base64": b64(path), "display_path": display(path),
                                  "mode": mode, "kind": kind, "blob_oid": oid,
                                  "sha256": None, "byte_size": None,
                                  "categories": categories(path), "parser": parser_role(path, mode),
                                  "encoding_status": "not-decoded"}
        oids = sorted({e["blob_oid"] for e in self.entries.values() if e["kind"] == "blob"})
        result = git(root, "cat-file", "--batch", data=b"".join(x.encode() + b"\n" for x in oids))
        pos = 0
        for oid in oids:
            end = result.index(b"\n", pos)
            got_oid, kind, length = result[pos:end].split()
            length = int(length)
            blob = result[end + 1:end + 1 + length]
            if got_oid.decode() != oid or kind != b"blob" or len(blob) != length:
                raise Refusal("BAD_OID", oid)
            import hashlib
            actual = hashlib.new(self.object_format, b"blob " + str(length).encode() + b"\0" + blob).hexdigest()
            if actual != oid:
                raise Refusal("BAD_OID", oid)
            self.blobs[oid] = blob
            pos = end + length + 2
        if pos != len(result):
            raise Refusal("BAD_OID", "unexpected batch bytes")
        for entry in self.entries.values():
            if entry["kind"] == "blob":
                blob = self.blobs[entry["blob_oid"]]
                entry.update(sha256=sha(blob), byte_size=len(blob))

    def read(self, path):
        return self.blobs[self.entries[path]["blob_oid"]]

    def manifest(self):
        rows = [self.entries[p] for p in sorted(self.entries)]
        discovery = [{k: e[k] for k in ("path_bytes_base64", "mode", "kind", "blob_oid")} for e in rows]
        declared = [e for e in rows if e["parser"] != "opaque" or e["categories"]]
        return {"schema_version": "0.1.0-foundation", "object_format": self.object_format,
                "source_commit": self.commit, "source_tree": self.tree, "entries": rows,
                "discovery_digest": sha(canonical(discovery)), "declared_input_digest": sha(canonical(declared))}


def resolve(snapshot, source, literal, windows=False):
    """Lexical relative resolution; unknown expressions are never evaluated."""
    if windows:
        literal = literal.replace(b"\\", b"/")
    if not literal or re.search(rb"[$%*?;]", literal) or literal.startswith((b"/", b"\\")) or re.match(rb"[A-Za-z]:", literal):
        return None, "external_unresolved"
    parts = source.split(b"/")[:-1]
    for part in literal.split(b"/"):
        if part in (b".", b""):
            continue
        if part == b"..":
            if not parts:
                return None, "root_escape"
            parts.pop()
        else:
            parts.append(part)
        prefix = b"/".join(parts)
        e = snapshot.entries.get(prefix)
        if e and e["mode"] in ("120000", "160000"):
            return b64(b"/".join(parts)), "symlink_unexpanded" if e["mode"] == "120000" else "gitlink_unexpanded"
    target = b"/".join(parts)
    return b64(target), "resolved_static" if target in snapshot.entries else "missing_local"
