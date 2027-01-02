#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
# SPDX-License-Identifier: MIT
# Pilot: https://github.com/Himpq/Pilot
"""Sony Debug Bridge (SDB) client for Pilot."""

import argparse
import hashlib
import json
import os
import shlex
import socket
import sys
import time

try:
    from tqdm import tqdm
except ImportError:
    tqdm = None


class SimpleProgress:
    def __init__(self, total: int, desc: str):
        self.total = max(total, 1)
        self.desc = desc
        self.done = 0
        self.start = time.monotonic()

    def update(self, n: int):
        self.done += n
        elapsed = max(time.monotonic() - self.start, 1e-6)
        speed = self.done / elapsed / 1024.0
        pct = min(100.0, self.done * 100.0 / self.total)
        sys.stderr.write(f"\r{self.desc}: {pct:5.1f}% ({self.done}/{self.total} B, {speed:.1f} KB/s)")
        sys.stderr.flush()

    def __enter__(self):
        return self

    def __exit__(self, *args):
        sys.stderr.write("\n")
        sys.stderr.flush()


def make_progress(total: int, desc: str):
    if tqdm is not None:
        return tqdm(total=total, desc=desc, unit="B", unit_scale=True, unit_divisor=1024)
    return SimpleProgress(total, desc)


def recv_line(sock: socket.socket) -> str:
    buf = bytearray()
    while True:
        ch = sock.recv(1)
        if not ch:
            raise ConnectionError("connection closed")
        if ch == b"\n":
            return buf.decode("utf-8", errors="replace").rstrip("\r")
        buf.extend(ch)


def recv_exact(sock: socket.socket, n: int, progress=None) -> bytes:
    out = bytearray()
    while len(out) < n:
        chunk = sock.recv(min(65536, n - len(out)))
        if not chunk:
            raise ConnectionError("unexpected EOF")
        out.extend(chunk)
        if progress is not None:
            progress.update(len(chunk))
    return bytes(out)


def connect(host: str, port: int, token: str = "") -> socket.socket:
    s = socket.create_connection((host, port), timeout=15)
    s.settimeout(2.0)
    try:
        peek = s.recv(5, socket.MSG_PEEK)
    except socket.timeout:
        peek = b""
    s.settimeout(15)
    if peek.startswith(b"AUTH "):
        banner = recv_line(s)
        nonce = banner[5:].strip()
        if not token:
            s.close()
            raise PermissionError("Camera requires SDB token (--token or SDB_TOKEN)")
        digest = hashlib.sha256(f"{token}:{nonce}".encode("utf-8")).hexdigest()
        s.sendall(f"AUTH {digest}\n".encode("utf-8"))
        resp = recv_line(s)
        if resp != "OK":
            s.close()
            raise PermissionError(f"SDB authentication failed: {resp}")
    return s


def cmd_discover(timeout: float = 1.2):
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    sock.settimeout(timeout)
    sock.sendto(b"SDB_DISCOVER\n", ("255.255.255.255", 5556))
    seen = set()
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            data, addr = sock.recvfrom(1024)
        except socket.timeout:
            break
        text = data.decode("utf-8", errors="replace").strip()
        key = (addr[0], text)
        if key in seen:
            continue
        seen.add(key)
        try:
            info = json.loads(text)
            print(f"{info.get('ip', addr[0])}:{info.get('port', 5555)}  "
                  f"model={info.get('model', '?')}  ssid={info.get('ssid', '?')}  "
                  f"auth={bool(info.get('auth'))}  shell={bool(info.get('shell'))}  "
                  f"exec={bool(info.get('exec'))}  reboot={bool(info.get('reboot'))}  "
                  f"scope={info.get('scope', '?')}")
        except json.JSONDecodeError:
            print(f"{addr[0]}: {text}")
    sock.close()


