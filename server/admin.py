"""Small admin page for the TV server container.

The container has no shell access, so this is the only way to see what the
server is doing and to switch transcoding off without recreating anything.
Serves on 8097 and keeps no state beyond two files in /data:

    /data/ffmpeg_enabled   present  -> transcoding allowed
    /data/proto.log        the server's own log
"""

import argparse
import html
import json
import os
import re
import subprocess
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

DATA = "/data"
ENABLE_FLAG = os.path.join(DATA, "ffmpeg_enabled")
FFMPEG_REAL = os.path.join(DATA, "bin", "ffmpeg.real")
LOG_PATH = os.path.join(DATA, "proto.log")
START_LOG = os.path.join(DATA, "start.log")
CHANNELS_PATH = os.path.join(DATA, "channels.txt")
CONFIG_PATH = os.path.join(DATA, "config.json")

CITIES = [
    ("太原", 37.87, 112.55), ("北京", 39.90, 116.41), ("上海", 31.23, 121.47),
    ("广州", 23.13, 113.26), ("深圳", 22.54, 114.06), ("天津", 39.13, 117.20),
    ("重庆", 29.56, 106.55), ("石家庄", 38.04, 114.51), ("呼和浩特", 40.84, 111.75),
    ("沈阳", 41.81, 123.43), ("长春", 43.82, 125.32), ("哈尔滨", 45.80, 126.53),
    ("南京", 32.06, 118.80), ("杭州", 30.27, 120.16), ("合肥", 31.82, 117.23),
    ("福州", 26.07, 119.30), ("南昌", 28.68, 115.86), ("济南", 36.65, 117.12),
    ("郑州", 34.75, 113.63), ("武汉", 30.59, 114.31), ("长沙", 28.23, 112.94),
    ("南宁", 22.82, 108.32), ("海口", 20.04, 110.32), ("成都", 30.57, 104.07),
    ("贵阳", 26.65, 106.63), ("昆明", 25.04, 102.72), ("拉萨", 29.65, 91.14),
    ("西安", 34.34, 108.94), ("兰州", 36.06, 103.83), ("西宁", 36.62, 101.78),
    ("银川", 38.49, 106.23), ("乌鲁木齐", 43.83, 87.62), ("香港", 22.32, 114.17),
    ("台北", 25.03, 121.57),
]

def current_location():
    try:
        with open(CONFIG_PATH, encoding="utf-8") as fh:
            data = json.load(fh)
        return (str(data.get("wx_city", "")), float(data["wx_lat"]), float(data["wx_lon"]))
    except (OSError, KeyError, ValueError, TypeError):
        return ("", None, None)


STARTED = time.time()


def read_file(path, limit=8192):
    try:
        with open(path, "r", encoding="utf-8", errors="replace") as fh:
            return fh.read(limit)
    except OSError:
        return ""


def proc_cmdlines():
    """Every running process' command line, without needing ps installed."""
    out = []
    for pid in os.listdir("/proc"):
        if not pid.isdigit():
            continue
        try:
            with open(f"/proc/{pid}/cmdline", "rb") as fh:
                raw = fh.read().replace(b"\x00", b" ").decode("utf-8", "replace").strip()
        except OSError:
            continue
        if raw:
            out.append((int(pid), raw))
    return out


def transcoders():
    return [(pid, cmd) for pid, cmd in proc_cmdlines() if "ffmpeg.real" in cmd]


def server_alive():
    return any("server.tv_server" in cmd for _, cmd in proc_cmdlines())


def ffmpeg_version():
    if not os.path.exists(FFMPEG_REAL):
        return "not installed"
    try:
        res = subprocess.run([FFMPEG_REAL, "-hide_banner", "-version"],
                             capture_output=True, text=True, timeout=10)
        return (res.stdout or res.stderr).splitlines()[0] if (res.stdout or res.stderr) else "?"
    except (OSError, subprocess.SubprocessError) as exc:
        return f"error: {exc}"


def disk_free(path):
    try:
        st = os.statvfs(path)
        return st.f_bavail * st.f_frsize
    except OSError:
        return 0


def mem_used_kb():
    info = read_file("/proc/meminfo")
    total = re.search(r"MemTotal:\s+(\d+)", info)
    avail = re.search(r"MemAvailable:\s+(\d+)", info)
    if not total:
        return 0, 0
    t = int(total.group(1))
    a = int(avail.group(1)) if avail else 0
    return t, t - a


