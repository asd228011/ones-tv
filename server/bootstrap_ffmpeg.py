"""Fetch a static arm64 ffmpeg into /data/bin the first time only.

apt inside this container proved unreliable and always re-installed on every
recreation; a static binary in the mounted volume fixes both. python is the one
tool guaranteed to exist in this image, and it honours the proxy variables the
container is started with.
"""

import os
import platform
import ssl
import sys
import tarfile
import urllib.request

BIN = "/data/bin"

# The static build is per architecture; this runs on arm64 NAS boxes (most
# consumer NAS) and on x86 servers alike.
MACHINE = platform.machine().lower()
if MACHINE in ("aarch64", "arm64"):
    FLAVOUR = "arm64"
elif MACHINE in ("x86_64", "amd64"):
    FLAVOUR = "amd64"
else:
    print("unsupported architecture:", MACHINE, flush=True)
    sys.exit(1)

BASE = f"https://johnvansickle.com/ffmpeg/releases/ffmpeg-release-{FLAVOUR}-static.tar.xz"
SOURCES = [BASE, BASE.replace("https://", "http://", 1)]


def download(url):
    req = urllib.request.Request(url, headers={"User-Agent": "curl/8"})
    try:
        return urllib.request.urlopen(req, timeout=180).read()
    except ssl.SSLError:
        # No CA bundle in the image: retry over plain HTTP.
        print("TLS failed, retrying over http", flush=True)
        req = urllib.request.Request(url.replace("https://", "http://", 1),
                                     headers={"User-Agent": "curl/8"})
        return urllib.request.urlopen(req, timeout=180).read()


def main():
    target = os.path.join(BIN, "ffmpeg.real")
    if os.path.exists(target) and os.path.getsize(target) > 1000000:
        print("bundle already present", flush=True)
        return 0

    os.makedirs(BIN, exist_ok=True)

    # A binary dropped into the volume by hand (or copied from another NAS) wins:
    # no network needed at all.
    for pre in ("/data/ffmpeg.real", "/data/ffmpeg"):
        if os.path.exists(pre) and os.path.getsize(pre) > 1000000:
            os.replace(pre, target)
            os.chmod(target, 0o755)
            print("using pre-staged binary", pre, flush=True)
            return 0
    last = None
    for url in SOURCES:
        try:
            print("downloading", url, flush=True)
            blob = download(url)
        except Exception as exc:                     # noqa: BLE001 - report and try next
            print("download failed:", type(exc).__name__, exc, flush=True)
            last = exc
            continue
        tmp = "/tmp/ffmpeg-static.tar.xz"
        with open(tmp, "wb") as fh:
            fh.write(blob)
        print("downloaded", len(blob), "bytes", flush=True)
        with tarfile.open(tmp, "r:xz") as tf:
            for member in tf.getmembers():
                name = os.path.basename(member.name)
                if name in ("ffmpeg", "ffprobe") and member.isfile():
                    out = os.path.join(BIN, name + ".real")
                    with tf.extractfile(member) as src, open(out, "wb") as dst:
                        dst.write(src.read())
                    os.chmod(out, 0o755)
                    print("installed", out, flush=True)
        os.remove(tmp)
        return 0 if os.path.exists(target) else 1
    print("all sources failed:", last, flush=True)
    return 1


if __name__ == "__main__":
    sys.exit(main())
