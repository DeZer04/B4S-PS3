"""The PS3 platform keys for the Python tools, from an untracked local file.

No key is in this repository. load_key(NAME) looks, in this order, at
  $PS3_KEYS_FILE                       (a .json or a .h in the formats below)
  engine/keys/ps3_keys.local.json      (format: engine/keys/ps3_keys.template.json)
  engine/keys/ps3_keys.local.h         (the runtime's header: PS3_KEY_NAME { 16 bytes })
uses the first that exists, and returns the key's 16 bytes, or None when the key
is not set there. A caller then turns off what needs the key and says why
(HELP). Names and what each key is for: engine/keys/ps3_keys.template.h.
"""
import json
import os
import re

KEYS_DIR = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "keys"))
HELP = ("no PS3 keys: engine/keys/ps3_keys.local.json (or ps3_keys.local.h) is missing or lacks the key; "
        "copy engine/keys/ps3_keys.template.json and fill it in (README.md, \"Keys\")")

_keys = None


def _parse(path):
    with open(path, encoding="utf-8") as f:
        text = f.read()
    keys = {}
    if path.lower().endswith(".json"):
        for name, val in json.loads(text).items():
            if isinstance(val, str) and re.fullmatch(r"[0-9A-Fa-f]{32}", val.strip()):
                keys[name] = bytes.fromhex(val.strip())
    else:
        for name, body in re.findall(r"^\s*#\s*define\s+PS3_KEY_(\w+)\s*\{([^}]*)\}", text, re.M):
            vals = [int(v, 16) for v in re.findall(r"0[xX]([0-9A-Fa-f]{1,2})\b", body)]
            if len(vals) == 16:
                keys[name] = bytes(vals)
    return keys


def _load():
    global _keys
    if _keys is None:
        _keys = {}
        for path in (os.environ.get("PS3_KEYS_FILE"),
                     os.path.join(KEYS_DIR, "ps3_keys.local.json"),
                     os.path.join(KEYS_DIR, "ps3_keys.local.h")):
            if path and os.path.isfile(path):
                _keys = _parse(path)
                break
    return _keys


def load_key(name):
    """The 16 bytes of key NAME, or None when the local key file does not set it."""
    return _load().get(name)
