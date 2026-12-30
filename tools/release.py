#!/usr/bin/env python3
"""Makes what goes into the public PlexBOX-Releases repository. Nothing is uploaded or sent to a console.

    python tools/release.py <version> <source folder>    build/release/PlexBOX-<version>.zip and a copy of the source

The zip is what Open Bay installs from, and what the Xbox 360 Dashboard updates an existing install from, so it must
start in an empty folder: the program, the root certificates, our logo, the icon sheet (Material Icons) and the text
sheets (Google Sans). No sounds or button pictures: those are Microsoft's. The source copy is everything the program is built from, without this project's notes and mock-ups.
Build first (tools/build.ps1).
"""
import pathlib, re, shutil, subprocess, sys, zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
SOURCE = ["src", "third_party", "tools", "assets/cacert.pem", "assets/logo", "assets/icon.png", "assets/fonts",
          "LICENSE", "README.md", "THIRD_PARTY.md", "CHANGELOG.md"]
PACKAGE = ["cacert.pem", "logo/mark.png", "logo/wordmark.png", "logo/wordmark_large.png", "fonts/icons40.fnt",
           "fonts/GoogleSans-OFL.txt"] + [f"fonts/{name}.fnt" for name in
           "regular24 regular28 semi30 semi36 semi48 semi64 bold96 bold150".split()]
SKIP = {".git", "__pycache__", "vectors", "god_header_template.bin"}  # vectors: minimp3's test sounds
NOTE = """
## This copy

The source of the released program. The project's notes and mock-ups, and everything made from Microsoft's sounds
and artwork, are not in it.
"""


def private():
    """What must not appear in anything published: this PC's user, mail, and the logins and addresses in .env."""
    words = [rb"[\\/]+" + re.escape(pathlib.Path.home().name.encode()) + rb"(?![a-z])"]
    env = ROOT / ".env"
    for line in env.read_text().splitlines() if env.exists() else []:
        key, _, value = line.partition("=")
        value = value.strip().strip("\"'")
        # short or stock values (xbox, 21) are everywhere and give nothing away
        if len(value) >= 6 and key.strip() in ("XBOX_IP", "LOG_HOST", "FTP_USER", "FTP_PASS"):
            words.append(re.escape(value.encode()))
    return re.compile(b"|".join(words), re.IGNORECASE)


def main():
    version, out = sys.argv[1], pathlib.Path(sys.argv[2])
    if out.exists():
        sys.exit(f"{out} is already there")
    for item in SOURCE:
        source = ROOT / item
        if source.is_dir():
            shutil.copytree(source, out / item, ignore=lambda folder, names: [n for n in names if n in SKIP])
        else:
            (out / item).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, out / item)
    with open(out / "README.md", "a", encoding="utf-8") as readme:
        readme.write(NOTE)

    xex = ROOT / "build" / "PlexBOX.xex"
    files = {"PlexBOX.xex": xex.read_bytes(), "version.txt": version.encode()}
    for name in PACKAGE:
        files[name] = (ROOT / "assets" / name).read_bytes()
    for name in ("LICENSE", "THIRD_PARTY.md"):
        files[name] = (ROOT / name).read_bytes()

    pattern = private()
    checked = {str(p.relative_to(out)): p.read_bytes() for p in out.rglob("*") if p.is_file()}
    checked.update(files)
    checked["the program before packing"] = (ROOT / "build" / "xbox" / "PlexBOX.exe").read_bytes()
    bad = [n for n, d in checked.items() if pattern.search(d) or pattern.search(d.replace(b"\0", b"")) or
           (not n.startswith("third_party") and b"@gmail.com" in d and n != "tools\\release.py")]  # theirs may name authors
    if files["PlexBOX.xex"][:4] != b"XEX2" or bad:
        shutil.rmtree(out)
        sys.exit(f"not packed: private text in {', '.join(bad[:10])}" if bad else "not packed: bad program")

    release = ROOT / "build" / "release"
    release.mkdir(parents=True, exist_ok=True)
    target = release / f"PlexBOX-{version}.zip"
    with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in files.items():
            z.writestr(name, data)
    print(target, target.stat().st_size, "bytes,", len(files), "files; source:", len(checked) - len(files) - 1, "files")


if __name__ == "__main__":
    main()
