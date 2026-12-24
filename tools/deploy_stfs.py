"""Copies the packages made by make_god.py (default) or make_stfs.py to the console's content folder, replacing
whatever the console has for the same title.   python tools/deploy_stfs.py [god|stfs]"""
import ftplib, pathlib, sys
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import deploy

kind = sys.argv[1] if len(sys.argv) > 1 else "god"
root = deploy.ROOT / "build" / kind
env = deploy.config()
ftp = deploy.connect(env, "dll")


def remove(path):
    """Deletes a folder on the console with everything in it."""
    try:
        names = [n.rstrip("/").split("/")[-1] for n in ftp.nlst(path)]
    except ftplib.all_errors:
        return
    for name in names:
        full = path + "/" + name
        try:
            ftp.cwd(full)           # a folder
            remove(full)
        except ftplib.error_perm:
            ftp.delete(full)
    ftp.rmd(path)


def make(path):
    try:
        ftp.mkd(path)
    except ftplib.error_perm:
        pass


for title_dir in sorted(p for p in root.iterdir() if p.is_dir()):
    base = "/fHdd/Content/0000000000000000/" + title_dir.name
    remove(base)                    # one package per title: an old copy of another type would be listed too
    make(base)
    for f in sorted(title_dir.rglob("*")):
        remote = base + "/" + f.relative_to(title_dir).as_posix()
        if f.is_dir():
            make(remote)
        else:
            with f.open("rb") as fh:
                ftp.storbinary("STOR " + remote, fh)
            print("uploaded", remote, f.stat().st_size)
ftp.quit()