def last_session(log_text):
    for line in reversed(log_text.splitlines()):
        if "session=" in line:
            return line[:180]
    return "(no session yet)"


def log_tail(lines=40):
    text = read_file(LOG_PATH, limit=200000)
    return "\n".join(text.splitlines()[-lines:])


def human(nbytes):
    for unit in ("B", "KB", "MB", "GB"):
        if nbytes < 1024 or unit == "GB":
            return f"{nbytes:.1f} {unit}"
        nbytes /= 1024
    return f"{nbytes:.1f} GB"


def snapshot():
    enabled = os.path.exists(ENABLE_FLAG)
    total_kb, used_kb = mem_used_kb()
    tr = transcoders()
    return {
        "uptime_s": int(time.time() - STARTED),
        "server_alive": server_alive(),
        "ffmpeg_enabled": enabled,
        "ffmpeg_version": ffmpeg_version(),
        "transcoders": len(tr),
        "last_session": last_session(read_file(LOG_PATH, limit=200000)),
        "mem_used": human(used_kb * 1024),
        "mem_total": human(total_kb * 1024),
        "disk_free": human(disk_free(DATA)),
    }


def validate_channels(text):
    """Mirrors the server's rules so a bad edit is refused here, not at boot."""
    problems = []
    ids = set()
    for number, raw in enumerate(text.splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = [p.strip() for p in line.split("|")]
        if len(parts) < 3:
            problems.append(f"第 {number} 行：需要 id | 名称 | 地址")
            continue
        key, label, url = parts[0], parts[1], parts[2]
        if not key.isascii() or not key or any(not (32 <= ord(c) < 127) for c in key):
            problems.append(f"第 {number} 行：id 必须是可见 ASCII（{key!r}）")
        if key in ids:
            problems.append(f"第 {number} 行：id 重复（{key}）")
        ids.add(key)
        bare = url[len("audio:"):] if url.startswith("audio:") else url
        if not bare.startswith(("http://", "https://")):
            problems.append(f"第 {number} 行：地址必须以 http:// 或 https:// 开头")
    return problems


CHANNELS_PAGE = """<!doctype html>
<html><head><meta charset="utf-8"><title>频道表</title>
<meta name="viewport" content="width=device-width,initial-scale=1">
<style>
body{{font-family:system-ui,sans-serif;margin:16px;background:#111;color:#eee}}
textarea{{width:100%;max-width:900px;height:420px;background:#000;color:#9c9;
         font-family:ui-monospace,monospace;font-size:13px;padding:10px;border-radius:6px}}
button{{font-size:15px;padding:8px 14px;border:0;border-radius:6px;background:#2d7d46;
        color:#fff;cursor:pointer;margin-top:8px}}
.err{{background:#4a1f1f;padding:10px;border-radius:6px;color:#ffb4b4;max-width:900px}}
.ok{{background:#1f4a2a;padding:10px;border-radius:6px;color:#b4ffc4;max-width:900px}}
a{{color:#8ab4f8}}
</style></head><body>
<h1>频道表</h1>
<p>{message}</p>
<form method="post" action="/channels">
<textarea name="text" spellcheck="false">{content}</textarea>
<div><button type="submit">保存</button> <a href="/">返回</a></div>
</form>
<p style="color:#888;font-size:13px">
每行格式：<code>id | 显示名 | 地址 | User-Agent（可选）</code><br>
id 以 <code>r_</code> 开头 = 广播分类；地址前加 <code>audio:</code> = 纯音频。
保存后，设备下次连接或换台时生效，正在播放的会话不受影响。
</p>
</body></html>
"""

REGION_PAGE = """<!doctype html>
<html><head><meta charset="utf-8"><title>天气地区</title>
<meta name="viewport" content="width=device-width,initial-scale=1">
<style>
body{{font-family:system-ui,sans-serif;margin:16px;background:#111;color:#eee}}
select,input{{font-size:16px;padding:8px;margin:4px 0;background:#000;color:#eee;
            border:1px solid #444;border-radius:6px}}
button{{font-size:15px;padding:8px 14px;border:0;border-radius:6px;background:#2d7d46;
        color:#fff;cursor:pointer;margin-top:8px}}
a{{color:#8ab4f8}} .ok{{background:#1f4a2a;padding:10px;border-radius:6px;color:#b4ffc4}}
</style></head><body>
<h1>天气地区</h1>
<p>{message}</p>
<form method="post" action="/region">
  <div><select name="city"><option value="">— 选择城市 —</option>{options}</select></div>
  <div>或手动填写：<input name="lat" placeholder="纬度" size="10">
       <input name="lon" placeholder="经度" size="10">
       <input name="label" placeholder="显示名" size="10"></div>
  <div><button type="submit">保存</button> <a href="/">返回</a></div>
</form>
<p style="color:#888;font-size:13px">当前：<b>{current}</b><br>
保存后，设备下次连接或换台时生效（天气约 10 分钟刷新一次）。</p>
</body></html>
"""

PAGE = """<!doctype html>
<html><head><meta charset="utf-8"><title>OneS TV server</title>
<meta name="viewport" content="width=device-width,initial-scale=1">
<style>
body{{font-family:system-ui,sans-serif;margin:16px;background:#111;color:#eee}}
h1{{font-size:20px;margin:0 0 12px}}
table{{border-collapse:collapse;width:100%;max-width:720px}}
td{{padding:6px 8px;border-bottom:1px solid #333;vertical-align:top}}
td.k{{color:#8ab4f8;width:180px}}
button{{font-size:15px;padding:8px 14px;margin:4px 8px 4px 0;border:0;border-radius:6px;
       background:#2d7d46;color:#fff;cursor:pointer}}
button.off{{background:#8b2c2c}}
pre{{background:#000;color:#9c9;padding:10px;overflow:auto;max-height:320px;
     font-size:12px;border-radius:6px}}
.ok{{color:#4caf50}} .bad{{color:#e57373}}
</style></head><body>
<h1>OneS TV server</h1>
<table>
<tr><td class="k">TV server</td><td>{server}</td></tr>
<tr><td class="k">Transcoding (ffmpeg)</td><td>{ffstate}</td></tr>
<tr><td class="k">Active transcoders</td><td>{transcoders}</td></tr>
<tr><td class="k">ffmpeg</td><td>{version}</td></tr>
<tr><td class="k">Last session</td><td><code>{session}</code></td></tr>
<tr><td class="k">Memory</td><td>{mem_used} / {mem_total}</td></tr>
<tr><td class="k">Free space (/data)</td><td>{disk}</td></tr>
<tr><td class="k">Page uptime</td><td>{uptime}</td></tr>
</table>
<p>
<form method="post" action="/toggle" style="display:inline">
  <button class="{btnclass}" type="submit">{btntext}</button>
</form>
<form method="post" action="/kill" style="display:inline">
  <button class="off" type="submit">断开当前转码</button>
</form>
<button onclick="location.reload()">刷新</button>
<a href="/channels" style="margin-left:12px;color:#8ab4f8">编辑频道表</a>
<a href="/region" style="margin-left:12px;color:#8ab4f8">天气地区</a>
</p>
<p style="color:#888;font-size:13px">
开关说明：关闭后，服务器仍会尝试启动转码，但 ffmpeg 会立即退出，
设备显示无信号；重新打开后设备会自动恢复（无需重启设备）。
</p>
<h3>启动日志</h3><pre>{startlog}</pre>
<h3>服务器日志（末尾）</h3><pre>{log}</pre>
<script>setTimeout(()=>location.reload(), 5000)</script>
</body></html>
"""


class Handler(BaseHTTPRequestHandler):
    server_version = "OneSAdmin/1.0"

    def log_message(self, fmt, *args):   # keep the container log quiet
        return

    def _send(self, code, body, ctype="text/html; charset=utf-8"):
        data = body.encode("utf-8") if isinstance(body, str) else body
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        path = urlparse(self.path).path
        if path == "/api/status":
            self._send(200, json.dumps(snapshot()), "application/json")
            return
        if path == "/region":
            city, lat, lon = current_location()
            current = f"{city} ({lat}, {lon})" if lat is not None else "未设置（设备用固件默认值）"
            saved = "saved=1" in self.path
            msg = '<span class="ok">已保存，设备下次连接或换台时生效。</span>' if saved else ""
            options = "".join(
                f'<option value="{n}"{" selected" if n == city else ""}>{n}</option>'
                for n, _, _ in CITIES)
            self._send(200, REGION_PAGE.format(message=msg, options=options,
                                               current=html.escape(current)))
            return
        if path == "/channels":
            saved = "saved=1" in self.path
            msg = '<span class="ok">已保存，设备下次连接或换台时生效。</span>' if saved else ""
            self._send(200, CHANNELS_PAGE.format(
                message=msg, content=html.escape(read_file(CHANNELS_PATH, limit=1000000))))
            return
        if path != "/":
            self._send(404, "not found")
            return
        s = snapshot()
        page = PAGE.format(
            server='<span class="ok">running</span>' if s["server_alive"]
                   else '<span class="bad">not running</span>',
            ffstate='<span class="ok">enabled</span>' if s["ffmpeg_enabled"]
                    else '<span class="bad">disabled</span>',
            transcoders=s["transcoders"],
            version=html.escape(s["ffmpeg_version"]),
            session=html.escape(s["last_session"]),
            mem_used=s["mem_used"], mem_total=s["mem_total"],
            disk=s["disk_free"],
            uptime=f'{s["uptime_s"] // 3600}h {s["uptime_s"] % 3600 // 60}m',
            btnclass="off" if s["ffmpeg_enabled"] else "",
            btntext="关闭 ffmpeg 转码" if s["ffmpeg_enabled"] else "启用 ffmpeg 转码",
            log=html.escape(log_tail()),
            startlog=html.escape(read_file(START_LOG, limit=200000).splitlines().__str__()[-4000:] if False else "\n".join(read_file(START_LOG, limit=200000).splitlines()[-30:])),
        )
        self._send(200, page)

    def do_POST(self):
        path = urlparse(self.path).path
        length = int(self.headers.get("Content-Length") or 0)
        if path == "/region":
            from urllib.parse import parse_qs as _pq
            body = self.rfile.read(length) if length else b''
            form = _pq(body.decode("utf-8", "replace")) if length else {}
            name = (form.get("city", [""])[0] or form.get("label", [""])[0]).strip()
            lat = form.get("lat", [""])[0].strip()
            lon = form.get("lon", [""])[0].strip()
            if name and not (lat and lon):
                for cname, clat, clon in CITIES:
                    if cname == name:
                        lat, lon = str(clat), str(clon)
                        break
            try:
                flat, flon = float(lat), float(lon)
                if not (-90 <= flat <= 90 and -180 <= flon <= 180):
                    raise ValueError
            except ValueError:
                self._send(400, "经纬度无效")
                return
            try:
                with open(CONFIG_PATH, "w", encoding="utf-8") as fh:
                    json.dump({"wx_city": name or "custom", "wx_lat": flat, "wx_lon": flon}, fh)
            except OSError as exc:
                self._send(500, f"写入失败：{exc}")
                return
            self.send_response(303)
            self.send_header("Location", "/region?saved=1")
            self.end_headers()
            return
        if path == "/channels":
            body = self.rfile.read(length).decode("utf-8", "replace") if length else ""
            from urllib.parse import parse_qs as _pq
            text = _pq(body).get("text", [""])[0]
            problems = validate_channels(text)
            if problems:
                page = CHANNELS_PAGE.format(
                    message='<div class="err">未保存：<br>' + "<br>".join(html.escape(x) for x in problems) + "</div>",
                    content=html.escape(text))
                self._send(200, page)
                return
            try:
                with open(CHANNELS_PATH + ".bak", "w", encoding="utf-8") as fh:
                    fh.write(read_file(CHANNELS_PATH, limit=1000000))
                with open(CHANNELS_PATH, "w", encoding="utf-8") as fh:
                    fh.write(text)
            except OSError as exc:
                self._send(500, f"写入失败：{exc}")
                return
            self.send_response(303)
            self.send_header("Location", "/channels?saved=1")
            self.end_headers()
            return
        if path == "/toggle":
            if os.path.exists(ENABLE_FLAG):
                os.remove(ENABLE_FLAG)
            else:
                open(ENABLE_FLAG, "w").close()
        elif path == "/kill":
            for pid, _ in transcoders():
                try:
                    os.kill(pid, 15)
                except OSError:
                    pass
        self.send_response(303)
        self.send_header("Location", "/")
        self.end_headers()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8097)
    args = ap.parse_args()
    ThreadingHTTPServer(("0.0.0.0", args.port), Handler).serve_forever()


if __name__ == "__main__":
    main()