def print_reply(s):
    """Print a one-line reply (OK / ERR ...) and fail the exit code on ERR."""
    reply = recv_line(s)
    if reply.startswith("OK"):
        print(reply)
        return
    print(reply, file=sys.stderr)
    sys.exit(1)


def cmd_ping(args):
    with connect(args.host, args.port, args.token) as s:
        s.sendall(b"PING\n")
        print_reply(s)


def cmd_ls(args):
    with connect(args.host, args.port, args.token) as s:
        s.sendall(f"LS {args.remote}\n".encode("utf-8"))
        hdr = recv_line(s)
        if not hdr.startswith("OK "):
            print(hdr, file=sys.stderr)
            sys.exit(1)
        size = int(hdr[3:])
        data = recv_exact(s, size) if size > 0 else b""
        sys.stdout.buffer.write(data)


def cmd_shell(args):
    command = " ".join(args.cmd).strip()
    if not command:
        _interactive_shell(args)
        return
    with connect(args.host, args.port, args.token) as s:
        s.sendall(f"SHELL {command}\n".encode("utf-8"))
        hdr = recv_line(s)
        if not hdr.startswith("OK "):
            print(hdr, file=sys.stderr)
            sys.exit(1)
        size = int(hdr[3:])
        data = recv_exact(s, size) if size > 0 else b""
        sys.stdout.buffer.write(data)


_SDB_CWD_MARKER = "__SDB_CWD__="


def _run_shell_request(host: str, port: int, token: str, command: str) -> bytes:
    """Run one SHELL request on a fresh authenticated SDB connection."""
    with connect(host, port, token) as s:
        s.sendall(f"SHELL {command}\n".encode("utf-8"))
        hdr = recv_line(s)
        if not hdr.startswith("OK "):
            raise RuntimeError(hdr)
        size = int(hdr[3:])
        return recv_exact(s, size) if size > 0 else b""


def _wrap_interactive_shell_line(line: str, cwd: str) -> str:
    """Run one line in a shell, preserving/reporting cwd for the REPL prompt."""
    parts = []
    if cwd:
        parts.append(f"cd {shlex.quote(cwd)} 2>/dev/null")
    parts.append(line)
    parts.append("printf '\\n__SDB_CWD__=%s\\n' \"$PWD\"")
    return "{ " + "; ".join(parts) + "; }"


def _split_interactive_shell_output(data: bytes):
    """Split the cwd marker appended by _wrap_interactive_shell_line()."""
    marker = b"\n" + _SDB_CWD_MARKER.encode("ascii")
    pos = data.rfind(marker)
    if pos < 0:
        return data, None
    end = data.find(b"\n", pos + len(marker))
    if end < 0:
        end = len(data)
    cwd = data[pos + len(marker):end].decode("utf-8", errors="replace").strip()
    return data[:pos], cwd


def _interactive_shell(args):
    interactive = sys.stdin.isatty()
    if interactive:
        print(
            f"SDB interactive shell -> {args.host}:{args.port} "
            "(one SDB request per line; 'exit' or Ctrl-D quits)",
            file=sys.stderr,
        )
        print(
            "cwd is tracked client-side; environment variables do not persist.",
            file=sys.stderr,
        )
        try:
            import readline  # noqa: F401 - line editing/history where available
        except ImportError:
            pass

    cwd = ""
    while True:
        try:
            if interactive:
                prompt = f"sdb:{cwd}> " if cwd else "sdb> "
                line = input(prompt)
            else:
                raw = sys.stdin.readline()
                if raw == "":
                    break
                line = raw.rstrip("\r\n")
        except EOFError:
            if interactive:
                print()
            break
        except KeyboardInterrupt:
            if interactive:
                print()
            continue

        stripped = line.strip()
        if not stripped:
            continue
        if stripped in ("exit", "quit"):
            break

        remote = _wrap_interactive_shell_line(stripped, cwd)
        try:
            data = _run_shell_request(args.host, args.port, args.token, remote)
        except PermissionError as exc:
            print(f"sdb: {exc}", file=sys.stderr)
            break
        except KeyboardInterrupt:
            if interactive:
                print()
            continue
        except (OSError, RuntimeError, ValueError) as exc:
            print(f"sdb: {exc}", file=sys.stderr)
            continue

        body, new_cwd = _split_interactive_shell_output(data)
        if body:
            sys.stdout.buffer.write(body)
            if interactive and not body.endswith(b"\n"):
                sys.stdout.buffer.write(b"\n")
            sys.stdout.buffer.flush()
        if new_cwd is not None:
            cwd = new_cwd


