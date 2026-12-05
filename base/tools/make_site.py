#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (C) 2026 Charles Vestal (from fm1-ctl and fm1-fomni)
# Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments (product_of, strip_module: Felucca's)
"""Make a firmware's site (GitHub Pages) from its app directory and a release package:

  index.html                  the front page (APP_DIR/site/landing.md, with {{VERSION}} and {{PKG}} filled in; its
                              images from APP_DIR/site/img)
  install/index.html          the web installer (web/installer.html, with fm1pkg.js, fm1ota.js and the package's
                              metadata inlined; Chrome or Edge, Web MIDI)
  manual/index.html, img/     the manual (APP_DIR/docs/MANUAL.md, its images from APP_DIR/docs/img), if there is one
  emu/                        the firmware in the browser (APP_DIR/build/emu: tools/build.py APP_DIR --web)
  words/                      the screen reader's words files (APP_DIR/web/words), every one ever made
  mirror/index.html           the screen mirror (web/mirror/index.html), with mirror = true
  backup/index.html           backup and restore in the browser (web/backup/index.html), with backup = true: its
                              magic and version from APP_DIR/app.h (APP_BACKUP_MAGIC, APP_BACKUP_VERSION)
  firmware/NAME-VERSION.fwsc  the package the installer writes; also the download
  firmware/m-bootloader-X.Y.fwsc  m-bootloader (MIT), which the installer offers after the firmware

  tools/make_site.py APP_DIR APP_DIR/build/NAME-VERSION.fwsc VERSION OUT_DIR [--dev-identity]

The package must be a release build (tools/build.py APP_DIR --release VERSION): its identity, fm1.toml's id_prefix and
six digits, is what the installer checks the download against and what the FM-1 reports after the install.
--dev-identity publishes a package carrying the DEV identity instead (id_prefix + "00", a build without --release),
for a firmware whose units in the field report that string: the page checks the download against the identity it
reads out of the package, so either one is self-consistent. From
fm1.toml: name, site_name (the public name, over name: the page's title and the downloaded file; Gongbox's), tagline,
repo (the source's URL), licence, credits (a sentence for the installer's footer); with
backup = true, backup_ext (the files' extension, default "bak") and backup_holds (what a backup holds, a phrase for
the page: "the songs and the settings"). tool_pages(APP_DIR) gives those two pages filled in, for a firmware's own
site tool.

site_langs (a list: the languages the installer is built in, e.g. ["en"]) leaves the other language tables and the
language button out of the page, for a firmware published in one language. mboot = false leaves m-bootloader out
altogether: not copied, not in the page's META, so the page never offers it. site_title gives every page of the
site one <title> and one description instead of each naming itself; manual_title and install_title give those two
pages a <title> of their own over it, with site_title left as the description. fonts is what the image's glyphs were drawn
from, for the installer's footer (default: fm1-base's own Barlow Semi Condensed); font_licence is that font's
licence text, a path relative to the app directory, copied in beside the firmware."""
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

SRC = Path(__file__).resolve().parents[1]
MBOOT_VERSION = "1.2"                             # web/m-bootloader/fm1-uboot-X.Y.fwsc: a new release is a new file and this
sys.path.insert(0, str(SRC / "tools"))
from build import read_conf  # noqa: E402

BLOCKS, BLK, KEEP = 20, 0x30, 0x2F


def strip_module(src):
    """an ES module's text as plain script: no export, no import (to inline it in a page)"""
    src = re.sub(r"^export\s+", "", src, flags=re.M)
    return re.sub(r"^import .*?;\n", "", src, flags=re.M)


def skip_string(src, i):
    """src[i] opens a string literal -> the index just past its close"""
    q = src[i]
    i += 1
    while i < len(src):
        if src[i] == "\\":
            i += 2
            continue
        if src[i] == q:
            return i + 1
        i += 1
    raise SystemExit("web/installer.html: a string in TEXT does not close")


def skip_blank(src, i):
    """past one comment at src[i], or one character -> (text passed over, the new index)"""
    if src[i] in "\"'`":
        j = skip_string(src, i)
    elif src[i:i + 2] == "/*":
        j = src.find("*/", i + 2)
        j = len(src) if j < 0 else j + 2
    elif src[i:i + 2] == "//":
        j = src.find("\n", i)
        j = len(src) if j < 0 else j + 1
    else:
        j = i + 1
    return src[i:j], j


