#!/usr/bin/env python3
"""See the screen of a Colibri PC on this computer, live.

    python3 tools/colibri_viewer.py NAME                your name on the PC: it looks for the PC itself
    python3 tools/colibri_viewer.py NAME@ADDRESS        or say where it is, e.g. anna@192.168.1.20
    python3 tools/colibri_viewer.py NAME -p 22 -i ~/.ssh/id_ed25519
    python3 tools/colibri_viewer.py NAME --no-browser   only print the link

On the PC: the app "Streamer" is installed and Settings > Remote Login is on. The person at
the PC is asked every time, and can end it any time. You only watch: no mouse, no keys, no
sound, and nothing is recorded.

How it works: this script signs in with your own "ssh" and starts the Streamer there. What
the Streamer sends (H.264 video, see apps/streamer/stream.h) comes back through that
connection and goes to a page in your browser, which shows it. The page is served to this
computer only (127.0.0.1) and only to who knows the random key in its link. Close the page
and the stream ends. Needs Python 3.9 and nothing else; a browser with WebCodecs
(Safari 16.4, Chrome 94, Firefox 130 or newer).
"""
import argparse, base64, concurrent.futures, hashlib, hmac, http.server, ipaddress, os, queue, re, secrets, shlex, socket, struct, subprocess, sys, threading, time, webbrowser

HELLO = b"COLIBRI-STREAM 1\n"
PROGRAM = "/apps/streamer/Streamer.app"
PACKET_MAX = 16 << 20
SMALLEST = {"s": 0, "v": 6, "m": 4, "i": 3}     # bytes of data in each kind of packet (others are left out)
WAITING = 200           # packets for a page that takes nothing
SILENT = 10             # s without a byte (the PC sends something every second): the connection is gone
NOBODY = 8              # s without a page: the stream ends (a page that is loaded again is back sooner)
GIVE_UP = 300           # s of trying to connect again
GOODBYE = {"refused": "The PC said no, or nobody answered.",
           "ended": "The stream was ended at the PC."}


def packet(kind, data=b""):
    return struct.pack(">IB", len(data) + 1, ord(kind)) + data


def plain(text):
    """Text from the other side, fit for the Terminal: no control characters, not endless."""
    return "".join(c for c in text[:200] if c.isprintable())


class Page:
    """What the browser page gets and says. One page at a time: a newer one takes over."""

    def __init__(self):
        self.lock = threading.Lock()
        self.out = None                 # the open page's queue
        self.state = packet("s", b"connecting")
        self.gone_since = None          # since when no page is open (None: there is one, or there never was)
        self.need_key = True            # this page has no picture yet that stands alone
        self.watching = False           # a page is open, and somebody sees it
        self.say = lambda line: None    # to the PC

    def open(self):
        with self.lock:
            if self.out:
                self.out.put(None)
            mine = self.out = queue.Queue()
            mine.put(self.state)
            self.gone_since, self.need_key = None, True
        self.want("k")
        self.want("g")
        return mine

    def want(self, line):
        if line in "gp":
            self.watching = line == "g"
        self.say(line)

    def close(self, mine):
        with self.lock:
            if self.out is not mine:
                return
            self.out, self.gone_since = None, time.monotonic()
        self.want("p")                  # nobody watches: the PC sends nothing

    def give(self, kind, data):
        stuck = False
        with self.lock:
            if kind == "s":
                self.state = packet(kind, data)
                self.need_key = True
            if kind == "v":
                if self.need_key and not data[4]:
                    return
                self.need_key = False
            if self.out and self.out.qsize() > WAITING:
                while not self.out.empty():         # it takes nothing: from a picture that stands alone on
                    self.out.get_nowait()
                self.out.put(self.state)
                self.need_key = stuck = True
            elif self.out:
                self.out.put(packet(kind, data))
        if stuck:
            self.want("k")

    def drained(self, seconds):
        """Wait until the page has got everything (the last message, before the script ends)."""
        until = time.monotonic() + seconds
        while time.monotonic() < until and self.out and not self.out.empty():
            time.sleep(0.05)
        time.sleep(0.2)


