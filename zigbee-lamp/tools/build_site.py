"""Build the lamp guide, USB tools and ZHA provider as one static site."""

import argparse
import hashlib
from pathlib import Path
import subprocess
import tempfile
from urllib.parse import urlsplit

import yaml
from sphinx.application import Sphinx

from release import NOTICES, ROOT, export

DOCS = ROOT / "docs"
INSTALLER = ROOT / "installer"
SITE = ROOT / "build/site"


def provider_url():
    example = ROOT / "zigbee-lamp/home-assistant/github.yaml"
    zha = yaml.safe_load(example.read_text(encoding="utf-8"))["zha"]
    provider, = zha["zigpy_config"]["ota"]["extra_providers"]
    url = urlsplit(provider["url"])
    if (provider["type"] != "zigpy_remote" or url.scheme != "https" or not url.netloc
            or not url.path.endswith("/ota/index.json") or url.query or url.fragment):
        raise ValueError(f"Expected a hosted ZHA provider in {example}")
    return url.geturl()


def bundle_usb_tools(site):
    static = site / "_static"
    static.mkdir(parents=True, exist_ok=True)
    scripts = ("install", "console", "calibrate", "load", "rs485")
    subprocess.run(["node_modules/.bin/esbuild", *(f"{name}.js" for name in scripts),
                    "--bundle", "--minify", "--target=chrome100", f"--outdir={static}"],
                   cwd=INSTALLER, check=True)
    notices = [(ROOT / path).read_text(encoding="utf-8") for path in NOTICES]
    for path in ("esptool-js/LICENSE", "pako/LICENSE", "atob-lite/LICENSE.md"):
        notice = INSTALLER / "node_modules" / path
        notices.append(f"{notice.parent.name}\n{notice.read_text(encoding='utf-8')}")
    (static / "licenses.txt").write_text("\n\n".join(notices), encoding="utf-8")
    return {name: hashlib.sha256((static / f"{name}.js").read_bytes()).hexdigest()[:12]
            for name in scripts}


def render(site, publish):
    current, test_usb = export(site, provider_url(), preview=not publish)
    context = {
        **current,
        "preview": not publish,
        "test_usb": test_usb,
        "script_hashes": bundle_usb_tools(site),
        "style_hashes": {path.stem: hashlib.sha256(path.read_bytes()).hexdigest()[:12]
                         for path in (DOCS / "_static").glob("*.css")},
    }
    extra_pages = {}
    if test_usb:
        extra_pages["ota-test"] = "ota-test.html"
        local = ROOT / "zigbee-lamp/home-assistant/configuration.yaml"
        context["local_yaml"] = "\n".join(line for line in local.read_text(encoding="utf-8").splitlines()
                                          if not line.startswith("#"))
    else:
        # Sphinx retains removed pages when reusing an existing output directory.
        (site / "ota-test.html").unlink(missing_ok=True)
    app = Sphinx(srcdir=DOCS, confdir=DOCS, outdir=site, doctreedir=SITE.parent / "doctrees",
                 buildername="html", freshenv=True, warningiserror=True,
                 confoverrides={"html_context": context, "html_additional_pages": extra_pages},
                 tags=[] if publish else ["preview"])
    app.build(force_all=True)
    if app.statuscode:
        raise SystemExit(app.statuscode)
    (site / ".nojekyll").touch()
    kit = site / f"tprgbw-{current['firmware']}.zip"
    image = site / "ota" / kit.with_suffix(".ota").name
    checksums = "".join(f"{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.relative_to(site).as_posix()}\n"
                        for p in (kit, image))
    (site / "SHA256SUMS").write_text(checksums, encoding="ascii")


def build(publish):
    if not publish:
        render(SITE, False)
        return
    # Never carry a test installer, nested preview or stale download into Pages.
    # Preserve the last site if the new build fails or it contains local files.
    SITE.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=SITE.parent) as tmp:
        fresh = Path(tmp) / "site"
        render(fresh, True)
        if SITE.exists():
            saved = Path(tempfile.mkdtemp(prefix="previous-", dir=SITE.parent)) / "site"
            SITE.rename(saved)
            print(f"Previous site saved in {saved}")
        fresh.rename(SITE)
    print(f"Public site ready in {SITE}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--public", action="store_true", help="Render without local preview notices")
    build(parser.parse_args().public)
