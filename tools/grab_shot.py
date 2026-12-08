import json, urllib.request
import numpy as np
from PIL import Image

with urllib.request.urlopen("http://192.168.1.100:8099/shot", timeout=25) as r:
    raw = r.read()
    info = json.loads(r.headers.get("X-Shot-Info"))
w, h, stride, cf = info["w"], info["h"], info["stride"], info["cf"]
print("info", info, "bytes", len(raw))
bpp = 4 if len(raw) >= stride * h * 4 else 2
if bpp == 2:
    row = stride // 2
    arr = np.frombuffer(raw[: stride * h], dtype="<u2").reshape(h, row)[:, :w]
    r5 = (((arr >> 11) & 0x1F) * 255 // 31).astype(np.uint8)
    g6 = (((arr >> 5) & 0x3F) * 255 // 63).astype(np.uint8)
    b5 = ((arr & 0x1F) * 255 // 31).astype(np.uint8)
    Image.fromarray(np.dstack([r5, g6, b5]), "RGB").save(r"F:\M5Stack\art\shiroko\shot_now.png")
else:
    row = stride // 4
    arr = np.frombuffer(raw[: stride * h], dtype=np.uint8).reshape(h, row, 4)[:, :w]
    Image.fromarray(arr[:, :, [2, 1, 0]], "RGB").save(r"F:\M5Stack\art\shiroko\shot_now.png")
print("decoded", bpp, "bytes/px")
