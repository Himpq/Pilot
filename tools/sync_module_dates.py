"""Sync official module timestamps from GitHub release assets."""
import json
import subprocess
from pathlib import Path

INDEX = Path(__file__).resolve().parents[1] / "modules/modules.json"


def sync_dates(modules, assets):
    by_url = {asset["browser_download_url"]: asset for asset in assets}
    for module in modules:
        url = module.get("download_url")
        if not url:
            continue
        asset = by_url.get(url)
        if not asset or asset["digest"] != "sha256:" + module["sha256"]:
            raise ValueError(f"{module['id']}: missing asset or inconsistent SHA-256 at {url}")
        module["updated_at"] = asset["updated_at"]


if __name__ == "__main__":
    raw = subprocess.check_output([
        "gh", "api", "--paginate", "repos/Himpq/Pilot/releases?per_page=100",
        "--jq", ".[] | select(.draft == false) | .assets[] | {browser_download_url,digest,updated_at}",
    ])
    index = json.loads(INDEX.read_bytes())
    sync_dates(index["modules"], [json.loads(line) for line in raw.splitlines()])
    INDEX.write_text(json.dumps(index, ensure_ascii=False, indent=2) + "\n",
                     encoding="utf-8", newline="\n")
