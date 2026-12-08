"""M2 canonical ASCII JSON, strict input, and content identities."""

import base64
import hashlib
import json


class Refusal(ValueError):
    def __init__(self, code, detail, exit_code=11):
        super().__init__(f"{code}: {detail}")
        self.code, self.detail, self.exit_code = code, detail, exit_code


def b64(value):
    return base64.b64encode(value).decode("ascii")


def unb64(value):
    try:
        result = base64.b64decode(value, validate=True)
        if b64(result) != value:
            raise ValueError("noncanonical base64")
        return result
    except (ValueError, TypeError) as exc:
        raise Refusal("BAD_BASE64", str(exc)) from exc


def sha(value):
    return hashlib.sha256(value).hexdigest()


def canonical(value):
    def encode(v):
        if v is None:
            return "null"
        if isinstance(v, bool):
            return "true" if v else "false"
        if isinstance(v, int) and abs(v) <= 2**53 - 1:
            return str(v)
        if isinstance(v, str):
            parts = ['"']
            for c in v:
                n = ord(c)
                if 0xD800 <= n <= 0xDFFF:
                    raise Refusal("BAD_STRING", "isolated surrogate")
                if c in ('"', "\\"):
                    parts.append("\\" + c)
                elif n < 32 or n >= 127:
                    if n <= 65535:
                        parts.append("\\u%04x" % n)
                    else:
                        n -= 65536
                        parts.append("\\u%04x\\u%04x" % (0xD800 + (n >> 10), 0xDC00 + (n & 1023)))
                else:
                    parts.append(c)
            return "".join(parts) + '"'
        if isinstance(v, list):
            return "[" + ",".join(encode(x) for x in v) + "]"
        if isinstance(v, dict) and all(isinstance(k, str) for k in v):
            return "{" + ",".join(encode(k) + ":" + encode(v[k]) for k in sorted(v)) + "}"
        raise Refusal("BAD_JSON_TYPE", type(v).__name__)
    return (encode(value) + "\n").encode("ascii")


def strict_load(data):
    def pairs(items):
        result = {}
        for k, v in items:
            if k in result:
                raise Refusal("DUPLICATE_KEY", k)
            result[k] = v
        return result
    def invalid(value):
        raise Refusal("BAD_JSON_TYPE", value)
    try:
        result = json.loads(data, object_pairs_hook=pairs, parse_float=invalid, parse_constant=invalid)
        canonical(result)  # scalar strings and safe integers, including keys
        return result
    except (UnicodeError, json.JSONDecodeError) as exc:
        raise Refusal("BAD_JSON", str(exc)) from exc


def identity(kind, key):
    return kind + ":" + sha(canonical(key))