def match_brace(src, i):
    """src[i] == "{" -> the index just past its matching "}" (strings and comments skipped)"""
    depth = 0
    while i < len(src):
        if src[i] == "{":
            depth += 1
            i += 1
        elif src[i] == "}":
            depth -= 1
            i += 1
            if depth == 0:
                return i
        else:
            _, i = skip_blank(src, i)
    raise SystemExit("web/installer.html: TEXT's braces do not close")


def one_language(html, keep):
    """installer.html with only the wanted languages in TEXT, and no language button.

    Hiding the button would leave the other language's whole table in the published page, which is not what
    "one language" means to the person reading the source. The tables are parsed, not matched with a pattern:
    their strings hold braces ({{NAME}}, {n}) that a pattern would trip over."""
    anchor = "const TEXT = {"
    if html.count(anchor) != 1:
        raise SystemExit(f"web/installer.html must contain {anchor!r} once")
    start = html.index(anchor) + len(anchor) - 1               # at the "{"
    end = match_brace(html, start)
    body, out, seen, i = html[start + 1:end - 1], [], [], 0
    while i < len(body):
        m = re.compile(r"[ \t\r\n]*([A-Za-z_$][\w$]*)[ \t\r\n]*:[ \t\r\n]*\{").match(body, i)
        if not m:
            text, i = skip_blank(body, i)
            out.append(text)
            continue
        j = match_brace(body, m.end() - 1)
        while j < len(body) and body[j] in " \t\r\n":
            j += 1
        if j < len(body) and body[j] == ",":
            j += 1
        seen.append(m.group(1))
        if m.group(1) in keep:
            out.append(body[i:j])
        i = j
    missing = sorted(set(keep) - set(seen))
    if missing:
        raise SystemExit(f"site_langs: no {', '.join(missing)} in web/installer.html's TEXT (it has {', '.join(seen)})")
    html = html[:start + 1] + "".join(out) + html[end - 1:]
    html = re.sub(r"[ \t]*<button[^>]*id=\"lang\"[^>]*>.*?</button>\n", "", html, count=1, flags=re.S)
    if 'id="lang"' in html:
        raise SystemExit("web/installer.html: the language button is not where one_language looked for it")
    return html


def product_of(raw):
    """the package identity: one marker byte after each of the first 20 blocks (fm1pkg.js productOf)"""
    return "".join(chr((m - i - 1) & 0xFF) for i in range(BLOCKS) if (m := raw[i * BLK + KEEP]) != 0x7D)


def fill(html, values, what):
    """a page's {{KEY}}s filled in; every one must be"""
    for key, val in values.items():
        html = html.replace("{{" + key + "}}", val)
    left = sorted(set(re.findall(r"\{\{[A-Z_]+\}\}", html)))
    if left:
        raise SystemExit(f"{what}: {' '.join(left)} not filled in")
    return html


def backup_values(app, conf):
    """the backup page's values: the app's magic and version (app.h), the name, the identity, the files"""
    src = (Path(app) / "app.h").read_text(encoding="utf-8")
    m = re.search(r"#define\s+APP_BACKUP_MAGIC\s+0x([0-9A-Fa-f]{8})u?", src)
    v = re.search(r"#define\s+APP_BACKUP_VERSION\s+(\d+)u?", src)
    if not m or not v:
        raise SystemExit(f"{app}/app.h: backup = true needs APP_BACKUP_MAGIC 0x........u and APP_BACKUP_VERSION N")
    magic = int(m.group(1), 16).to_bytes(4, "little").decode("ascii")
    name = conf.get("name", Path(app).name)
    return {"NAME": name, "ID": conf.get("id_prefix", ""), "MAGIC": magic, "BACKUP_VERSION": v.group(1),
            "EXT": conf.get("backup_ext", "bak"), "HOLDS": conf.get("backup_holds", f"everything {name} saves"),
            "EXTRA": "", "EXTRAS_JS": "const EXTRAS = [];",
            "TERMINAL": "You can also back up from a terminal. Run <code>python3 tools/fm1_backup.py</code> in fm1-base's "
                        "repository. It does the same, and makes the same files."}


def tool_pages(app, conf=None, values=None):
    """{"mirror/index.html": html, "backup/index.html": html}, as fm1.toml asks (mirror, backup), filled in; values:
    the firmware's own, over the defaults (EXTRA: its notes; EXTRAS_JS: its own sections, web/backup/index.html)"""
    app = Path(app).resolve()
    conf = conf or read_conf(app / "fm1.toml")
    out = {}
    if conf.get("mirror"):
        out["mirror/index.html"] = fill((SRC / "web" / "mirror" / "index.html").read_text(encoding="utf-8"),
                                        dict({"NAME": conf.get("name", app.name)}, **(values or {})), "web/mirror")
    if conf.get("backup"):
        out["backup/index.html"] = fill((SRC / "web" / "backup" / "index.html").read_text(encoding="utf-8"),
                                        dict(backup_values(app, conf), **(values or {})), "web/backup")
    return out