def cmd_pull(args):
    with connect(args.host, args.port, args.token) as s:
        s.sendall(f"GET {args.remote}\n".encode("utf-8"))
        hdr = recv_line(s)
        if not hdr.startswith("OK "):
            print(hdr, file=sys.stderr)
            sys.exit(1)
        size = int(hdr[3:])
        if size > 0:
            with make_progress(size, f"pull {os.path.basename(args.remote)}") as bar:
                data = recv_exact(s, size, bar)
        else:
            data = b""
        with open(args.local, "wb") as f:
            f.write(data)
        print(f"Pulled {size} bytes -> {args.local}")


def cmd_push(args):
    if not os.path.isfile(args.local):
        print(f"Local file not found: {args.local}", file=sys.stderr)
        sys.exit(1)
    size = os.path.getsize(args.local)
    with connect(args.host, args.port, args.token) as s:
        s.sendall(f"PUT {args.remote} {size}\n".encode("utf-8"))
        with open(args.local, "rb") as f, make_progress(size, f"push {os.path.basename(args.local)}") as bar:
            while True:
                chunk = f.read(65536)
                if not chunk:
                    break
                s.sendall(chunk)
                bar.update(len(chunk))
        resp = recv_line(s)
        if resp != "OK":
            print(resp, file=sys.stderr)
            sys.exit(1)
        print(f"Pushed {size} bytes -> {args.remote}")


def cmd_cpmem_read(args):
    if not 1 <= args.length <= 512:
        print("length must be 1..512", file=sys.stderr)
        sys.exit(1)
    with connect(args.host, args.port, args.token) as s:
        s.sendall(f"CPMEM READ {args.address} {args.length}\n".encode("utf-8"))
        hdr = recv_line(s)
        if not hdr.startswith("OK "):
            print(hdr, file=sys.stderr)
            sys.exit(1)
        size = int(hdr[3:])
        data = recv_exact(s, size) if size > 0 else b""
    for off in range(0, len(data), 16):
        chunk = data[off : off + 16]
        hexed = " ".join(f"{b:02x}" for b in chunk)
        printable = "".join(chr(b) if 32 <= b < 127 else "." for b in chunk)
        print(f"+{off:03x}: {hexed:<47}  {printable}")


def cmd_cpmem_write(args):
    try:
        data = bytes.fromhex(args.hex.replace(",", " "))
    except ValueError:
        print("hex payload must be an even number of hex digits", file=sys.stderr)
        sys.exit(1)
    if not data:
        print("empty payload", file=sys.stderr)
        sys.exit(1)
    if len(data) > 512:
        print("payload must be at most 512 bytes", file=sys.stderr)
        sys.exit(1)
    with connect(args.host, args.port, args.token) as s:
        s.sendall(f"CPMEM WRITE {args.address} {len(data)}\n".encode("utf-8"))
        s.sendall(data)
        print_reply(s)


