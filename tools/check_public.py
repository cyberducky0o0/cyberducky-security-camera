#!/usr/bin/env python3
"""Check the exact publication snapshot, then optionally export source only.

Reports contain file names and rule names, never matched credential values.
Requires Python 3.9+, Git (for --staged), and Gitleaks 8.30.1 or compatible.
"""

import argparse
import json
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path, PurePosixPath

ROOT = Path(__file__).resolve().parents[1]
MANIFEST = "tools/public_files.txt"
SECRET_NAMES = r"ESP32CAM_(?:WIFI_SSID|WIFI_PASSWORD|DISCORD_WEBHOOK_URL|STREAM_KEY)"
PRIVATE_DIRS = {
    ".git", ".vscode", ".idea", ".agents", ".codex", ".aws", ".private",
    "managed_components", "dist", "__pycache__", ".venv", "__MACOSX",
}
PRIVATE_SUFFIXES = {
    ".bak", ".bin", ".elf", ".map", ".o", ".a", ".log", ".zip",
    ".gz", ".tar", ".pcap", ".pcapng", ".pem", ".key", ".pyc", ".core",
}
PATTERNS = {
    "populated device credential": re.compile(
        rb'(?:CONFIG_)?' + SECRET_NAMES.encode() + rb'"?\s*[=:]\s*"[^"\r\n]+"'
    ),
    "personal home directory": re.compile(rb'/(?:Users|home)/[A-Za-z0-9_.-]+/'),
    "Discord webhook credential": re.compile(
        rb'https://(?:canary\.|ptb\.)?discord(?:app)?\.com/api(?:/v\d+)?/webhooks/\d+/[A-Za-z0-9_-]+'
    ),
    "local network address": re.compile(
        rb'\b(?:192\.168\.\d{1,3}\.\d{1,3}|10\.\d{1,3}\.\d{1,3}\.\d{1,3}|172\.(?:1[6-9]|2\d|3[01])\.\d{1,3}\.\d{1,3})\b'
    ),
    "device MAC address": re.compile(rb'\b(?:[0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}\b'),
}


def forbidden_path(name):
    p = PurePosixPath(name)
    return (
        p.is_absolute() or ".." in p.parts or "\\" in name
        or any(part in PRIVATE_DIRS or part.startswith("build") for part in p.parts)
        or name.startswith(".github/skills/")
        or p.name.startswith((".env", "._")) or p.name == ".DS_Store"
        or (p.name.startswith("sdkconfig") and not p.name.startswith("sdkconfig.defaults"))
        or p.name in {"wifi_credentials.h", "discord_credentials.h"}
        or p.suffix.lower() in PRIVATE_SUFFIXES
    )


def manifest_names(data):
    names = {line.strip() for line in data.decode("utf-8").splitlines()
             if line.strip() and not line.startswith("#")}
    if not names or any(forbidden_path(name) for name in names):
        raise ValueError("Publication manifest contains an unsafe path or is empty")
    return names


def collect_worktree(root):
    names = manifest_names((root / MANIFEST).read_bytes())
    files = {}
    for name in sorted(names):
        p = root / name
        if p.is_symlink() or any(parent.is_symlink() for parent in p.parents if parent != root):
            raise ValueError(f"Symlink not allowed: {name}")
        files[name] = p.read_bytes()
    return files


def git(root, *args):
    return subprocess.check_output(["git", "-C", str(root), *args], stderr=subprocess.PIPE)


def collect_index(root):
    # Read ALL index blobs, including unchanged tracked files and force-added ignored files.
    # Never scan the working copy in place of the staged bytes.
    files = {}
    for entry in git(root, "ls-files", "--stage", "-z").split(b"\0"):
        if not entry:
            continue
        meta, raw_name = entry.split(b"\t", 1)
        mode, oid, stage = meta.split()
        name = raw_name.decode("utf-8")
        if stage != b"0" or mode not in (b"100644", b"100755"):
            raise ValueError(f"Unmerged file, symlink or submodule not allowed: {name}")
        files[name] = git(root, "cat-file", "blob", oid.decode("ascii"))
    return files