def page(md, dst, conf, home, css=None, emu=True, title=None):
    args = [sys.executable, str(SRC / "tools" / "manual_html.py"), str(md), str(dst), "--name", conf["name"],
            "--repo", conf.get("repo", ""), "--tagline", conf.get("tagline", "")]
    #  GONGBOX: site_title, one <title> for every page of the site (manual_html.py --title,
    #  and the installer's own <title> in main() below). Unset, each page names itself as before.
    #
    #  GONGBOX: AND A PAGE MAY CARRY ITS OWN. fm1.toml manual_title / install_title name
    #  the tab for those two pages; the front page keeps site_title, which is the sentence a
    #  search result and a shared link show. The DESCRIPTION stays site_title either way -
    #  "Gongbox: Manual" is a tab label and not a description of anything, and the two were
    #  one field only because nothing had yet wanted them apart.
    if title or conf.get("site_title"):
        args += ["--title", title or conf["site_title"]]
        if title and conf.get("site_title"):
            args += ["--desc", conf["site_title"]]
    if not emu:
        args.append("--no-emu")
    #  GONGBOX: APP_DIR/site/style.css restyles every page of the site
    #  (manual_html.py --css). No file, no change - which is every firmware but this one.
    if css and css.exists():
        args += ["--css", str(css)]
    subprocess.run(args + (["--home"] if home else []), check=True, capture_output=True)