def cmd_cpmem_patch(args):
    try:
        expected = bytes.fromhex(args.expected.replace(",", " ").replace(" ", ""))
        replacement = bytes.fromhex(args.replacement.replace(",", " ").replace(" ", ""))
    except ValueError:
        print("hex payload must be an even number of hex digits", file=sys.stderr)
        sys.exit(1)
    if not expected or len(expected) != len(replacement):
        print("expected and replacement must be the same non-zero length", file=sys.stderr)
        sys.exit(1)
    if len(expected) > 512:
        print("patch payload must be at most 512 bytes", file=sys.stderr)
        sys.exit(1)
    with connect(args.host, args.port, args.token) as s:
        s.sendall(
            f"CPMEM PATCH {args.address} {len(expected)} "
            f"{expected.hex()} {replacement.hex()}\n".encode("utf-8")
        )
        print_reply(s)


def cmd_apmem_base(args):
    with connect(args.host, args.port, args.token) as s:
        s.sendall(b"APMEM BASE\n")
        print_reply(s)


def cmd_apmem_read(args):
    if not 1 <= args.length <= 512:
        print("length must be 1..512", file=sys.stderr)
        sys.exit(1)
    with connect(args.host, args.port, args.token) as s:
        s.sendall(f"APMEM READ {args.address} {args.length}\n".encode("utf-8"))
        hdr = recv_line(s)
        if not hdr.startswith("OK "):
            print(hdr, file=sys.stderr)
            sys.exit(1)
        size = int(hdr[3:])
        data = recv_exact(s, size) if size > 0 else b""
    for off in range(0, len(data), 16):
        chunk = data[off : off + 16]
        hexed = " ".join(f"{b:02x}" for b in chunk)
        printable = "".join(chr(b) if 32 <= b < 127 else "." for b in chunk)
        print(f"+{off:03x}: {hexed:<47}  {printable}")


def cmd_apmem_write(args):
    try:
        data = bytes.fromhex(args.hex.replace(",", " "))
    except ValueError:
        print("hex payload must be an even number of hex digits", file=sys.stderr)
        sys.exit(1)
    if not data:
        print("empty payload", file=sys.stderr)
        sys.exit(1)
    if len(data) > 512:
        print("payload must be at most 512 bytes", file=sys.stderr)
        sys.exit(1)
    with connect(args.host, args.port, args.token) as s:
        s.sendall(f"APMEM WRITE {args.address} {len(data)}\n".encode("utf-8"))
        s.sendall(data)
        print_reply(s)


def cmd_apmem_patch(args):
    try:
        expected = bytes.fromhex(args.expected.replace(",", " ").replace(" ", ""))
        replacement = bytes.fromhex(args.replacement.replace(",", " ").replace(" ", ""))
    except ValueError:
        print("hex payload must be an even number of hex digits", file=sys.stderr)
        sys.exit(1)
    if not expected or len(expected) != len(replacement):
        print("expected and replacement must be the same non-zero length", file=sys.stderr)
        sys.exit(1)
    if len(expected) > 512:
        print("patch payload must be at most 512 bytes", file=sys.stderr)
        sys.exit(1)
    with connect(args.host, args.port, args.token) as s:
        s.sendall(
            f"APMEM PATCH {args.address} {len(expected)} "
            f"{expected.hex()} {replacement.hex()}\n".encode("utf-8")
        )
        print_reply(s)


def _recv_ok_body(s):
    hdr = recv_line(s)
    if not hdr.startswith("OK "):
        print(hdr, file=sys.stderr)
        sys.exit(1)
    size = int(hdr[3:])
    data = recv_exact(s, size) if size > 0 else b""
    sys.stdout.buffer.write(data)
    sys.stdout.buffer.flush()


def _send_so_payload(s, local_path: str, header_line: str):
    with open(local_path, "rb") as f:
        payload = f.read()
    s.sendall(header_line.encode("utf-8"))
    try:
        offset = 0
        while offset < len(payload):
            sent = s.send(payload[offset : offset + 65536])
            if sent <= 0:
                break
            offset += sent
    except (BrokenPipeError, ConnectionResetError):
        # Server may have rejected header (e.g. exec disabled) and closed after ERR.
        pass
    _recv_ok_body(s)