def make_server(page, key):
    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, *args):
            pass

        def answer(self, code, body=b"", kind="text/plain"):
            self.send_response(code)
            self.send_header("Content-Type", kind + "; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.send_header("Referrer-Policy", "no-referrer")
            self.send_header("X-Content-Type-Options", "nosniff")
            self.send_header("Content-Security-Policy", "default-src 'none'; script-src 'unsafe-inline'; "
                             "style-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'")
            self.end_headers()
            self.wfile.write(body)

        def allowed(self, with_key):
            # the right name (another web page cannot point its own name here), and the key from the link
            if self.headers.get("Host") != "127.0.0.1:%d" % self.server.server_port:
                return False
            return not with_key or hmac.compare_digest(self.headers.get("X-Key", "").encode(), key.encode())

        def do_GET(self):
            self.connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            if self.path == "/" and self.allowed(False):
                return self.answer(200, PAGE.encode(), "text/html")
            if self.path != "/stream" or not self.allowed(True):
                return self.answer(403 if self.path == "/stream" else 404)
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            mine = page.open()
            try:
                while True:
                    try:
                        p = mine.get(timeout=2)
                    except queue.Empty:
                        p = packet("n")             # nothing new (and: is the page still there?)
                    if p is None:
                        break
                    self.wfile.write(b"%x\r\n" % len(p) + p + b"\r\n")
                self.wfile.write(b"0\r\n\r\n")
            except OSError:
                pass
            finally:
                page.close(mine)
            self.close_connection = True

        def do_POST(self):
            size = self.headers.get("Content-Length", "")
            if self.path != "/say" or not self.allowed(True) or not size.isdigit() or int(size) > 4000:
                self.close_connection = True
                return self.answer(403)
            for line in self.rfile.read(int(size)).decode("ascii", "replace").split("\n"):
                if re.fullmatch(r"[kpg]|a [0-9]{1,10}", line):
                    page.want(line)
            self.answer(204)

    class Server(http.server.ThreadingHTTPServer):
        daemon_threads = True

        def handle_error(self, request, client_address):
            pass                                    # (a page that was closed in the middle of something)

    return Server(("127.0.0.1", 0), Handler)


class Stream:
    """One connection to the PC: ssh, with the Streamer at its other end."""

    def __init__(self, command, page):
        self.page, self.said, self.last_byte = page, "", time.monotonic()
        self.hello = False
        self.lock = threading.Lock()
        self.p = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        page.say = self.say

    def say(self, line):
        with self.lock:
            try:
                self.p.stdin.write(line.encode() + b"\n")
                self.p.stdin.flush()
            except (OSError, ValueError):
                pass

    def stop(self):
        self.page.say = lambda line: None
        self.p.terminate()

    def read(self, n):
        out = bytearray()
        while len(out) < n:
            part = self.p.stdout.read1(n - len(out))
            if not part:
                raise EOFError
            self.last_byte = time.monotonic()
            out += part
        return bytes(out)

    def watch(self):
        """Every second: a sign of life to the PC; end it when the PC is silent or no page is open."""
        while self.p.poll() is None:
            time.sleep(1)
            self.say(".")
            gone = self.page.gone_since
            if gone and time.monotonic() - gone > NOBODY:
                self.said = "closed"
                self.stop()
            elif self.hello and time.monotonic() - self.last_byte > SILENT:
                self.stop()

    def run(self, on_hello):
        """-> how it ended: refused, ended, closed (the page), error ..., or "" = the connection broke"""
        try:
            if self.read(len(HELLO)) != HELLO:
                self.said = "error This Streamer speaks another language: is this script as new as the app on the PC?"
                raise EOFError
            self.hello = True
            threading.Thread(target=self.watch, daemon=True).start()
            on_hello()
            while True:
                size, kind = struct.unpack(">IB", self.read(5))
                if not 1 <= size <= PACKET_MAX:
                    raise EOFError
                data = self.read(size - 1)
                kind = chr(kind)
                if len(data) < SMALLEST.get(kind, PACKET_MAX):
                    continue
                if kind == "s" and data.split(b" ")[0] in (b"refused", b"ended", b"error"):
                    self.said = plain(data.decode("utf-8", "replace"))
                    break
                self.page.give(kind, data)
        except EOFError:
            pass
        self.stop()
        try:
            self.code = self.p.wait(5)
        except subprocess.TimeoutExpired:
            self.p.kill()
            self.code = self.p.wait()
        return self.said


class Finder:
    """Looks for the PC in this computer's own network, so nobody has to know its address: every
    Colibri with Remote Login on says "Colibri" where others say "OpenSSH". Anyone could say that, so
    the key decides: ssh remembers a new one under a name made of the key itself (the address may be
    another one tomorrow). As soon as a PC is there that this computer knows, no other one is taken; a new
    one is shown with its fingerprint, to compare with what the PC's Settings say."""

    def __init__(self, port, options):
        self.port, self.options = port or 22, options
        self.key = self.last = None                     # the PC that was taken: from then on no other one

    @staticmethod
    def name(key):
        return "colibri-" + hashlib.sha256(base64.b64decode(key)).hexdigest()[:32]

    @staticmethod
    def fingerprint(key):                               # as ssh and the PC's Settings show it
        return "SHA256:" + base64.b64encode(hashlib.sha256(base64.b64decode(key)).digest()).decode().rstrip("=")

    def known(self, key):
        """Did this computer sign in to the PC with this key before? -> the name ssh keeps it under, or None"""
        says = subprocess.run(["ssh", "-G"] + self.options + ["colibri"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True).stdout
        files = re.search(r"^userknownhostsfile (.+)", says, re.M)
        for f in map(os.path.expanduser, shlex.split(files.group(1)) if files else []):
            try:
                with open(f, errors="replace") as lines:
                    for words in map(str.split, lines):                 # (under its address, for example)
                        if words[1:3] == ["ssh-ed25519", key] and words[0][0] not in "#@|":
                            return words[0].split(",")[0]
            except OSError:
                continue
            said = subprocess.run(["ssh-keygen", "-F", self.name(key), "-f", f],        # (Linux often hides the names)
                                  stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True).stdout
            if key in said.split():
                return self.name(key)
        return None

    def places(self):
        """Every address next to ours (at most the 254 around each)."""
        try:
            text = subprocess.run(["ifconfig"], capture_output=True, text=True).stdout
        except OSError:                                 # (a Linux without it)
            text = subprocess.run(["ip", "-4", "addr"], capture_output=True, text=True).stdout
        out = {"127.0.0.1"}                             # (a test PC in QEMU on this computer)
        for a in re.findall(r"inet (?:addr:)?([0-9.]+).*(?:broadcast|Bcast:|brd) ?[0-9.]+", text):
            if ipaddress.ip_address(a).is_private:
                out.update(str(x) for x in ipaddress.ip_network(a + "/24", strict=False).hosts())
                out.discard(a)
        return out

    def ask(self, address):
        """-> (address, key) if a Colibri PC answers there"""
        try:
            with socket.create_connection((address, self.port), timeout=1) as c:
                c.settimeout(2)
                if b"Colibri" not in c.recv(100):
                    return None
        except OSError:
            return None
        said = subprocess.run(["ssh-keyscan", "-T", "5", "-t", "ed25519", "-p", str(self.port), address],
                              stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True).stdout
        key = re.search(r"^[^#].* ssh-ed25519 ([A-Za-z0-9+/]{68})$", said, re.M)
        return (address, key.group(1)) if key else None

    def look(self):
        """-> {key: address} of the PCs that are there"""
        if self.last:                                   # (mostly it is where it was: then nobody else is bothered)
            there = self.ask(self.last)
            if there and there[1] == self.key:
                return {self.key: self.last}
        with concurrent.futures.ThreadPoolExecutor(64) as many:
            found = {key: address for address, key in filter(None, many.map(self.ask, sorted(self.places())))}
        if self.key:
            return {k: a for k, a in found.items() if k == self.key}
        return {k: a for k, a in found.items() if self.known(k)} or found

    def find(self, again):
        """-> (address, the name ssh remembers its key by), or None"""
        wait = 3
        while True:
            found = self.look()
            if found or again:                          # (again: watch_pc counts the tries)
                break
            if wait == 3:
                print("Looking for your Colibri PC. On the PC: Settings > Remote Login is on, and both are in the\n"
                      "same network. (Ctrl+C ends this.)", flush=True)
            time.sleep(wait)
            wait = min(wait + 2, 15)
        if not found:
            return None
        keys = sorted(found, key=lambda k: ipaddress.ip_address(found[k]))
        if len(keys) > 1:
            print("There is more than one Colibri PC:")
            for i, k in enumerate(keys):
                print("  %d   %-15s  %s" % (i + 1, found[k], self.fingerprint(k)))
            n = ""
            while not (n.isdigit() and 1 <= int(n) <= len(keys)):
                n = input("Which one? ").strip()
            keys = [keys[int(n) - 1]]
        key = keys[0]
        known = self.known(key)
        if not self.key:
            print("Found the PC: " + found[key], flush=True)
            if not known:
                print("\nThis computer does NOT KNOW this PC yet. Is it really yours? Its key is\n    %s\n"
                      "and the PC must show the same one in Settings > Remote Login. If not, or if you signed in to your\n"
                      "PC from here before: say no, and never type the code.\n" % self.fingerprint(key), flush=True)
        self.key, self.last = key, found[key]
        return self.last, known or self.name(key)


def ssh_options(args):
    command = ["-p", str(args.port)] if args.port else []
    for flag, values in (("-i", args.identity), ("-o", args.option)):
        for v in values:
            command += [flag, v]
    return command


def ssh_command(args, again, finder):
    """again: nobody is asked for anything any more (a password, a new computer's key)"""
    name = re.sub(r"[^\w .-]", "", socket.gethostname().split(".")[0])[:40] or "another computer"
    command = ["ssh", "-T", "-a", "-x", "-o", "ClearAllForwardings=yes", "-o", "ConnectTimeout=10",
               "-o", "ServerAliveInterval=5", "-o", "ServerAliveCountMax=3"]
    command += ["-o", "BatchMode=yes"] if again else []
    command += ssh_options(args)
    computer = args.computer
    if finder:
        place = finder.find(again)
        if not place:
            return None
        command += ["-o", "HostKeyAlias=" + place[1]]
        computer += "@" + place[0]
    return command + ["--", computer, PROGRAM + " --to " + shlex.quote(name)]


def watch_pc(command, open_page=webbrowser.open):
    """command(again) -> what to start, or None: not now. Returns the exit code."""
    page, key = Page(), secrets.token_urlsafe(24)
    server = make_server(page, key)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    link = "http://127.0.0.1:%d/#%s" % (server.server_port, key)
    shown, broke_at, wait, how = False, None, 1, ""

    def on_hello():
        nonlocal shown, broke_at, wait
        broke_at, wait = None, 1
        if not shown:
            shown = True
            print("Connected. The person at the PC is asked now.\nThe picture: " + link, flush=True)
            open_page(link)
        else:
            print("Connected again: the PC asks again.", flush=True)
            if page.watching:
                page.say("g")

    stream = None
    try:
        while True:
            start = command(shown)                      # None: the PC is not there (yet)
            if start:
                stream = Stream(start, page)
                how = stream.run(on_hello)
            if how:
                break
            if not shown:                               # it never worked: ssh has said why
                if stream.code in (126, 127):
                    print("The Streamer is not installed on that PC (its file is STREAMER.COLIBRI).", file=sys.stderr)
                return 1
            if page.gone_since and time.monotonic() - page.gone_since > NOBODY:
                how = "closed"
                break
            broke_at = broke_at or time.monotonic()
            if time.monotonic() - broke_at > GIVE_UP:
                how = "error The connection is gone."
                break
            page.give("s", b"lost")
            print("The connection broke. Trying again in %d s ..." % wait, flush=True)
            time.sleep(wait)
            wait = min(wait * 2, 10)
    except KeyboardInterrupt:
        how = "closed"
        if stream:
            stream.stop()
    if how == "closed":
        print("Ended.")
        return 0
    kind, _, why = how.partition(" ")
    print(GOODBYE.get(kind, why))
    page.give("s", how.encode())
    page.drained(3)
    return 0 if kind == "ended" else 1


def main():
    a = argparse.ArgumentParser(description="See the screen of a Colibri PC on this computer, live (over ssh).")
    a.add_argument("computer", help="your name on the PC (it is looked for in this network), or NAME@ADDRESS")
    a.add_argument("-p", "--port", type=int, help="the PC's SSH port, if it is not 22")
    a.add_argument("-i", "--identity", action="append", default=[], metavar="FILE", help="sign in with this key (as with ssh)")
    a.add_argument("-o", "--option", action="append", default=[], metavar="OPTION", help="any other option of ssh, e.g. -o UserKnownHostsFile=...")
    a.add_argument("--no-browser", action="store_true", help="do not open the page, only print its link")
    args = a.parse_args()
    if args.computer.startswith("-"):
        a.error("the name comes first: NAME or NAME@ADDRESS")
    finder = None if "@" in args.computer else Finder(args.port, ssh_options(args))
    return watch_pc(lambda again: ssh_command(args, again, finder), (lambda link: None) if args.no_browser else webbrowser.open)


PAGE = r"""<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8"><title>Colibri screen</title>
<meta name="viewport" content="width=device-width">
<style>
  [hidden] { display: none !important }
  html, body { margin: 0; height: 100%; background: #101216; color: #e4e8f0; overflow: hidden;
               font: 15px/1.5 -apple-system, "Segoe UI", Inter, sans-serif }
  #room { position: fixed; inset: 0; display: flex; overflow: auto }
  #screen { position: relative; margin: auto; display: none; line-height: 0; flex: none }
  canvas { display: block; width: 100%; height: 100% }
  #mouse { position: absolute; left: 0; top: 0; display: none; pointer-events: none; transform-origin: 0 0 }
  .still canvas { filter: brightness(.45) }
  #words { position: fixed; inset: 0; display: flex; flex-direction: column; align-items: center; justify-content: center;
           text-align: center; padding: 24px; pointer-events: none }
  #words b { font-size: 24px; font-weight: 600 }
  #words span { color: #a9b1c0; max-width: 34em }
  #bar { position: fixed; left: 50%; bottom: 20px; transform: translateX(-50%); display: flex; gap: 8px; align-items: center;
         padding: 8px 8px 8px 16px; border-radius: 14px; background: #22262ee8; box-shadow: 0 4px 24px #0008;
         font-variant-numeric: tabular-nums; white-space: nowrap; transition: opacity .25s }
  #numbers { color: #a9b1c0; padding-right: 8px }
  button { font: inherit; color: inherit; background: #ffffff1c; border: 0; border-radius: 8px; padding: 4px 12px }
  button:hover { background: #ffffff30 }
  button:focus-visible { outline: 2px solid #4d9fff }
  .quiet #bar { opacity: 0; pointer-events: none }
  .quiet { cursor: none }
  @media (prefers-reduced-motion: reduce) { #bar { transition: none } }
</style></head><body>
<div id="room"><div id="screen"><canvas id="picture"></canvas>
  <svg id="mouse" width="16" height="24" viewBox="0 0 16 24"><path d="M1 1v17l4-4 3 7 3-1.300-3-6.700h6z" fill="#000" stroke="#fff" stroke-width="1.300" stroke-linejoin="round"/></svg></div></div>
<div id="words" role="status"><b id="title">Connecting ...</b><span id="text"></span></div>
<div id="bar"><span id="numbers"></span><button id="size">Actual size</button><button id="full">Full screen</button></div>
<script>
"use strict";
const $ = id => document.getElementById(id), canvas = $("picture"), ctx = canvas.getContext("2d", {alpha: false});
let key = location.hash.slice(1);                       // out of the address, but this tab keeps it (to load again)
if (key) { sessionStorage.setItem("key", key); history.replaceState(null, "", "/"); }
else key = sessionStorage.getItem("key") || "";

// --- what the page says to the PC: one message on its way at a time, only the newest "shown" ---
let words = new Set(), shown = 0, told = 0, talking = false;
async function talk() {
  if (talking) return;
  talking = true;
  try {
    while (words.size || told !== shown) {
      const lines = [...words];
      words.clear();
      if (told !== shown) lines.push("a " + (told = shown));
      await fetch("/say", {method: "POST", headers: {"X-Key": key}, body: lines.join("\n")});
    }
  } catch (e) {}
  talking = false;
}
const say = word => { words.add(word); talk(); };

// --- the picture ---
let decoder = null, wait_key = true, width = 0, height = 0, actual = false, pointer = [-1, -1];
let pictures = 0, bytes = 0, delay = -1, quality = 0, live = false, over = false;
function codec_of(d) {                                   // "avc1.PPCCLL" out of the sequence parameters
  for (let i = 0; i + 7 < d.length; i++)
    if (!d[i] && !d[i + 1] && d[i + 2] === 1 && (d[i + 3] & 31) === 7)
      return "avc1." + [4, 5, 6].map(k => d[i + k].toString(16).padStart(2, "0")).join("");
  return null;
}
function draw(frame) {
  if (canvas.width !== frame.displayWidth || canvas.height !== frame.displayHeight) {
    canvas.width = width = frame.displayWidth;
    canvas.height = height = frame.displayHeight;
    layout();
  }
  ctx.drawImage(frame, 0, 0);
  shown = frame.timestamp / 1000;
  frame.close();
  pictures++;
  if (!live) { live = true; state("on"); }
  talk();
}
function broken() { if (decoder && decoder.state !== "closed") decoder.close(); decoder = null; wait_key = true; say("k"); }
function video(d) {
  const number = new DataView(d.buffer, d.byteOffset).getUint32(0), is_key = d[4] === 1, data = d.subarray(5);
  bytes += d.length;
  if (wait_key && !is_key) return;
  if (!decoder) {
    const codec = codec_of(data);
    if (!codec) return say("k");
    decoder = new VideoDecoder({output: draw, error: broken});
    decoder.configure({codec, optimizeForLatency: true});
  }
  wait_key = false;
  try { decoder.decode(new EncodedVideoChunk({type: is_key ? "key" : "delta", timestamp: number * 1000, data})); }
  catch (e) { broken(); }
}

// --- how it looks ---
const says = {
  connecting: ["Connecting ...", ""],
  asking: ["Waiting for a yes at the PC", "The person there is asked now, and picks the part of the screen."],
  locked: ["The PC is locked", "The picture goes on when somebody signs in there."],
  lost: ["The connection broke", "Trying again. The PC then asks again."],
  refused: ["The PC said no, or nobody answered", "You can close this page."],
  ended: ["The stream was ended at the PC", "You can close this page."],
  closed: ["The stream has ended", "To watch again, start the script again."],
};
function state(s) {
  const word = s.split(" ")[0], t = says[word] || (word === "error" ? [s.slice(6), ""] : ["", ""]);
  over = over || ["refused", "ended", "error", "closed"].includes(word);
  $("title").textContent = t[0];
  $("text").textContent = t[1];
  $("words").hidden = !t[0];
  $("screen").classList.toggle("still", !!t[0]);
  if (word !== "on" && word !== "locked") { live = false; if (decoder) { decoder.close(); decoder = null; } wait_key = true; }
  if (over) { $("bar").hidden = true; $("screen").remove(); document.exitFullscreen?.().catch(() => {}); }     // (the last picture does not stay)
}
function layout() {
  if (!width || over) return;
  const room = $("room"), scale = devicePixelRatio || 1;
  const fit = Math.min(room.clientWidth / width, room.clientHeight / height), f = actual ? 1 / scale : fit;
  $("screen").style.cssText = `display:block;width:${width * f}px;height:${height * f}px`;
  $("mouse").style.display = pointer[0] < 0 ? "none" : "block";
  $("mouse").style.transform = `translate(${pointer[0] * f}px,${pointer[1] * f}px) scale(${Math.max(.6, Math.min(1.5, f * width / 1280))})`;
}
function mouse(d) { const v = new DataView(d.buffer, d.byteOffset); pointer = [v.getInt16(0), v.getInt16(2)]; layout(); }
function size() { actual = !actual; $("size").textContent = actual ? "Fit the window" : "Actual size"; layout(); }
function full() { document.fullscreenElement ? document.exitFullscreen() : document.documentElement.requestFullscreen(); }
$("size").onclick = size;
$("full").onclick = full;
$("room").ondblclick = full;
document.onfullscreenchange = () => { $("full").textContent = document.fullscreenElement ? "Leave full screen" : "Full screen"; };
onkeydown = e => { if (e.metaKey || e.ctrlKey || e.altKey) return; if (e.key === "f") full(); if (e.key === "1") size(); };
onresize = layout;
let quiet = 0;
function stir() { document.body.classList.remove("quiet"); clearTimeout(quiet); quiet = setTimeout(() => { if (live) document.body.classList.add("quiet"); }, 2500); }
onmousemove = stir; stir();
setInterval(() => {
  $("numbers").textContent = live ? `${pictures} pictures/s   ${(bytes * 8 / 1e6).toFixed(1)} Mbit/s` +
    (delay >= 0 ? `   ${delay} ms` : "") + (quality ? `   quality ${quality}` : "") : "";
  pictures = bytes = 0;
}, 1000);
document.onvisibilitychange = () => { if (!over) say(document.hidden ? "p" : "g"); };     // nobody looks: nothing is sent

// --- what comes ---
function take(kind, d) {
  if (kind === "v") video(d);
  else if (kind === "m") mouse(d);
  else if (kind === "i") { delay = new DataView(d.buffer, d.byteOffset).getInt16(1); quality = d[0]; }
  else if (kind === "s") { const s = new TextDecoder().decode(d); if (s.split(" ")[0] !== "on" || live) state(s); }
}
async function run() {
  if (!window.VideoDecoder) return state("error This browser is too old to show the picture: Safari 16.4, Chrome 94 or Firefox 130 can.");
  const r = await fetch("/stream", {headers: {"X-Key": key}});
  if (!r.ok) return state("error This link is not valid any more: start the script again.");
  if (document.hidden) say("p");
  const reader = r.body.getReader();
  let have = new Uint8Array(0);
  for (;;) {
    const {done, value} = await reader.read();
    if (done) break;
    const all = new Uint8Array(have.length + value.length);
    all.set(have); all.set(value, have.length);
    let at = 0;
    while (all.length - at >= 5) {
      const n = new DataView(all.buffer).getUint32(at);
      if (all.length - at < 4 + n) break;
      take(String.fromCharCode(all[at + 4]), all.slice(at + 5, at + 4 + n));
      at += 4 + n;
    }
    have = all.subarray(at);
  }
}
run().catch(() => {}).then(() => { if (!over) state("closed"); });
</script></body></html>
"""


if __name__ == "__main__":
    sys.exit(main())
