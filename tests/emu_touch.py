"""Taps the running emulator over VNC (start it with: pebble install --emulator gabbro --vnc, or emery).
usage: emu_touch.py [--hold SECONDS] X Y [X Y ...]   --hold drags through the points, then waits
   coordinates are watch pixels: 260x260 on gabbro (Round 2), 200x228 on emery (Time 2)"""
import re, socket, struct, subprocess, sys, time
args = subprocess.run(["ps", "-eo", "args"], capture_output=True, text=True).stdout
line = next(l for l in args.splitlines() if "qemu-pebble" in l and re.search("pebble-(gabbro|emery)", l))
W, H = (260, 260) if "pebble-gabbro" in line else (200, 228)
m = re.search(r"-vnc \S*?:(\d+)", line)
if not m: sys.exit("emulator has no VNC display: " + line[-300:])
s = socket.create_connection(("127.0.0.1", 5900 + int(m.group(1)))); s.settimeout(5)
def rd(n):
    b = b""
    while len(b) < n:
        d = s.recv(n - len(b))
        if not d: sys.exit("VNC closed")
        b += d
    return b
rd(12); s.sendall(b"RFB 003.008\n"); types = rd(rd(1)[0])
if 1 not in types: sys.exit("VNC wants a password")
s.sendall(b"\x01"); rd(4); s.sendall(b"\x01")
w, h = struct.unpack(">HH", rd(4)); rd(16); rd(struct.unpack(">I", rd(4))[0])
# SetEncodings: raw, plus pointer-type-change (-257), which makes QEMU use absolute positions.
s.sendall(struct.pack(">BBHii", 2, 0, 2, 0, -257)); time.sleep(0.2)
SX = float(__import__('os').environ.get('SX', w / W))
def point(b, x, y): s.sendall(struct.pack(">BBHH", 5, b, round(x * SX), round(y * h / H)))
hold = float(sys.argv[2]) if sys.argv[1] == "--hold" else 0
v = list(map(int, sys.argv[3 if hold else 1:]))
if hold:
    point(0, v[0], v[1]); time.sleep(0.1)
    for x, y in zip(v[::2], v[1::2]): point(1, x, y); time.sleep(0.2)
    time.sleep(hold); point(0, x, y); time.sleep(0.3); sys.exit()
for x, y in zip(v[::2], v[1::2]):
    point(0, x, y); time.sleep(0.1); point(1, x, y); time.sleep(0.15); point(0, x, y); time.sleep(0.35)