def cmd_mod_list(args):
    with connect(args.host, args.port, args.token) as s:
        s.sendall(b"MOD LIST\n")
        _recv_ok_body(s)


def cmd_mod_load(args):
    if not os.path.isfile(args.local):
        print(f"Local file not found: {args.local}", file=sys.stderr)
        sys.exit(1)
    size = os.path.getsize(args.local)
    arg_str = " ".join(args.arg).strip()
    hdr = f"MOD LOAD {args.name} {size}" + (f" {arg_str}" if arg_str else "") + "\n"
    with connect(args.host, args.port, args.token) as s:
        _send_so_payload(s, args.local, hdr)


def cmd_mod_call(args):
    arg_str = " ".join(args.arg).strip()
    line = f"MOD CALL {args.name}" + (f" {arg_str}" if arg_str else "") + "\n"
    with connect(args.host, args.port, args.token) as s:
        s.settimeout(args.timeout)
        s.sendall(line.encode("utf-8"))
        _recv_ok_body(s)


def cmd_mod_unload(args):
    with connect(args.host, args.port, args.token) as s:
        s.sendall(f"MOD UNLOAD {args.name}\n".encode("utf-8"))
        _recv_ok_body(s)


def cmd_runso(args):
    if not os.path.isfile(args.local):
        print(f"Local file not found: {args.local}", file=sys.stderr)
        sys.exit(1)
    size = os.path.getsize(args.local)
    arg_str = " ".join(args.arg).strip()
    hdr = f"RUNSO {size}" + (f" {arg_str}" if arg_str else "") + "\n"
    with connect(args.host, args.port, args.token) as s:
        s.settimeout(args.timeout)
        _send_so_payload(s, args.local, hdr)


def cmd_reboot(args):
    with connect(args.host, args.port, args.token) as s:
        s.sendall(b"REBOOT\n")
        print_reply(s)


