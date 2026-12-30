#!/usr/bin/env python3
"""Dual-platform release publisher for IslandShell (GitHub Releases + GitCode China Mirror).

Usage:
  python tools/publish_release.py --version 4.2.2 --notes-file notes.md [--gitcode] [--dry-run]

Credentials are read from `git credential fill` (never hardcoded or printed).
GitCode mirror expects a `gitcode` remote (e.g. https://gitcode.com/Petittux/IslandShell.git)
and publishes an orphan `releases` branch holding `latest.json` + `IslandShell-latest-win64.zip`
so `raw.gitcode.com/Petittux/IslandShell/raw/releases/latest.json` works anonymously in China.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import shutil
import subprocess
import tempfile
import urllib.error
import urllib.request
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REPO_GH = "Petittux1/IslandShell"
GITCODE_API_MANIFEST = "https://api.gitcode.com/api/v5/repos/Petittux/IslandShell/contents/latest.json?ref=releases"
GITCODE_BLOB_BASE = "https://raw.gitcode.com/Petittux/IslandShell/blobs"

BINARIES = [
    "MacIslandDock.exe",
    "MacIslandDock_uiaccess.exe",
    "MacIslandLauncher.exe",
    "MacAnimHook.dll",
    "MacFinder.exe",
    "MacActivityMonitor.exe",
    "MacTerminal.exe",
    "MacSnip.exe",
    "MacUpdater.exe",
    "IslandShell-Setup.exe",
]
ROOT_FILES = [
    "Install-IslandShell.cmd",
    "Restore-Windows.cmd",
    "CHANGELOG.md",
    "LICENSE",
    "README.md",
    "README.fr.md",
    "README.zh-CN.md",
]
SCRIPTS = [
    "install_uiaccess.ps1",
    "toggle_shell.ps1",
    "reload_shell.ps1",
    "toggle_default_finder.ps1",
    "debloat.ps1",
    "uninstall.ps1",
]


def sha256_upper(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest().upper()


def git_blob_sha1(path: Path) -> str:
    raw = path.read_bytes()
    return hashlib.sha1(f"blob {len(raw)}\0".encode("ascii") + raw).hexdigest()


def get_github_token() -> str:
    res = subprocess.run(
        ["git", "credential", "fill"],
        input="protocol=https\nhost=github.com\n\n",
        capture_output=True,
        text=True,
        check=True,
    )
    for line in res.stdout.splitlines():
        if line.startswith("password="):
            tok = line.split("=", 1)[1].strip()
            if tok:
                return tok
    raise RuntimeError("No GitHub token returned by git credential fill")


def bump_version_header(version: str) -> None:
    vh = ROOT / "src" / "version.h"
    text = vh.read_text(encoding="utf-8")
    new_text = re.sub(
        r'#define\s+ISLANDSHELL_VERSION\s+L"[^"]+"',
        f'#define ISLANDSHELL_VERSION L"{version}"',
        text,
    )
    if new_text == text:
        print(f"version.h already set to {version}")
        return
    vh.write_text(new_text, encoding="utf-8", newline="\n")
    print(f"Updated src/version.h -> {version}")


def build_zip_and_sha(version: str, out_dir: Path) -> tuple[Path, Path, str, int]:
    tag = f"v{version}"
    zip_name = f"IslandShell-{tag}-win64.zip"
    stage = out_dir / "stage"
    stage.mkdir(parents=True, exist_ok=True)
    zip_path = out_dir / zip_name
    sha_path = out_dir / "SHA256SUMS.txt"

    for fn in ROOT_FILES:
        shutil.copy2(ROOT / fn, stage / fn)
    for bn in BINARIES:
        src = ROOT / "build" / bn
        if not src.exists():
            raise FileNotFoundError(f"Missing binary: {src} (run .\\build.ps1 first)")
        shutil.copy2(src, stage / bn)
    s_dst = stage / "scripts"
    s_dst.mkdir()
    for sn in SCRIPTS:
        shutil.copy2(ROOT / "scripts" / sn, s_dst / sn)
    shutil.copytree(ROOT / "assets" / "icons" / "macos", stage / "icons" / "macos")

    with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        for item in sorted(stage.rglob("*")):
            if item.is_file():
                zf.write(item, item.relative_to(stage).as_posix())

    zip_sha = sha256_upper(zip_path)
    zip_size = zip_path.stat().st_size
    lines = [f"{zip_sha}  {zip_name}"]
    for bn in BINARIES:
        lines.append(f"{sha256_upper(ROOT / 'build' / bn)}  {bn}")
    sha_path.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    print(f"Packaged {zip_name} ({zip_size} bytes, SHA256={zip_sha[:16]}...)")
    return zip_path, sha_path, zip_sha, zip_size


def publish_github(version: str, title: str, notes: str, zip_path: Path, sha_path: Path) -> None:
    token = get_github_token()
    tag = f"v{version}"
    base_headers = {
        "Authorization": f"Bearer {token}",
        "Accept": "application/vnd.github+json",
        "User-Agent": "IslandShell-Release-Publisher",
        "X-GitHub-Api-Version": "2022-11-28",
    }
    rel = None
    try:
        greq = urllib.request.Request(
            f"https://api.github.com/repos/{REPO_GH}/releases/tags/{tag}",
            method="GET",
            headers=base_headers,
        )
        with urllib.request.urlopen(greq, timeout=30) as resp:
            rel = json.loads(resp.read().decode("utf-8"))
        # Delete matching existing assets so re-publishing updates cleanly.
        target_names = {zip_path.name, sha_path.name, "IslandShell-Setup.exe"}
        for asset in rel.get("assets", []):
            if asset.get("name") in target_names and asset.get("id"):
                dreq = urllib.request.Request(
                    f"https://api.github.com/repos/{REPO_GH}/releases/assets/{asset['id']}",
                    method="DELETE",
                    headers=base_headers,
                )
                with urllib.request.urlopen(dreq, timeout=30):
                    pass
    except urllib.error.HTTPError as e:
        if e.code != 404:
            raise
    if rel is None:
        req = urllib.request.Request(
            f"https://api.github.com/repos/{REPO_GH}/releases",
            data=json.dumps({
                "tag_name": tag,
                "name": title,
                "body": notes,
                "draft": False,
                "prerelease": False,
            }).encode("utf-8"),
            method="POST",
            headers={**base_headers, "Content-Type": "application/json"},
        )
        with urllib.request.urlopen(req, timeout=60) as resp:
            rel = json.loads(resp.read().decode("utf-8"))
    upload_base = rel["upload_url"].split("{", 1)[0]
    assets_to_upload = [
        (zip_path, "application/zip"),
        (sha_path, "text/plain; charset=utf-8"),
    ]
    setup_exe = ROOT / "build" / "IslandShell-Setup.exe"
    if setup_exe.exists():
        assets_to_upload.append((setup_exe, "application/octet-stream"))
    for fp, ctype in assets_to_upload:
        raw = fp.read_bytes()
        ureq = urllib.request.Request(
            f"{upload_base}?name={fp.name}",
            data=raw,
            method="POST",
            headers={
                **base_headers,
                "Content-Type": ctype,
                "Content-Length": str(len(raw)),
            },
        )
        with urllib.request.urlopen(ureq, timeout=180):
            pass
    print(f"Published GitHub release: {rel['html_url']}")


def publish_gitcode_branch(version: str, title: str, notes: str, zip_path: Path, zip_sha: str, zip_size: int) -> None:
    remote_check = subprocess.run(["git", "remote", "get-url", "gitcode"], cwd=ROOT, capture_output=True, text=True)
    if remote_check.returncode != 0:
        raise RuntimeError(
            "Missing 'gitcode' git remote. Run:\n"
            "  git remote add gitcode https://gitcode.com/Petittux/IslandShell.git"
        )
    remote_url = remote_check.stdout.strip()
    zip_blob_sha = git_blob_sha1(zip_path)
    mirror_dir = Path(tempfile.mkdtemp(prefix="islandshell_gitcode_rel_"))
    try:
        shutil.copy2(zip_path, mirror_dir / "IslandShell-latest-win64.zip")
        files_to_add = ["latest.json", "IslandShell-latest-win64.zip"]
        setup_exe = ROOT / "build" / "IslandShell-Setup.exe"
        if setup_exe.exists():
            shutil.copy2(setup_exe, mirror_dir / "IslandShell-Setup.exe")
            files_to_add.append("IslandShell-Setup.exe")
        manifest = {
            "tag": f"v{version}",
            "version": version,
            "name": title,
            "notes": notes,
            "zip_url": f"{GITCODE_BLOB_BASE}/{zip_blob_sha}/IslandShell-latest-win64.zip",
            "zip_size": zip_size,
            "sha256": zip_sha,
        }
        (mirror_dir / "latest.json").write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        git_name = subprocess.run(["git", "config", "user.name"], cwd=ROOT, capture_output=True, text=True).stdout.strip() or "IslandShell Release"
        git_email = subprocess.run(["git", "config", "user.email"], cwd=ROOT, capture_output=True, text=True).stdout.strip() or "noreply@github.com"
        subprocess.run(["git", "init", "-b", "releases"], cwd=mirror_dir, check=True)
        subprocess.run(["git", "add", *files_to_add], cwd=mirror_dir, check=True)
        subprocess.run(["git", "-c", f"user.name={git_name}", "-c", f"user.email={git_email}", "commit", "-m", f"release: v{version}"], cwd=mirror_dir, check=True)
        subprocess.run(["git", "push", "--force", remote_url, "releases:releases"], cwd=mirror_dir, check=True)
        print(f"Published GitCode mirror branch: {GITCODE_API_MANIFEST}")
    finally:
        shutil.rmtree(mirror_dir, ignore_errors=True)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--version", required=True, help="Release version without leading v (e.g. 4.2.2)")
    ap.add_argument("--title", default="")
    ap.add_argument("--notes-file", default="")
    ap.add_argument("--bump-header", action="store_true")
    ap.add_argument("--gitcode", action="store_true", help="Also push orphan releases branch to gitcode remote")
    ap.add_argument("--gitcode-only", action="store_true", help="Publish only to GitCode mirror branch (skip GitHub release)")
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()

    version = args.version.lstrip("vV")
    title = args.title or f"v{version}"
    notes = Path(args.notes_file).read_text(encoding="utf-8") if args.notes_file else f"# IslandShell v{version}\n"

    if args.bump_header:
        bump_version_header(version)

    tmp_dir = Path(tempfile.mkdtemp(prefix=f"islandshell_rel_{version}_"))
    try:
        zip_path, sha_path, zip_sha, zip_size = build_zip_and_sha(version, tmp_dir)
        if args.dry_run:
            print("Dry run complete.")
            return
        if not args.gitcode_only:
            publish_github(version, title, notes, zip_path, sha_path)
        if args.gitcode or args.gitcode_only:
            publish_gitcode_branch(version, title, notes, zip_path, zip_sha, zip_size)
    finally:
        shutil.rmtree(tmp_dir, ignore_errors=True)


if __name__ == "__main__":
    main()
