#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Jack Glass
"""THE PUBLIC REPOSITORY, ASSEMBLED FROM THIS TREE INTO A FRESH ONE.

    tools/make_public_repo.py OUT_DIR [--init]

WHY THIS EXISTS AND IS NOT "push the repo we have". The `FM 1` repository cannot be
published, now or after any amount of deleting, because the things that must not go
out are IN ITS HISTORY. `git ls-files` lists them today:

    gongbox/firmware/rescue/FM-1.fwsc, FM-1-V15.fwsc   M-VAVE's own firmware
    gongbox/firmware/rescue/fm1-dump-*.bin             two 1 MiB images of a unit's flash
    gongbox/firmware/rescue/wl82loader.bin             a JieLi loader blob
    gongbox/firmware/rescue/MvaveFM1Unbricker/         somebody else's repository
    gongbox/firmware/sdk/                              the JieLi SDK, which fm1-base's
                                                       LICENSING.md says is "never in
                                                       this repository"

A deletion commit removes them from the tip and leaves every one of them fetchable.
So the public repository starts empty, with this tree copied into it, and nothing
else ever reaches it.

The list below is an ALLOW list and not a deny list, which is the whole point: a file
added here later is not published until somebody adds it, where a deny list publishes
everything nobody thought of. The run prints what it left out.

WHAT GOES:

    base/          fm1-base and felucca-bsp as vendored, MPL-2.0 (our twelve changed and
                   added files among them - that is the licence's requirement)
    pool/          the instrument: the source, the site's prose, the screenshots
    ref/           THE ENGINE'S SOURCE, from gongbox/ref - a level ABOVE this tree
    app/           the older full app, and app/fonts/Archivo.ttf, which a pool build reads
    tools/         ours
    build.sh
    public/        README, LICENSE, CREDITS -> the repository's root

WHAT DOES NOT: rescue/, sdk/, every build/ directory, the .rec files, the .DS_Stores,
the GENERATED directories (pool/gen, app/gen, pool/web), and the working documents in
gongbox/ above this directory, which are a diary with personal names, other people
and a particular unit all through them.

ref/ GOES IN AND THE GENERATED COPIES OF IT COME OUT. It was once the other way
round, which is a plainer fault than it sounds:

  * `ref/` holds the ENGINE - gb_pool.c, the sequencer, the hockets, the reverb, every
    voice. It sits in gongbox/ beside firmware/ rather than inside it, so none of the
    trees below reached it and it was never published at all.
  * `pool/gen/ref/` holds build.sh's read-only STAGED COPIES of those same files, which
    is what the container compiles. It is git-ignored - this tool walks the filesystem
    and not `git ls-files`, so it copied them anyway.

So the published repository carried the generated copies of the engine and not its
source, and `./build.sh pool` in a fresh clone stopped at
`cp: ../ref/gb_pool.c: No such file or directory`. It was never run from a clone, which
is how both halves sat there together. build.sh now looks in ../ref or ./ref, and this
tool puts ref/ beside pool/ and leaves the three generated directories out. There is a
check: tools/nothing_of_his.py, and it builds the host simulator in the assembled copy.

The rule for the launch: the public copy holds build inputs only.
"""
import argparse
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parents[1]           # firmware/

#  Who the public repository's commits are by. See the long note in main().
AUTHOR_NAME = "theunmadebed"
AUTHOR_EMAIL = "363299893+theunmadebed@users.noreply.github.com"

#  (what, why it is here) - the comment is for the person reading the listing, who has to
#  be able to see at a glance that nothing private is on it
TREES = [
    ("base",  "fm1-base + felucca-bsp as vendored (MPL-2.0), with our changes to it"),
    ("pool",  "Gongbox itself: the source, the site's prose, the page screenshots"),
    ("app",   "the earlier full app, and app/fonts (a pool build reads Archivo.ttf)"),
    ("tools", "Gongbox's own tools"),
]
FILES = [("build.sh", "the build")]
#  (what, where it comes from, why) - a tree from OUTSIDE firmware/. gongbox/ref is the
#  engine's one copy; build.sh stages it into <app>/gen/ref on every build.
OUTSIDE = [("ref", HERE.parent / "ref", "the engine's source: the voices, the sequencer, "
                                        "the hockets and the reverb")]

#  pruned inside the trees above
DROP_DIRS = {"build", "__pycache__", ".git", "shots", "renders"}
#  WHOLE DIRECTORIES OF BUILD OUTPUT, by path and not by name.
#
#  pool/gen and app/gen are build.sh's staged engine plus its generated headers
#  (gb_build.h, gb_bigfont.h); pool/web is the words file build.sh writes and the install
#  text tools/publish_site.py writes. All of it is remade by a build, and shipping the
#  staged engine is what hid the missing ref/ above.
#
#  BY PATH, because by NAME would take base/web with it - installer.html, fm1ota.js,
#  fm1pkg.js and the mirror and backup pages, which are the whole install page. The first
#  draft of this put "web" in DROP_DIRS and would have published a repository that cannot
#  build its own site. (KEEP would have saved base/web/m-bootloader and nothing else.)
DROP_PREFIX = ("pool/gen", "app/gen", "pool/web")
DROP_SUFFIX = {".rec", ".fwsc", ".bin", ".elf", ".o", ".dis", ".raw", ".pyc"}
#  ... except these, which are source and must go
#  ... except these, which are source and must go. base/web/m-bootloader is the one that
#  is not obvious: it is a .fwsc and a .boot, which the rules above drop as build output,
#  but they are m-bootloader's own release (MIT, with its LICENSE beside them) and
#  base/tools/make_site.py copies them into every site it builds. Without them the public
#  repository could not rebuild its own page, which is most of the point of publishing it.
KEEP = {"pool/docs/img", "pool/site", "base/web/m-bootloader"}


