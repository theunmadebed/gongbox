#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
"""GONGBOX'S INSTALL PAGE, BUILT AND PUBLISHED BY ONE COMMAND.

    tools/publish_site.py 1.2              build release 1.2, make the site, stop
    tools/publish_site.py 1.2 --push       ... and push it to GitHub Pages
    tools/publish_site.py 1.7 --built      publish the 1.7 image ALREADY on disk, unchanged
                                           (--push as well, to put it online)
    tools/publish_site.py --preview        a site from the newest image on disk,
                                           for reading. Never pushed - see below
    tools/publish_site.py --check          say what a release would do to presets
                                           and change nothing

THE RULE: releasing a later version means publishing the new image and
nothing else changing on the page by hand. So everything the page says about a
version - the number, the download, what happens to the presets - is filled in
here from the build, and pool/site/landing.md.in is the only prose.

WHAT IT DOES, in order:

  1. refuses a dirty tree (a release has to be a commit somebody can go back to)
  2. THE PRESET GUARD - below, and it is the reason this file exists
  3. GB_RELEASE=X.Y ./build.sh pool - or, with --built, NO BUILD AT ALL and the
     image already on disk for that version, which is how an image a person has
     played and approved on hardware is the one that goes online
  3a. THE PACKAGE IDENTITY IS THE DEV ONE, FM-1_1900, unless --release-identity.
     This once forced the release identity because make_site.py refused a
     dev one, and the reason that refusal gave was that the installer "would tell
     its visitor the install failed". IT WOULD NOT: fm1ota.js install() compares
     the model before the write and then compares the unit's whole identity
     against THE PACKAGE'S OWN - META product, read out of the file the visitor
     downloads - and fm1_install.py does the same. A dev-identity package is
     therefore self-consistent all the way through, and make_site.py now takes
     --dev-identity, which accepts that one string and no other.
     AND IT IS THE PROVEN PATH, not a compromise: every Gongbox image ever
     written to an FM-1 has carried FM-1_1900, twenty-seven writes of it, while
     the release identity has never been on a unit at all - the FM-1 checks a
     package inside its own running firmware before starting the loader, and that
     code is M-VAVE's and is not in this tree
  4. writes pool/site/landing.md from landing.md.in, filling in the preset verdict
     and the repository
  5. base/tools/make_site.py: the front page, the install page, the manual and the
     download, into pool/build/site
  6. the CNAME GitHub Pages needs for gongbox.jack.glass
  7. records what was published in pool/site/published.json, which is what the NEXT
     release's guard reads
  8. --push: force-pushes pool/build/site to the gh-pages branch, OVER SSH
     (git@github.com:theunmadebed/gongbox.git). fm1.toml's `repo` stays the
     https URL, because that is the link the page shows a visitor.

THE PRESET GUARD. The standing rule is that no release loses presets. The
flash cannot lose them - the presets live at 0xB2000 and up and a
firmware write never reaches above 0x93000 - but whether the NEW build can READ
them is a different question, and it turns on one byte.

Each preset carries GB_SAVE_VER. sv_unpack() accepts any version from
GB_SAVE_VER_MIN to GB_SAVE_VER and converts along a chain in between, so a unit
running an older release keeps its presets across an update exactly when the
release it is updating TO still reads the version it wrote. That is the whole
rule, and this reads the three numbers straight out of pool/app.c and applies it:

    GB_SAVE_VER_MIN <= published GB_SAVE_VER <= GB_SAVE_VER  -> kept (converted along
                                                                the chain if it is older)
    anything else                                            -> the banks read EMPTY

(This paragraph and the code under it once said GB_SAVE_VER or GB_SAVE_VER_OLD,
which was the device's rule for a while and not afterwards. See save_versions().)

The third case is not a loss of data - the bytes stay and an older firmware finds
them again - but it is a loss to the person holding the unit, so it stops the
publish unless --presets-reset is passed, and then the page says so in its own
words instead of claiming the presets are kept.

(GB_SAVE_LEN is the other half of the device's check. It is not read here because
it is an arithmetic expression over NKNOB and the rest rather than a literal, and
because this project's rule is that the record's shape and GB_SAVE_VER move
together - the shape is what the version is FOR. If that rule is ever broken, the
device catches it and the banks read empty; this would have said they were kept.
That is the one gap, and it is written down rather than papered over.)

WHY --preview EXISTS. The first page has to be read before the release it carries
has been built. A preview site is made from whatever image is newest on disk, which
is a dev build, so the FM-1 would report an identity the installer does not expect
and the page would say the install failed. It is for reading. --push refuses it.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parents[1]           # firmware/
APP = HERE / "pool"
SITE = APP / "site"
OUT = APP / "build" / "site"
PUBLISHED = SITE / "published.json"
DOMAIN = "gongbox.jack.glass"
#  WHO THE gh-pages COMMITS ARE BY, and why it is written here rather than left to git.
#
#  This tool makes a THROWAWAY repository in pool/build/site and commits to it. A fresh
#  repository inherits only the GLOBAL identity, and this Mac has none - no ~/.gitconfig
#  at all - because the working repository's name and address are set LOCALLY. So the
#  commit died with "Author identity unknown" after the site had been built and the
#  package copied, which is the worst place for it: everything had worked and nothing
#  had been pushed. It would have done the same on the 1.7 launch.
#
#  The same two strings as tools/make_public_repo.py, for the same reason given at
#  length there: these commits are PUBLIC and permanent - the author is inside the
#  commit's own hash - so they carry GitHub's noreply address for the account and not a
#  personal one. It is deliberately NOT read from this checkout's .git/config.
#
#  Setting a global identity would fix the symptom by changing a file outside this tree,
#  on a machine where that is the owner's to decide and nobody else's.
AUTHOR_NAME = "theunmadebed"
AUTHOR_EMAIL = "363299893+theunmadebed@users.noreply.github.com"


def run(*cmd, **kw):
    return subprocess.run([str(c) for c in cmd], check=True, cwd=HERE, **kw)


def save_versions():
    """(GB_SAVE_VER, GB_SAVE_VER_OLD, GB_SAVE_VER_MIN) out of pool/app.c - all plain literals.

    MIN IS READ, AND IT IS THE ONE THAT DECIDES. This used to read GB_SAVE_VER and
    GB_SAVE_VER_OLD and apply "this version or the one before", which was the device's rule
    for a while and then stopped being it: sv_unpack() and pre_used() both test
    `ver < GB_SAVE_VER_MIN || ver > GB_SAVE_VER` and convert along a chain in between. So the
    guard was two releases behind the firmware, and on this very release it was WRONG IN THE
    WORSE DIRECTION OF THE TWO IT COULD BE: 1.7 reads 14 to 19, the last published release
    wrote 15, and the guard would have refused to publish at all, claiming that every
    preset on both units would read empty. (Not too permissive, which would have been the
    dangerous way round - but a guard that cries wolf is a guard somebody passes
    --presets-reset to, and then it cannot cry at all.)

    The lesson is the project's own and is why all three are read here rather than two: a tool
    that restates the firmware's rule in its own words goes stale silently, so it reads the
    firmware's own numbers and applies the firmware's own comparison."""
    src = (APP / "app.c").read_text(encoding="utf-8")
    out = []
    for macro in ("GB_SAVE_VER", "GB_SAVE_VER_OLD", "GB_SAVE_VER_MIN"):
        m = re.search(rf"^#define\s+{macro}\s+(\d+)u?\b", src, re.M)
        if not m:
            raise SystemExit(f"pool/app.c: no #define {macro} - the preset guard cannot read it")
        out.append(int(m.group(1)))
    ver, old, low = out
    if not low <= old <= ver:
        raise SystemExit(f"pool/app.c: GB_SAVE_VER_MIN {low}, GB_SAVE_VER_OLD {old}, GB_SAVE_VER {ver} - "
                         f"MIN <= OLD <= VER is what the chain in sv_unpack() assumes")
    return ver, old, low


#  THE INSTALL PAGE'S OWN WORDING, written from the same check (base/web/installer.html
#  APP_TEXT). fm1-base's standing line is "Back up first. Installing can lose what Gongbox
#  has saved", which is not true of Gongbox and is the first thing somebody updating would
#  read. These replace it with what this particular release actually does.
#
#  English only, on purpose. The page is fm1-base's English and Japanese; writing Japanese
#  here that nobody in this project can check would be worse than leaving fm1-base's, which
#  errs towards warning about a loss that will not happen rather than the other way round.
#  APPROVED WORDING, from gongbox/gongbox-site-copy.md. These three do not
#  depend on the preset verdict, so they go on the page whichever way it lands. They are copied
#  from that document as written: where one of them is not true of the firmware it goes back to
#  its author, it is not reworded here.
INSTALL_TEXT_COMMON = {
    "direct": "Connect the USB cable directly to the computer.",
    #  fm1-base's line was "If the FM-1 no longer starts, a Mac can put the stock firmware back",
    #  which promises more than the link delivers: it leads to felucca-bsp's fm1_rescue.py - a
    #  terminal, Python with pyusb, administrator rights, and the unit put into the chip's own
    #  update mode by hand - and that published copy only knows the older Puya flash part, so it
    #  stops on a newer unit. This is the approved replacement. The link is unchanged.
    #  ONE SYMPTOM A SENTENCE, in the order they were approved in, each named by what the
    #  person can SEE. A list is not possible here and neither are separate
    #  lines: installer.html sets these with `e.textContent = t(...)` into a
    #  <p>, so markup would be shown as text and a newline collapses to a
    #  space - and this page is fm1-base's, which our style.css does not reach
    #  (make_site.py gives --css to the landing and the manual only).
    #
    #  THE FIRST LINE DOES NOT MENTION HOLD-REC, and that is the whole of what
    #  changed from the wording first proposed: holding REC calls usb_detach()
    #  and resets into the chip's mask-ROM mode, where the computer sees a USB
    #  DISK named "WL82 UBOOT1.00" (rescue/MvaveFM1Unbricker/UNBRICK-GUIDE.md).
    #  This page is Web MIDI, so it cannot see the unit there at all - and for
    #  the symptom that line names, the gesture takes away the only interface
    #  the page has. What is on the page instead is what fm1-base's own
    #  `notfound` says when it happens. Rulings 16 and 17 in
    #  gongbox-site-copy.md.
    #
    #  AND SHRUB'S GESTURE IS NOWHERE NEAR THIS. Theirs is OCT- and OCT+ held
    #  while turning on; here that is panel_setup() - HARDWARE CALIBRATION,
    #  which relearns every button and knob (device/panel.c).
    "brick": "The FM-1 works but this page can't find it: check the USB cable is a data cable, "
             "close any other software or tab using the FM-1, and press Install again. "
             "The install stopped part way: press Install again. It carries on from where it "
             "stopped, even if the FM-1 has been switched off. "
             "It's stuck on the GONGBOX screen: leave it switched on. It restarts itself and "
             "comes up in SAFE MODE, and you can install again. "
             "The screen stays dark: this page can't reach it. There is a repair tool for "
             "technical users. It needs a Mac and Terminal, and may not work on newer units.",
    #  CLOSE OTHER SOFTWARE AS A STEP AND NOT AS AN ERROR. fm1-base's `notfound`
    #  already says to close them, which is after it has gone wrong; every write
    #  in WRITES.md records Live and Max quit first as a precondition. The
    #  browser sentence is fm1-base's own and is kept word for word.
    "intro": "Connect the FM-1 by USB. Close any music software using it, and any other tab with "
             "a firmware installer or editor open. Then press Install. It works in Chrome or Edge; "
             "the browser asks once to allow MIDI: allow it.",
    "stockwhy": "This puts M-VAVE's own firmware back, over the same USB cable. Presets saved in "
                "Gongbox may be lost.",
    #  AN INSTALL STOPPED PART WAY IS HELD IN FLASH, not in RAM, so it survives the
    #  power going off: ota.c programs the update record with ota_prog(OTA_RES, ...)
    #  and reads it back before committing, and the build that would NOT survive -
    #  FELUCCA_OTA_RAMONLY, "RAM record only, no power-loss resume" - is not the one
    #  we make. ldr_core.c: "Power loss during 3: the record is still there, the SPL
    #  runs the loader again on the next power-on and the host can resume."
    #
    #  So the unit comes back as the LOADER and the page finds it (/^ota-/i), and
    #  the line says switching it off changes nothing rather than warning against
    #  something that does no harm.
    "stopped": "Stopped part way. The FM-1 stays in update mode, and switching it off and on "
               "does not change that: replug the USB cable and press Install again, and it "
               "carries on from where it stopped.",
    "reportwhy": "If the FM-1 crashed, don't switch it off: connect it by USB and press the button "
                 "below. The crash record survives a restart, but not switching off. Copy what "
                 "appears and post it at github.com/theunmadebed/gongbox/issues, with what you were "
                 "doing at the time.",
}
#  "Gongbox" and not {{NAME}}: make_site.py fills {{NAME}} into the page BEFORE it inlines this
#  file at /*TEXT*/, so a placeholder here would reach the reader as four braces and a word.
INSTALL_TEXT_KEPT = {
    "en": {
        "bakh": "Already on Gongbox? Your presets are kept.",
        #  THE APPROVED WORDING, less three words. It ended "The unit's tuning, colourway and clock
        #  setting are kept too", with the instruction to check that the clock setting really
        #  is kept across an install and to leave it out if not. It is not: the firmware keeps the
        #  clock choice out of `gb` and out of the unit record on purpose, so the unit powers up
        #  on Internal every time, and the only two things the record carries are the tuning and
        #  the colourway (uv_pack, pool/app.c). Left out under that instruction, and reported back.
        "confirmbak": "They are stored in a part of the FM-1 that a firmware write does not reach, and this "
                      "version reads them. The unit's tuning and colourway are kept too. Everything else starts "
                      "fresh, as it does at every power-up.",
        "bakok": "I understand.",
    },
}
#  NOT APPROVED WORDING - this page is only ever built with --presets-reset, which is itself a
#  decision somebody has to make, and the landing page's locked line ("Your presets are kept")
#  stops being true at the same moment. Both wordings go back for approval before such a release.
INSTALL_TEXT_RESET = {
    "en": {
        "bakh": "This version cannot read your presets.",
        "confirmbak": "It stores them differently from the version on this unit, so all forty-four slots will "
                      "look empty. Nothing is erased - installing the older version again brings them back - but "
                      "this version will not load them.",
        "bakok": "I understand, and I still want to install it.",
    },
}


def preset_verdict(ver, low, forced):
    """(kept?, the sentence the page prints) for a unit coming from the last published release"""
    #  THE LOCKED LINE: "Already on Gongbox? Your presets are kept. To check your
    #  version, press GLO twice." Four words, the same for all three kept cases - a unit with no
    #  published release behind it, one on this exact save version, and one on the version before
    #  it that this build converts. The difference between them changes nothing the reader does,
    #  and the detail that used to be here now lives on the install page, in that wording.
    was = json.loads(PUBLISHED.read_text()).get("save_ver") if PUBLISHED.exists() else None
    #  THE DEVICE'S OWN TEST, copied rather than paraphrased: sv_unpack() and pre_used()
    #  accept any version from GB_SAVE_VER_MIN to GB_SAVE_VER and convert along the chain.
    if was is None or low <= was <= ver:
        return True, "Your presets are kept."
    if not forced:
        raise SystemExit(
            f"REFUSING TO PUBLISH: the last published release wrote presets as version {was}, and this build "
            f"reads {low} to {ver}. Every preset on every unit that updates would read as an empty slot.\n"
            f"They are not erased - going back to the older release finds them again - but anyone who updates "
            f"loses the use of them.\n"
            f"If that is intended, pass --presets-reset and the page will say so plainly.")
    #  NOT APPROVED WORDING, and it replaces a locked line - see INSTALL_TEXT_RESET above.
    return False, ("This version cannot read presets saved by the last one: your forty-four slots will look "
                   "empty. Nothing is erased - installing the previous version again brings them back.")


def ssh_remote(url):
    """https://github.com/owner/name -> git@github.com:owner/name.git"""
    m = re.fullmatch(r"https?://([^/]+)/([^/]+/[^/]+?)(?:\.git)?/?", url)
    if not m:
        raise SystemExit(f"pool/fm1.toml repo = {url!r}: not a URL this can turn into an ssh remote")
    return f"git@{m.group(1)}:{m.group(2)}.git"


