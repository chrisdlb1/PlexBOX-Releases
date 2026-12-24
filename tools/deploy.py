#!/usr/bin/env python3
"""Puts a built XEX on the console and starts it. Config in .env (not in git).

    python tools/deploy.py check                 is the console there, do the logins work
    python tools/deploy.py deploy <file.xex>     upload, start, show the start of its log
    python tools/deploy.py logs                  print the last run's log
    python tools/deploy.py screenshot            fetch the app's screen into build/screen.png
    python tools/deploy.py press down a          press buttons in the running app

While the app runs, its log file is locked; the live copy comes over the network to tools/net_log.py, which has to be
running (it writes build/net.log).

Two FTP servers on the console: Aurora's (port 21, only while Aurora is on screen, the fast one) and the FTPdll
plugin (port 7564, always on, can also start a XEX with EXEC).
"""
import ftplib, io, pathlib, subprocess, sys, time

ROOT = pathlib.Path(__file__).resolve().parent.parent
NAME = "PlexBOX"  # the XEX and its log, on the console
NET_LOG = ROOT / "build" / "net.log"


def config():
    env = {}
    for line in (ROOT / ".env").read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if line and not line.startswith("#") and "=" in line:
            key, value = line.split("=", 1)
            env[key] = value
    return env


def folder(env, server):
    """'Hdd1:\\Applications\\X' -> '/Hdd1/Applications/X' (Aurora) or '/fHdd/Applications/X' (FTPdll)."""
    drive, _, rest = env["INSTALL_DIR"].partition(":\\")
    if server == "dll":
        drive = {"Hdd1": "fHdd", "Usb0": "fUsb0"}[drive]
    return "/" + drive + "/" + rest.replace("\\", "/")


def connect(env, server):
    """server: 'aurora' or 'dll'."""
    port, user, password = ("FTP_PORT", "FTP_USER", "FTP_PASS") if server == "aurora" else (
        "FTPDLL_PORT", "FTPDLL_USER", "FTPDLL_PASS")
    ftp = ftplib.FTP()
    ftp.connect(env["XBOX_IP"], int(env[port]), timeout=10)
    ftp.login(env[user], env[password])
    ftp.set_pasv(env.get("FTP_MODE", "active") != "active")
    if server == "dll":
        # Two consoles have answered at the same address. The wired one is the browser-test console: it has an
        # Xbox360Browser folder. Never go on talking to it, whatever address was asked for.
        ftp.cwd("/fHdd/Applications")
        if any("Xbox360Browser" in name for name in ftp.nlst()):
            ftp.close()
            raise ftplib.error_perm("WRONG CONSOLE: this one has Xbox360Browser (the browser-test console). Nothing was sent.")
    return ftp


def enter(ftp, path):
    ftp.cwd("/")
    for part in path.strip("/").split("/"):
        try:
            ftp.cwd(part)
        except ftplib.error_perm:
            ftp.mkd(part)
            ftp.cwd(part)


def check(env):
    ok = True
    for server, label in (("aurora", "Aurora FTP (only while Aurora is on screen)"), ("dll", "FTPdll")):
        try:
            connect(env, server).quit()
            print(f"{label}: ok")
        except ftplib.all_errors as error:
            ok = ok and server == "aurora"  # Aurora's is optional
            print(f"{label}: FAILED - {type(error).__name__}: {error}")
    return ok


def aurora_answers(env, seconds):
    end = time.time() + seconds
    while True:
        try:
            connect(env, "aurora").quit()
            return True
        except ftplib.all_errors:
            if time.time() >= end:
                return False
            time.sleep(2)


def back_to_aurora(env):
    """Gets the console back to Aurora without the controller: asks a running PlexBOX to close itself.

    Never cuts it off with EXEC: doing that with the video decoder open froze the console.
    """
    if aurora_answers(env, 0):
        return
    ftp = connect(env, "dll")
    ftp.cwd(folder(env, "dll"))
    ftp.storbinary("STOR quit", io.BytesIO(b"quit"))
    ftp.close()
    if not aurora_answers(env, 40):
        raise ftplib.error_temp("Aurora did not come back after asking the app to close")


def drop(env, name, text):
    """Leaves a file beside the running app: it watches for input, shot and quit."""
    ftp = connect(env, "dll")
    ftp.cwd(folder(env, "dll"))
    ftp.storbinary("STOR " + name, io.BytesIO(text.encode()))
    ftp.quit()


