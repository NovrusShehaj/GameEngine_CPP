#!/usr/bin/env python3
"""Downloads Khronos Sponza glTF 2.0 sample asset into assets/sponza/ for M3-10 verification."""

import concurrent.futures
import json
import os
import sys
import urllib.request

REPO_REF = "8f492390ddc7a2ae221a1369ef560589cf8c70fb"
API_URL = f"https://api.github.com/repos/KhronosGroup/glTF-Sample-Assets/contents/Models/Sponza/glTF?ref={REPO_REF}"
RAW_BASE = f"https://raw.githubusercontent.com/KhronosGroup/glTF-Sample-Assets/{REPO_REF}/Models/Sponza/glTF"


def fetch_one(item, out_dir):
    name = item["name"]
    expected_size = item.get("size", 0)
    dest = os.path.join(out_dir, name)
    if os.path.exists(dest) and os.path.getsize(dest) == expected_size:
        return name, 0
    url = f"{RAW_BASE}/{name}"
    req = urllib.request.Request(url, headers={"User-Agent": "GameEngine_CPP-M3"})
    with urllib.request.urlopen(req, timeout=30) as resp:
        data = resp.read()
    tmp = dest + ".part"
    with open(tmp, "wb") as f:
        f.write(data)
    os.replace(tmp, dest)
    return name, len(data)


def main():
    out_dir = sys.argv[1] if len(sys.argv) > 1 else "assets/sponza"
    os.makedirs(out_dir, exist_ok=True)

    sponza_gltf = os.path.join(out_dir, "Sponza.gltf")
    req = urllib.request.Request(API_URL, headers={"User-Agent": "GameEngine_CPP-M3"})
    with urllib.request.urlopen(req, timeout=20) as resp:
        items = json.loads(resp.read().decode())

    files = [x for x in items if x.get("type") == "file"]
    downloaded_bytes = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=12) as pool:
        futures = [pool.submit(fetch_one, item, out_dir) for item in files]
        for fut in concurrent.futures.as_completed(futures):
            _, nbytes = fut.result()
            downloaded_bytes += nbytes

    if not os.path.exists(sponza_gltf):
        raise RuntimeError("Sponza.gltf missing after download")
    print(f"Khronos Sponza ready in {out_dir} ({len(files)} files, {downloaded_bytes} new bytes fetched)")


if __name__ == "__main__":
    main()