def main():
    if len(sys.argv) >= 2 and sys.argv[1] == "discover":
        cmd_discover()
        return

    p = argparse.ArgumentParser(description="Sony Debug Bridge (SDB) client")
    p.add_argument("host", help="Camera IP address (e.g. 192.168.1.108)")
    p.add_argument("-p", "--port", type=int, default=5555, help="SDB port (default 5555)")
    p.add_argument("-t", "--token", default=os.environ.get("SDB_TOKEN", ""), help="SDB auth token (or SDB_TOKEN env)")
    sub = p.add_subparsers(dest="action", required=True)

    sp_ping = sub.add_parser("ping")
    sp_ping.set_defaults(func=cmd_ping)

    sp_ls = sub.add_parser("ls")
    sp_ls.add_argument("remote", help="SD directory (e.g. sd:/pilot)")
    sp_ls.set_defaults(func=cmd_ls)

    sp_shell = sub.add_parser(
        "shell",
        help="run one remote shell command, or start an interactive REPL when no command is given",
    )
    sp_shell.add_argument("cmd", nargs=argparse.REMAINDER)
    sp_shell.set_defaults(func=cmd_shell)

    sp_pull = sub.add_parser("pull")
    sp_pull.add_argument("remote")
    sp_pull.add_argument("local")
    sp_pull.set_defaults(func=cmd_pull)

    sp_push = sub.add_parser("push")
    sp_push.add_argument("local")
    sp_push.add_argument("remote")
    sp_push.set_defaults(func=cmd_push)

    sp_cp = sub.add_parser("cpmem", help="CP (BIONZ XR) memory access")
    cp_sub = sp_cp.add_subparsers(dest="cp_action", required=True)

    cp_read = cp_sub.add_parser("read", help="dump CP memory (1..512 bytes)")
    cp_read.add_argument("address", help="hex CP address, e.g. 0x011C6964")
    cp_read.add_argument("length", type=int, help="byte count, 1..512")
    cp_read.set_defaults(func=cmd_cpmem_read)

    cp_write = cp_sub.add_parser("write", help="write CP memory (1..512 bytes)")
    cp_write.add_argument("address", help="hex CP address")
    cp_write.add_argument("hex", help="hex bytes, e.g. 'de ad be ef'")
    cp_write.set_defaults(func=cmd_cpmem_write)

    cp_patch = cp_sub.add_parser("patch", help="write only if the current bytes match")
    cp_patch.add_argument("address", help="hex CP address")
    cp_patch.add_argument("expected", help="hex bytes that must be there now")
    cp_patch.add_argument("replacement", help="hex bytes to write")
    cp_patch.set_defaults(func=cmd_cpmem_patch)

    sp_ap = sub.add_parser("apmem", help="AP (appFw.so) memory access")
    ap_sub = sp_ap.add_subparsers(dest="ap_action", required=True)

    ap_base = ap_sub.add_parser("base", help="print live appFw.so load base")
    ap_base.set_defaults(func=cmd_apmem_base)

    ap_read = ap_sub.add_parser("read", help="dump AP appFw.so memory (1..512 bytes)")
    ap_read.add_argument("address", help="hex AP virtual address")
    ap_read.add_argument("length", type=int, help="byte count, 1..512")
    ap_read.set_defaults(func=cmd_apmem_read)

    ap_write = ap_sub.add_parser("write", help="write AP appFw.so memory (1..512 bytes)")
    ap_write.add_argument("address", help="hex AP virtual address")
    ap_write.add_argument("hex", help="hex bytes, e.g. 'de ad be ef'")
    ap_write.set_defaults(func=cmd_apmem_write)

    ap_patch = ap_sub.add_parser("patch", help="write only if the current bytes match")
    ap_patch.add_argument("address", help="hex AP virtual address")
    ap_patch.add_argument("expected", help="hex bytes that must be there now")
    ap_patch.add_argument("replacement", help="hex bytes to write")
    ap_patch.set_defaults(func=cmd_apmem_patch)

    sp_mod = sub.add_parser("mod", help="AP debug module lifecycle")
    mod_sub = sp_mod.add_subparsers(dest="mod_action", required=True)

    mod_list = mod_sub.add_parser("list", help="list loaded debug modules")
    mod_list.set_defaults(func=cmd_mod_list)

    mod_load = mod_sub.add_parser("load", help="stage and load/hot-reload a debug .so")
    mod_load.add_argument("name", help="module slot name")
    mod_load.add_argument("local", help="local .so file path")
    mod_load.add_argument("arg", nargs=argparse.REMAINDER, help="optional init argument")
    mod_load.set_defaults(func=cmd_mod_load)

    mod_call = mod_sub.add_parser("call", help="call sdb_mod_call on a loaded module")
    mod_call.add_argument("--timeout", type=int, default=15, help="Module socket timeout in seconds (default 15)")
    mod_call.add_argument("name", help="module slot name")
    mod_call.add_argument("arg", nargs=argparse.REMAINDER, help="optional call argument")
    mod_call.set_defaults(func=cmd_mod_call)

    mod_unload = mod_sub.add_parser("unload", help="deinit and dlclose a module (or ALL)")
    mod_unload.add_argument("name", help="module slot name or ALL")
    mod_unload.set_defaults(func=cmd_mod_unload)

    sp_runso = sub.add_parser("runso", help="one-shot upload, execute sdb_probe_main, and dlclose")
    sp_runso.add_argument("--timeout", type=int, default=15, help="Probe socket timeout in seconds (default 15)")
    sp_runso.add_argument("local", help="local .so file path")
    sp_runso.add_argument("arg", nargs=argparse.REMAINDER, help="optional probe argument")
    sp_runso.set_defaults(func=cmd_runso)

    sp_reboot = sub.add_parser("reboot", help="unload debug modules, sync, and reboot camera")
    sp_reboot.set_defaults(func=cmd_reboot)

    args = p.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