def screenshot(env):
    """Has the running app save its screen, and fetches it into build/screen.png."""
    drop(env, "shot", "shot")
    time.sleep(5)
    ftp = connect(env, "dll")
    ftp.cwd(folder(env, "dll"))
    with open(ROOT / "build" / "screen.bmp", "wb") as out:
        ftp.retrbinary("RETR screen.bmp", out.write)
    ftp.quit()
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", str(ROOT / "build" / "screen.bmp"), "-pix_fmt", "rgb24",
                    str(ROOT / "build" / "screen.png")], check=True)
    print(ROOT / "build" / "screen.png")


def upload(env, xex):
    try:
        server, ftp = "aurora", connect(env, "aurora")
    except ftplib.all_errors:
        server, ftp = "dll", connect(env, "dll")
    enter(ftp, folder(env, server))
    for name, data in ((NAME + ".xex", xex.read_bytes()),
                       ("net_log.txt", f'{env["LOG_HOST"]} 7371\n'.encode()),
                       ("cacert.pem", (ROOT / "assets" / "cacert.pem").read_bytes())):
        ftp.storbinary("STOR " + name, io.BytesIO(data))
        print(f"uploaded {name} ({len(data)} bytes)")
    enter(ftp, folder(env, server) + "/fonts")
    for font in sorted((ROOT / "assets" / "fonts").glob("*.fnt")):
        ftp.storbinary("STOR " + font.name, io.BytesIO(font.read_bytes()))
    print("uploaded the fonts")
    enter(ftp, folder(env, server) + "/sounds")
    for sound in sorted(list((ROOT / "assets" / "sounds").glob("*.wav")) + list((ROOT / "assets" / "sounds").glob("*.xma"))):
        ftp.storbinary("STOR " + sound.name, io.BytesIO(sound.read_bytes()))
    print("uploaded the sounds")
    enter(ftp, folder(env, server) + "/buttons")
    if not (ROOT / "assets" / "buttons" / "a.png").exists():
        import make_buttons
        make_buttons.build()
    for picture in sorted((ROOT / "assets" / "buttons").glob("*.png")):
        ftp.storbinary("STOR " + picture.name, io.BytesIO(picture.read_bytes()))
    print("uploaded the button pictures")
    enter(ftp, folder(env, server) + "/logo")
    for picture in sorted((ROOT / "assets" / "logo").glob("*.png")):
        ftp.storbinary("STOR " + picture.name, io.BytesIO(picture.read_bytes()))
    print("uploaded the logo")
    ftp.quit()


def read_log(env):
    buffer = io.BytesIO()
    try:
        ftp = connect(env, "dll")
        ftp.cwd(folder(env, "dll"))
        ftp.retrbinary(f"RETR {NAME}.log", buffer.write)
        ftp.quit()
    except ftplib.all_errors as error:
        print(f"log not read: {error}", file=sys.stderr)
    # the SDK reserves room for the file, so drop any padding
    return buffer.getvalue().rstrip(b"\0").decode("utf-8", "replace")


def deploy(env, xex):
    try:
        back_to_aurora(env)
        upload(env, xex)
    except ftplib.all_errors as error:
        print(f"UPLOAD FAILED: {error}")
        return False
    seen = len(net_lines())
    ftp = connect(env, "dll")
    ftp.cwd(folder(env, "dll"))
    print(ftp.sendcmd(f"EXEC {NAME}.xex"))
    ftp.close()
    for _ in range(20):
        time.sleep(1)
        new = net_lines()[seen:]
        if any("app: screen" in line for line in new):
            print("\n".join(new))
            return True
    print("NOT CONFIRMED: no first-screen line in 20 s. Is tools/net_log.py running? See: deploy.py logs")
    return False


def net_lines():
    return NET_LOG.read_text(encoding="utf-8", errors="replace").splitlines() if NET_LOG.exists() else []


def main():
    args = sys.argv[1:]
    env = config()
    if args == ["check"]:
        return 0 if check(env) else 1
    if args[:1] == ["deploy"] and len(args) == 2:
        return 0 if deploy(env, pathlib.Path(args[1])) else 1
    if args[:1] == ["press"] and len(args) > 1:
        drop(env, "input", " ".join(args[1:]))
        return 0
    if args == ["screenshot"]:
        screenshot(env)
        return 0
    if args == ["logs"]:
        print(read_log(env) or "\n".join(net_lines()[-40:]) or "no log")
        return 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