def newest_image():
    builds = sorted((APP / "build").glob("gongbox-*.fwsc"), key=lambda p: p.stat().st_mtime)
    if not builds:
        raise SystemExit("no pool/build/gongbox-*.fwsc to preview from")
    return builds[-1]


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("version", nargs="?", help="X.Y or X.Y.Z")
    ap.add_argument("--push", action="store_true", help="push the site to the gh-pages branch")
    ap.add_argument("--preview", action="store_true", help="a site from the newest image on disk, for reading")
    ap.add_argument("--check", action="store_true", help="say what a release would do to presets, change nothing")
    ap.add_argument("--presets-reset", action="store_true",
                    help="publish although the presets on an updating unit will read as empty")
    ap.add_argument("--dirty", action="store_true", help="allow a build from a tree with uncommitted changes")
    ap.add_argument("--built", action="store_true",
                    help="publish the image already on disk for this version, unchanged - no build")
    ap.add_argument("--release-identity", action="store_true",
                    help="build with the release package identity (FM-1_19XXYYZZ) instead of the dev one")
    a = ap.parse_args()

    ver, old, low = save_versions()
    kept, sentence = preset_verdict(ver, low, a.presets_reset or a.check or a.preview)
    was = json.loads(PUBLISHED.read_text()).get("save_ver") if PUBLISHED.exists() else None
    print(f"presets: this build reads save versions {low} to {ver} (the one before it is {old}); "
          f"last published wrote {was if was is not None else 'nothing yet'} -> "
          f"{'KEPT' if kept else 'THE BANKS WILL READ EMPTY'}")
    if a.check:
        return 0

    if a.preview:
        if a.push:
            raise SystemExit("--preview and --push: a preview site carries a dev identity and must not be published")
        pkg, version = newest_image(), "preview"
        m = re.fullmatch(r"gongbox-(.+)\.fwsc", pkg.name)
        version = m.group(1) if m else "preview"
        os.environ["FM1_SITE_PREVIEW"] = "1"
        print(f"preview from {pkg.relative_to(HERE)} (no build)")
    else:
        if not a.version:
            raise SystemExit("a version: tools/publish_site.py 1.2 (or --preview)")
        if not re.fullmatch(r"\d{1,2}\.\d{1,2}(\.\d{1,2})?", a.version):
            raise SystemExit(f"{a.version}: a release is X.Y or X.Y.Z, up to two digits each")
        dirty = subprocess.run(["git", "diff", "--quiet", "HEAD"], cwd=HERE).returncode != 0
        if dirty and not a.dirty:
            raise SystemExit("the tree has uncommitted changes: commit them, so the release is a commit "
                             "somebody can come back to (or --dirty to build anyway)")
        version = a.version
        pkg = APP / "build" / f"gongbox-{version}.fwsc"
        #  --built, THE IMAGE THAT IS ALREADY ON THE UNIT.
        #
        #  The version to publish is the image already written to hardware, unchanged. A
        #  release this path BUILDS cannot be that image: the stamp carries the commit, so
        #  any commit after the one it was built from gives different bytes, and the bytes
        #  that matter are the ones a person has played and approved. So the published file
        #  is the file that was written to hardware, and the two cannot drift apart.
        #
        #  It prints the sha256 and the identity rather than taking either on trust, because
        #  "the image on the unit" is a claim about a particular 611,490 bytes and the only
        #  thing that can check it is a go-ahead that quotes that sha256.
        if a.built:
            if not pkg.exists():
                raise SystemExit(f"--built: {pkg.relative_to(HERE)} is not there. Leave --built off to build it.")
            sha = hashlib.sha256(pkg.read_bytes()).hexdigest()
            sys.path.insert(0, str(HERE / "base" / "tools"))
            import fm1_install                                    # noqa: E402  product_of, the installer's own
            ident = fm1_install.product_of(pkg.read_bytes())
            print(f"--built: {pkg.relative_to(HERE)}, {pkg.stat().st_size} B\n"
                  f"         sha256   {sha}\n"
                  f"         identity {ident}   (product_of, the installer's own reader)")
        else:
            if pkg.exists():
                raise SystemExit(f"{pkg.relative_to(HERE)} exists already - that version has been built. "
                                 f"Pick the next number, or --built to publish the one on disk unchanged.")
            print(f"building release {version} ...")
            #  GB_IDENTITY: the release identity is OPT-IN (build.sh), because
            #  writing a new identity onto a unit is unproven on hardware. This line used to
            #  force it on anyway, on the strength of make_site.py's refusal and the reason
            #  it gave for it - "the installer would tell its visitor the install failed".
            #
            #  THAT REASON WAS NOT TRUE, so the force is gone. What the installer
            #  compares the unit against after the write is the identity it read out of the
            #  PACKAGE, so a dev-identity package verifies against itself; make_site.py takes
            #  --dev-identity for exactly this and names the one string it will accept. The dev
            #  identity is also the only one with hardware behind it - twenty-seven writes, all
            #  FM-1_1900 - and the release identity has never been on a unit, so it is the
            #  riskier of the two to put in front of a stranger. --release-identity opts in.
            run("sh", "build.sh", "pool",
                env={**os.environ, "GB_RELEASE": version,
                     "GB_IDENTITY": "release" if a.release_identity else "dev"})
            if not pkg.exists():
                raise SystemExit(f"the build did not write {pkg.relative_to(HERE)}")

    #  the page's prose, with this release's own facts filled in
    repo = re.search(r'^repo\s*=\s*"([^"]*)"', (APP / "fm1.toml").read_text(), re.M).group(1)
    md = (SITE / "landing.md.in").read_text(encoding="utf-8")
    md = md.replace("{{PRESETS}}", sentence).replace("{{REPO_SHORT}}", re.sub(r"^https?://", "", repo)) \
           .replace("{{REPO}}", repo)
    left = sorted(set(re.findall(r"\{\{[A-Z_]+\}\}", md)) - {"{{VERSION}}", "{{PKG}}"})
    if left:
        raise SystemExit(f"landing.md.in: {' '.join(left)} not filled in")
    (SITE / "landing.md").write_text(md, encoding="utf-8")

    #  and the install page's own two sentences, from the same verdict
    text = INSTALL_TEXT_KEPT if kept else INSTALL_TEXT_RESET
    text = {"en": {**INSTALL_TEXT_COMMON, **text["en"]}}
    (APP / "web" / "install_text.json").write_text(
        json.dumps(text, indent=2) + "\n", encoding="utf-8")

    #  --dev-identity when the package carries it: read off the package itself rather than
    #  inferred from which branch above ran, so --built and a fresh build are checked alike.
    sys.path.insert(0, str(HERE / "base" / "tools"))
    import fm1_install                                            # noqa: E402
    dev_id = re.search(r'^id_prefix\s*=\s*"([^"]*)"', (APP / "fm1.toml").read_text(), re.M).group(1) + "00"
    site_args = ["--dev-identity"] if fm1_install.product_of(pkg.read_bytes()) == dev_id else []
    run(sys.executable, HERE / "base" / "tools" / "make_site.py", APP, pkg, version, OUT, *site_args)

    #  GitHub Pages serves the custom domain only if this file is at the site root,
    #  and make_site.py rebuilds the directory from scratch, so it goes in afterwards.
    (OUT / "CNAME").write_text(DOMAIN + "\n")
    print(f"CNAME: {DOMAIN}")

    if not a.preview:
        PUBLISHED.write_text(json.dumps({
            "version": version, "save_ver": ver, "save_ver_old": old,
            "presets_kept_from": was, "package": pkg.name,
        }, indent=2) + "\n")
        print(f"published.json: version {version}, save version {ver}")

    if a.push:
        #  OVER SSH. fm1.toml's `repo` is the https URL because that is the link the page
        #  shows a visitor; a push to it would want a token in a prompt or a credential
        #  helper, and this Mac has neither. It has an ed25519 key, so the push goes to
        #  the same repository by its ssh address and the page keeps the https one.
        remote = ssh_remote(repo)
        sha = subprocess.run(["git", "rev-parse", "--short", "HEAD"], cwd=HERE,
                             capture_output=True, text=True).stdout.strip()
        shutil.rmtree(OUT / ".git", ignore_errors=True)
        #  the identity goes in between the init and the commit, because a repository
        #  that does not exist yet cannot be configured - see AUTHOR_NAME above
        for cmd in (["git", "init", "-q", "-b", "gh-pages"],
                    ["git", "config", "user.name", AUTHOR_NAME],
                    ["git", "config", "user.email", AUTHOR_EMAIL],
                    ["git", "add", "-A"],
                    ["git", "commit", "-q", "-m", f"Site for Gongbox {version} (from {sha})"],
                    ["git", "push", "-q", "-f", remote, "gh-pages"]):
            subprocess.run(cmd, cwd=OUT, check=True)
        print(f"author: {AUTHOR_NAME} <{AUTHOR_EMAIL}>")
        shutil.rmtree(OUT / ".git", ignore_errors=True)
        print(f"pushed the site for {version} to gh-pages at {remote}")
    else:
        print(f"site: {OUT.relative_to(HERE)} - not pushed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
