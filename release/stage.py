#!/usr/bin/env python3
"""Assemble the offline web bundle that the Dr Love launcher serves.

    python3 release/stage.py --version v1.0.0 [--firmware WLED/build_output] [--out release/launcher/web]
    python3 release/stage.py --no-firmware --out /web     # simulator only (Dr Love host, Docker)

Result:
    index.html               start page (simulator / firmware flashen)
    viewer/, scenes/         the simulator, with three.js vendored instead of the CDN
    flash/                   ESP Web Tools installer + factory images and OTA updates
    vendor/                  three.js and esp-web-tools (fetched with `npm pack`, needs node/npm)
"""
import argparse
import datetime
import html
import json
import shutil
import subprocess
import tarfile
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
THREE = "three@0.170.0"
ESP_WEB_TOOLS = "esp-web-tools@10.5.2"
THREE_CDN = "https://cdn.jsdelivr.net/npm/three@0.170.0/"
SCENE_FILES = ("scene.json", "ledmap.json", "segments.json", "wiring.json")

# env -> (title, WLED_RELEASE_NAME, explanation); order = order on the flash page
FIRMWARES = {
    "drlove_aed": ("AED-bouw", "DrLove_AED",
                   "De echte AED: matrix + 3 strips op eigen datapinnen, ladderknoppen, flitssync, "
                   "knoppen 0–4 en het strobe-relais op GPIO40. Access point <code>DrLove-AED</code>."),
}


def npm_pack(spec, dest):
    out = subprocess.run(["npm", "pack", spec, "--silent"], cwd=dest, check=True,
                         capture_output=True, text=True).stdout.split()[-1]
    return tarfile.open(Path(dest) / out)


def extract(tar, prefix, target):
    """Copy package/<prefix>* to target (a file if prefix is a file, else a directory)."""
    n = 0
    for m in tar.getmembers():
        name = m.name.removeprefix("package/")
        if not m.isfile() or not name.startswith(prefix):
            continue
        rest = name[len(prefix):].lstrip("/")
        dst = target / rest if rest else target
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_bytes(tar.extractfile(m).read())
        n += 1
    if not n:
        raise SystemExit(f"niets gevonden onder {prefix}")


def stage_vendor(out):
    with tempfile.TemporaryDirectory() as tmp:
        three = npm_pack(THREE, tmp)
        extract(three, "build/three.module.js", out / "vendor/three/build/three.module.js")
        for sub in ("controls", "postprocessing", "shaders"):
            extract(three, f"examples/jsm/{sub}/", out / f"vendor/three/examples/jsm/{sub}")
        extract(npm_pack(ESP_WEB_TOOLS, tmp), "dist/web/", out / "vendor/esp-web-tools")


def stage_sim(out):
    shutil.copytree(ROOT / "sim/viewer", out / "viewer")
    index = out / "viewer/index.html"
    text = index.read_text(encoding="utf-8")
    if THREE_CDN not in text:
        raise SystemExit("three.js CDN-URL niet gevonden in sim/viewer/index.html")
    index.write_text(text.replace(THREE_CDN, "../vendor/three/"), encoding="utf-8")
    for scene in sorted((ROOT / "sim/scenes").iterdir()):
        if not (scene / "scene.json").exists():
            continue
        (out / "scenes" / scene.name).mkdir(parents=True)
        for f in SCENE_FILES:
            if (scene / f).exists():
                shutil.copy2(scene / f, out / "scenes" / scene.name / f)


def stage_firmware(out, fw_dir, version):
    flash = out / "flash"
    flash.mkdir(parents=True)
    cards = []
    for env, (title, release_name, about) in FIRMWARES.items():
        factory = fw_dir / "factory" / f"{env}.factory.bin"
        if not factory.exists():
            raise SystemExit(f"ontbreekt: {factory} (eerst `pio run -e {env}` in WLED/)")
        shutil.copy2(factory, flash / factory.name)
        manifest = {
            "name": f"Dr Love – {title}", "version": version, "new_install_prompt_erase": True,
            "builds": [{"chipFamily": "ESP32-S3", "parts": [{"path": factory.name, "offset": 0}]}],
        }
        (flash / f"{env}.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
        # app-only image for WLED's own update page (keeps settings and presets)
        ota = sorted((fw_dir / "release").glob(f"WLED_*_{release_name}.bin"))
        ota_link = ""
        if ota:
            shutil.copy2(ota[-1], flash / ota[-1].name)
            ota_link = (f'<p class="small">Alleen bijwerken en instellingen houden? Upload '
                        f'<a href="{ota[-1].name}" download>{ota[-1].name}</a> in WLED via '
                        f'<i>Config → Security &amp; Updates → Manual OTA update</i>.</p>')
        cards.append(f"""
    <section>
      <h2>{html.escape(title)}</h2>
      <p>{about}</p>
      <esp-web-install-button manifest="{env}.json">
        <button slot="activate">Flash {html.escape(title)}</button>
        <span slot="unsupported">Deze browser kan niet flashen: open deze pagina in Chrome of Edge.</span>
        <span slot="not-allowed">Flashen werkt alleen via http://localhost of https.</span>
      </esp-web-install-button>
      {ota_link}
    </section>""")
    page = (ROOT / "release/flash.html").read_text(encoding="utf-8")
    page = page.replace("{{VERSION}}", html.escape(version)).replace("{{FIRMWARES}}", "".join(cards))
    (flash / "index.html").write_text(page, encoding="utf-8")
    shutil.copy2(ROOT / "release/xiao-boot.svg", flash / "xiao-boot.svg")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--version", default="dev")
    ap.add_argument("--firmware", type=Path, default=ROOT / "WLED/build_output")
    ap.add_argument("--out", type=Path, default=ROOT / "release/launcher/web")
    ap.add_argument("--no-firmware", action="store_true", help="alleen simulator (voor de Dr Love host)")
    a = ap.parse_args()
    if a.out.exists():
        shutil.rmtree(a.out)
    a.out.mkdir(parents=True)
    stage_vendor(a.out)
    stage_sim(a.out)
    if not a.no_firmware:
        stage_firmware(a.out, a.firmware, a.version)
    start = (ROOT / "release/index.html").read_text(encoding="utf-8")
    (a.out / "index.html").write_text(start.replace("{{VERSION}}", html.escape(a.version)), encoding="utf-8")
    (a.out / "version.txt").write_text(a.version + "\n")
    built = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    (a.out / "version.json").write_text(json.dumps({"version": a.version, "built": built}) + "\n")
    size = sum(f.stat().st_size for f in a.out.rglob("*") if f.is_file())
    print(f"web bundle in {a.out} ({size / 1e6:.1f} MB)")


if __name__ == "__main__":
    main()