def wanted(rel: Path) -> bool:
    s = rel.as_posix()
    #  the generated trees first: they are output wherever KEEP might think otherwise
    if any(s == d or s.startswith(d + "/") for d in DROP_PREFIX):
        return False
    if any(s.startswith(k + "/") or s == k for k in KEEP):
        return True
    if any(part in DROP_DIRS for part in rel.parts[:-1]):
        return False
    if rel.name in (".DS_Store",) or rel.suffix in DROP_SUFFIX:
        return False
    return True


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("out", type=Path)
    ap.add_argument("--init", action="store_true", help="git init the result and make the first commit")
    a = ap.parse_args()
    out = a.out.resolve()
    if out.exists() and any(out.iterdir()):
        raise SystemExit(f"{out} is not empty: this writes a fresh repository, so give it a new directory")
    if HERE in out.parents or out == HERE:
        raise SystemExit("the output must be outside this tree")

    taken = dropped = 0
    for tree, why in TREES:
        src = HERE / tree
        for f in sorted(src.rglob("*")):
            if f.is_dir():
                continue
            rel = f.relative_to(HERE)
            if not wanted(rel):
                dropped += 1
                continue
            dst = out / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(f, dst)
            taken += 1
        print(f"  {tree:<6} {why}")
    #  the trees that live OUTSIDE firmware/ - ref/, the engine's source.
    #  Its files are named relative to the tree, so DROP_SUFFIX still drops gb_ref's
    #  build leftovers and the gate's .sha256 files go in, which is what they are for.
    for tree, src, why in OUTSIDE:
        if not src.is_dir():
            raise SystemExit(f"{src} is not there: the engine's source is what build.sh stages")
        for f in sorted(src.rglob("*")):
            if f.is_dir():
                continue
            rel = Path(tree) / f.relative_to(src)
            if not wanted(rel):
                dropped += 1
                continue
            dst = out / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(f, dst)
            taken += 1
        print(f"  {tree:<6} {why}")
    for f, why in FILES:
        shutil.copy2(HERE / f, out / f)
        taken += 1
    for f in sorted((HERE / "public").iterdir()):     # README, LICENSE, CREDITS, .gitignore
        if f.is_file():
            shutil.copy2(f, out / f.name)
            taken += 1

    #  THE CHECK THAT MATTERS, done on the result rather than trusted to the rules above
    bad = []
    for f in out.rglob("*"):
        if f.relative_to(out).as_posix().startswith("base/web/m-bootloader/"):
            continue                                  # MIT, and the site needs it (see KEEP)
        if f.is_file() and (f.suffix in {".rec", ".bin", ".fwsc"} or "rescue" in f.parts or "sdk" in f.parts):
            bad.append(f.relative_to(out))
    if bad:
        raise SystemExit("REFUSING: these reached the public tree and must not:\n  " +
                         "\n  ".join(str(b) for b in bad))
    print(f"\n{taken} files into {out} ({dropped} left out: builds, images, .rec, .DS_Store)")
    print("not copied at all: rescue/ (M-VAVE's firmware, the flash dumps, the loader blob,\n"
          "                   MvaveFM1Unbricker), sdk/ (JieLi), and the working documents above firmware/")

    if a.init:
        #  THE PUBLIC AUTHOR IS THE ACCOUNT, NOT THE PERSON, and it is set here rather
        #  than copied from this checkout.
        #
        #  The instruction is that the public repository carries no personal
        #  name, and the author is GitHub's noreply address for the account. This matters
        #  because a commit author is permanent: it is in the commit's own hash, so it
        #  cannot be corrected later without rewriting every commit after it, and anyone
        #  who has cloned keeps the old one regardless. The address below is the form
        #  GitHub issues for the account (its numeric id, then the login), which is the
        #  one that still attributes commits to the account on the site while keeping a
        #  real mailbox out of the history.
        #
        #  It is deliberately NOT read from this checkout's .git/config, which carries a
        #  personal name and a real address. That is the right identity for the private
        #  working repository and the wrong one for this.
        who = [("user.name", AUTHOR_NAME), ("user.email", AUTHOR_EMAIL)]
        subprocess.run(["git", "init", "-q", "-b", "main"], cwd=out, check=True)
        for key, v in who:
            subprocess.run(["git", "config", key, v], cwd=out, check=True)
        print(f"author: {AUTHOR_NAME} <{AUTHOR_EMAIL}>")
        for cmd in (["git", "add", "-A"],
                    ["git", "commit", "-q", "-m", "Gongbox: the instrument, and the platform it is built on"]):
            subprocess.run(cmd, cwd=out, check=True)
        n = subprocess.run(["git", "ls-files"], cwd=out, capture_output=True, text=True).stdout.count("\n")
        print(f"git: one commit on main, {n} files. Nothing else is in its history.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