def local_secrets(root):
    """Supplement generic rules with this device's actual values, kept in memory only."""
    values = set()
    for path in (root / "sdkconfig", root / "sdkconfig.old"):
        if not path.is_file():
            continue
        text = path.read_text(errors="replace")
        for match in re.finditer(r'^CONFIG_' + SECRET_NAMES + r'=(".*")$', text, re.M):
            value = json.loads(match[1])
            if value:
                values.add(value.encode())
                # Detect a webhook token copied without its URL too.
                if value.startswith("https://"):
                    values.add(value.rsplit("/", 1)[-1].encode())
    return values


def check_content(name, data, known_secrets):
    findings = []
    for label, pattern in PATTERNS.items():
        if pattern.search(data):
            findings.append(label)
    if any(value in data for value in known_secrets):
        findings.append("matches a local private configuration value")
    if PurePosixPath(name).name.startswith("Kconfig"):
        for block in re.split(rb'\n\s*config\s+', data):
            if re.match(SECRET_NAMES.encode() + rb'\s', block):
                if re.search(rb'\bdefault\s+"[^"\r\n]+"', block):
                    findings.append("nonempty Kconfig secret default")
    if name.endswith(".png"):
        if not data.startswith(b"\x89PNG\r\n\x1a\n"):
            findings.append("invalid PNG")
        else:
            pos = 8
            while pos + 12 <= len(data):
                size = struct.unpack(">I", data[pos:pos + 4])[0]
                kind = data[pos + 4:pos + 8]
                if kind in (b"eXIf", b"tEXt", b"zTXt", b"iTXt", b"tIME"):
                    findings.append("PNG metadata requires removal or review")
                pos += 12 + size
            if pos != len(data):
                findings.append("malformed PNG chunks")
    return findings


def check_snapshot(files, known_secrets=()):
    allowed = manifest_names(files[MANIFEST])
    findings = []
    for name in sorted(allowed - files.keys()):
        findings.append((name, "missing publication file"))
    for name, data in sorted(files.items()):
        if forbidden_path(name) or name not in allowed:
            findings.append((name, "not approved for publication"))
        for label in check_content(name, data, known_secrets):
            findings.append((name, label))
    return findings


def run_gitleaks(files):
    if not shutil.which("gitleaks"):
        raise ValueError("Gitleaks is required. Install it before committing or exporting (see docs/PUBLISHING.md).")
    with tempfile.TemporaryDirectory(prefix="public-source-") as temp:
        root = Path(temp)
        for name, data in files.items():
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
        result = subprocess.run(
            ["gitleaks", "dir", "--redact", "--no-banner", "--no-color",
             "--ignore-gitleaks-allow", "--gitleaks-ignore-path", str(root / "no-ignores"),
             str(root)], capture_output=True,
        )
        if result.returncode:
            # Suppress even redacted excerpts: they can contain private neighbouring text.
            raise ValueError("Gitleaks rejected the publication snapshot. Run it locally with --redact to investigate.")


def export_zip(root, files):
    output = root / "dist" / "cyberducky-vision-public.zip"
    output.parent.mkdir(exist_ok=True)
    temp = output.with_suffix(".tmp")
    with zipfile.ZipFile(temp, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for name, data in sorted(files.items()):
            info = zipfile.ZipInfo("cyberducky-vision/" + name, (2026, 1, 1, 0, 0, 0))
            info.create_system = 3
            mode = 0o755 if name.startswith(".githooks/") else 0o644
            info.external_attr = (0o100000 | mode) << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            archive.writestr(info, data)
    temp.replace(output)
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--staged", action="store_true", help="scan the entire Git index")
    parser.add_argument("--export", action="store_true", help="write an audited source ZIP to dist/")
    args = parser.parse_args()
    try:
        files = collect_index(ROOT) if args.staged else collect_worktree(ROOT)
        findings = check_snapshot(files, local_secrets(ROOT))
        if findings:
            for name, label in findings:
                print(f"BLOCKED {name}: {label}", file=sys.stderr)
            return 1
        run_gitleaks(files)
        print(f"PASS: {len(files)} publication files; privacy checks and Gitleaks passed.")
        if args.export:
            print(export_zip(ROOT, files).relative_to(ROOT))
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as exc:
        # Do not print arbitrary tool output or file contents.
        if isinstance(exc, ValueError):
            print(str(exc), file=sys.stderr)
        else:
            print("Publication check could not complete. Check the manifest, files and Git index.", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