def main(app, pkg, version, out, dev_identity=False):
    app, pkg, out = Path(app).resolve(), Path(pkg), Path(out)
    conf = read_conf(app / "fm1.toml")
    conf.setdefault("name", app.name)
    #  GONGBOX: site_name, the name the PUBLIC sees, over fm1.toml's name.
    #
    #  The two are not always the same thing and in Gongbox they deliberately are not.
    #  fm1.toml name is "gongbox-pool", which exists so an image on this disk cannot be
    #  confused with the other app's in the same tree; it is a build's name. The site is
    #  read by somebody who has never heard of either app, and "gongbox-pool" tells them
    #  nothing and looks like a mistake. So: site_name sets the page's title and the name
    #  of the file they download, name goes on building the images.
    #
    #  It only ever renames. Nothing is keyed on it - the identity the installer checks
    #  comes from the package's own marker bytes (product_of above) and not from any name.
    conf["name"] = conf.get("site_name", conf["name"])
    file_name = conf["name"].lower()
    raw = pkg.read_bytes()
    product = product_of(raw)
    #  GONGBOX: --dev-identity, ONE identity and not a pattern.
    #
    #  The identity below is the RELEASE one - id_prefix and six digits. A firmware whose
    #  releases have never carried it has a different, equally sound arrangement: the page
    #  ships the dev identity its own units already report. Nothing in the install path
    #  wants the release shape - fm1ota.js install() compares the model before the write
    #  and then the WHOLE identity against the PACKAGE's own (META product, which is read
    #  out of the very file the visitor downloads), and fm1_install.py does the same - so a
    #  dev-identity package installs and verifies against itself.
    #
    #  It is this ONE string and not a loosened pattern: id_prefix + "00", which is what
    #  tools/build.py writes without --release. Anything else still stops the build.
    dev_id = conf.get("id_prefix", "FM-1_0") + "00"
    if dev_identity and product == dev_id:
        print(f"identity {product}: the dev identity, published on purpose (--dev-identity). The page checks the "
              f"download against this string and the FM-1 reports it after the write.")
    elif not re.fullmatch(re.escape(conf.get("id_prefix", "FM-1_0")) + r"\d{6}", product):
        #  GONGBOX: FM1_SITE_PREVIEW=1 builds the site from a package that is
        #  NOT a release, so a page can be read and reviewed before the release it will
        #  carry has been built - which is the position any first page is in.
        #
        #  It is a warning and not a door left open, and THE REASON THIS NOTE USED TO
        #  GIVE WAS WRONG. It said a preview site "would tell its visitor the
        #  install failed", because the identity is what the installer checks after the
        #  write. That is not so: what it checks the unit against is the identity it read
        #  out of the package itself, so any package is self-consistent and the install
        #  would report success. The reason not to publish a preview is the one left: the
        #  version on the page is whatever file was newest on disk, which is not a release
        #  anybody can ask for again. A dev identity that IS meant to be published says so
        #  with --dev-identity above, and names the string it expects.
        if os.environ.get("FM1_SITE_PREVIEW") != "1":
            raise SystemExit(f"{pkg}: identity {product!r}: make a release build (tools/build.py {app} --release X.Y), "
                             f"or pass --dev-identity to publish {dev_id!r}, the identity a build without --release "
                             f"carries")
        print(f"PREVIEW: {pkg} is not a release - identity {product!r}. This site is for reading: the version it "
              f"names is the newest file on disk and not a release. Do not publish it.")
    if b"FELUCCA-LOADER-1" not in raw:
        raise SystemExit(f"{pkg}: no update loader in it")
    #  GONGBOX: a site without the emulator is a site, not an error.
    #
    #  This refused to build at all without build/emu/app.wasm, which needs Emscripten.
    #  That is the right default for fm1-base's own firmwares, where the emulator is half
    #  the point of the page - but it makes "put an install page online" wait on a
    #  toolchain that has nothing to do with installing. Gongbox has no emulator yet, and
    #  the page it needs is the install page.
    #
    #  So: no app.wasm means no emu/ in the site and a line saying so. A landing page that
    #  links to emu/ when there is none is the thing to avoid, and that is the page
    #  author's to get right - there is no emulator to link to and nothing generates the
    #  link. Pass the wasm and it is copied exactly as before.
    emu = app / "build" / "emu"
    has_emu = (emu / "app.wasm").exists()
    name = f"{file_name}-{re.sub(r'[^A-Za-z0-9.-]', '-', version)}.fwsc"
    if out.exists():
        shutil.rmtree(out)
    for d in ("install", "firmware"):
        (out / d).mkdir(parents=True)
    shutil.copy(pkg, out / "firmware" / name)
    #  GONGBOX: mboot = false in fm1.toml leaves m-bootloader out of the site: the package is
    #  not copied and no "boot" goes in META, so web/installer.html leaves #mbootopt hidden and the option
    #  is never offered. A firmware that does not want to explain a second bootloader to its readers says so
    #  once in its config instead of carrying a changed copy of the page.
    boot = boot_name = None
    if conf.get("mboot", True):
        # m-bootloader (MIT), which the installer offers to install after the firmware, with its licence
        boot = SRC / "web" / "m-bootloader" / f"fm1-uboot-{MBOOT_VERSION}.fwsc"
        boot_name = f"m-bootloader-{MBOOT_VERSION}.fwsc"
        shutil.copy(boot, out / "firmware" / boot_name)
        shutil.copy(SRC / "web" / "m-bootloader" / "LICENSE", out / "firmware" / "m-bootloader-LICENSE.txt")
    for lic in sorted((SRC / "LICENSES").glob("*.txt")):   # the packages' parts under other licences (the JieLi SDK
        shutil.copy(lic, out / "firmware" / lic.name)      # files, an own-stack build's Apache / BSD parts): beside them
    #  GONGBOX: AND THE FONT'S OWN LICENCE, when fm1.toml names one (font_licence, a path
    #  relative to the app directory). The image carries glyphs drawn from a font, and the OFL asks for
    #  its copyright notice to travel with them - the firmware beside this file is the only copy most
    #  people downloading it will ever have. Unset, nothing is copied, which is what this did before:
    #  where the face comes from is the BUILD's business (tools/gen_font_set.py takes a directory of its
    #  own), so there is no path here to guess from.
    if conf.get("font_licence"):
        lic = (app / conf["font_licence"]).resolve()
        if not lic.is_file():
            raise SystemExit(f"fm1.toml font_licence: no {lic}")
        shutil.copy(lic, out / "firmware" / lic.name)
    # the installer
    html = (SRC / "web" / "installer.html").read_text(encoding="utf-8")
    lib = strip_module((SRC / "web" / "fm1pkg.js").read_text(encoding="utf-8")) + "\n" + \
        strip_module((SRC / "web" / "fm1ota.js").read_text(encoding="utf-8"))
    meta_d = {"version": version, "product": product, "pkg": "../firmware/" + name,
              "backup": bool(conf.get("backup"))}
    if boot:
        meta_d["boot"] = {"pkg": "../firmware/" + boot_name, "version": MBOOT_VERSION,
                          "sha256": hashlib.sha256(boot.read_bytes()).hexdigest()}
    meta = json.dumps(meta_d)
    #  GONGBOX: site_langs = ["en"] builds the page in one language (one_language above).
    if conf.get("site_langs"):
        html = one_language(html, set(conf["site_langs"]))
    for mark in ("/*LIB*/", "/*META*/"):
        if html.count(mark) != 1:
            raise SystemExit(f"web/installer.html must contain {mark} once")
    repo = conf.get("repo", "")
    credits = conf.get("credits", "")
    #  fonts: what the IMAGE's glyphs were drawn from, which is not always fm1-base's own. build.sh may
    #  hand tools/gen_font_set.py another set (Gongbox draws its from Archivo), and the page then credited
    #  a font the firmware does not contain - a licence's attribution, pointed at the wrong author. Unset,
    #  it is fm1-base's own font, exactly as the page read before.
    for key, val in (("NAME", conf["name"]), ("REPO", repo), ("REPO_SHORT", re.sub(r"^https?://", "", repo)),
                     ("LICENSE", conf.get("licence", "MPL-2.0")), ("CREDITS", " " + credits if credits else ""),
                     ("FONTS", conf.get("fonts", "Barlow Semi Condensed (SIL OFL 1.1)"))):
        html = html.replace("{{" + key + "}}", val)
    #  GONGBOX: install_title over site_title for this one page (see page() above).
    tab = conf.get("install_title") or conf.get("site_title")
    if tab:
        html, n = re.subn(r"<title>.*?</title>", "<title>" + tab + "</title>", html, count=1)
        if n != 1:
            raise SystemExit("web/installer.html: no <title> to set the site's title on")
    # the firmware's own steps around an install (fm1.toml install_app = "web/install_app.js": an expression, an
    # object with before / after; web/installer.html APP), or none
    app_js = (app / conf["install_app"]).read_text(encoding="utf-8") if conf.get("install_app") else "null"
    #  the firmware's own wording over the page's (fm1.toml install_text = "web/install_text.json":
    #  {"en": {key: "..."}, ...}), or none. web/installer.html APP_TEXT says what it is for.
    app_text = (app / conf["install_text"]).read_text(encoding="utf-8") if conf.get("install_text") else "{}"
    json.loads(app_text)                                   # a bad file breaks the page silently; fail here
    for mark in ("/*APP*/", "/*TEXT*/"):
        if html.count(mark) != 1:
            raise SystemExit(f"web/installer.html must contain {mark} once")
    (out / "install" / "index.html").write_text(html.replace("/*LIB*/", lib).replace("/*META*/", meta)
                                                .replace("/*TEXT*/", app_text)
                                                .replace("/*APP*/", app_js), encoding="utf-8")
    # the front page and the manual (complete pages, their images beside them)
    landing = app / "site" / "landing.md"
    if not landing.exists():
        raise SystemExit(f"no {landing}: the site's front page")
    filled = out / "_landing.md"                    # the version and the package's file name, known only now
    filled.write_text(landing.read_text(encoding="utf-8").replace("{{VERSION}}", version).replace("{{PKG}}", name),
                      encoding="utf-8")
    page(filled, out / "index.html", conf, True, app / "site" / "style.css", has_emu)
    filled.unlink()
    if (app / "site" / "img").is_dir():
        shutil.copytree(app / "site" / "img", out / "img")
    manual = app / "docs" / "MANUAL.md"
    if manual.exists():
        (out / "manual").mkdir()
        page(manual, out / "manual" / "index.html", conf, False, app / "site" / "style.css", has_emu,
             conf.get("manual_title"))
        if (app / "docs" / "img").is_dir():
            shutil.copytree(app / "docs" / "img", out / "manual" / "img")
    if has_emu:
        shutil.copytree(emu, out / "emu")
    if (app / "web" / "words").is_dir():
        shutil.copytree(app / "web" / "words", out / "words")
    tools = tool_pages(app, conf)
    for p, h in tools.items():
        (out / p).parent.mkdir(parents=True, exist_ok=True)
        (out / p).write_text(h, encoding="utf-8")
    (out / ".nojekyll").write_text("")
    print(f"site: {out}: index.html, install/ ({product}), {'manual/, ' if manual.exists() else ''}"
          f"{'emu/, ' if has_emu else ''}words/, "
          f"{''.join(p.split('/')[0] + '/, ' for p in tools)}firmware/{name} ({len(raw)} B)")
    if not has_emu:
        print(f"     no emulator: there is no {emu}/app.wasm (tools/build.py {app} --web, which needs Emscripten)")


if __name__ == "__main__":
    argv = [a for a in sys.argv[1:] if a != "--dev-identity"]
    if len(argv) != 4:
        sys.exit(__doc__)
    main(*argv, dev_identity="--dev-identity" in sys.argv[1:])
