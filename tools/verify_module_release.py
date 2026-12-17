#!/usr/bin/env python3
"""Inspect Pilot module builds and verify final artifacts against the release index."""
import argparse
import hashlib
import json
import re
from pathlib import Path

INDEX = Path(__file__).resolve().parents[1] / "modules/modules.json"
RELEASES = "https://github.com/Himpq/Pilot/releases"
NUM = r"(?:0|[1-9][0-9]*)"
PRE = rf"(?:{NUM}|[0-9A-Za-z-]*[A-Za-z-][0-9A-Za-z-]*)"
VERSION = re.compile(rf"{NUM}\.{NUM}\.{NUM}(?:-{PRE}(?:\.{PRE})*)?(?:\+[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?")


def inspect_module(data, module_id):
    if (len(data) < 64 or data[:6] != b"\x7fELF\x02\x01" or
            data[16:20] != b"\x03\x00\xb7\x00"):
        raise ValueError("expected an AArch64 ELF64 shared object")
    marker = b"@PILOT_META@"
    if data.count(marker) != 1:
        raise ValueError("expected exactly one PILOT_MODULE_META record")
    payload, end, _ = data.split(marker, 1)[1][:256].partition(b"@")
    match = re.fullmatch(rb"id=([a-z0-9_]+);ver=([^;]+);caps=([ -~]*)", payload)
    if not end or not match:
        raise ValueError("invalid PILOT_MODULE_META record")
    name, version, _ = (field.decode("ascii") for field in match.groups())
    if name != module_id or not VERSION.fullmatch(version):
        raise ValueError(f"expected {module_id} and a semantic version, got {name} {version}")
    return {"id": name, "version": version, "size_bytes": len(data),
            "sha256": hashlib.sha256(data).hexdigest()}


def verify_release(info, filename, tag, index):
    name = info["id"]
    expected = name.replace("_", "-") + "-v" + info["version"]
    if tag != expected:
        raise ValueError(f"release tag {tag!r} differs from embedded tag {expected!r}")
    entries = [e for e in index["modules"] if e["id"] == name]
    if len(entries) != 1 or filename not in entries[0]["modules"]:
        raise ValueError(f"expected one index entry for {name} with asset {filename}")
    required = dict(info, release_tag=tag, releases=f"{RELEASES}/tag/{tag}",
                    download_url=f"{RELEASES}/download/{tag}/{filename}")
    errors = [f"{k}: expected {v!r}, got {entries[0].get(k)!r}"
              for k, v in required.items() if entries[0].get(k) != v]
    if errors:
        raise ValueError("modules index mismatch\n" + "\n".join(errors))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("module_id")
    parser.add_argument("artifact", type=Path)
    parser.add_argument("--index", type=Path, default=INDEX)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--release-tag")
    mode.add_argument("--inspect", action="store_true")
    args = parser.parse_args()
    try:
        info = inspect_module(args.artifact.read_bytes(), args.module_id)
        print(json.dumps(info))
        if not args.inspect:
            index = json.loads(args.index.read_text(encoding="utf-8-sig"))
            verify_release(info, args.artifact.name, args.release_tag, index)
            print(f"Verified {args.release_tag}")
    except (OSError, ValueError, TypeError, KeyError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
