"""Offline Live2D renderer for the Shiroko model (live2d-py + OpenGL).

Renders the model into an offscreen framebuffer and saves PNG frames. Used to
bake the full-body screensaver poses, because the ESP32 has no Cubism runtime.

    python render_live2d.py --out test.png --pose neutral
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

import glfw
import live2d
import numpy as np
from OpenGL import GL
from PIL import Image

MODEL = Path(r"F:\M5Stack\神宫白子\神宫白子模型\面饼0.model3.json")

W, H = 320, 240


def log(msg: str) -> None:
    print(f"[render] {msg}", flush=True)


def make_context(width: int, height: int):
    if not glfw.init():
        raise SystemExit("glfw.init failed")
    glfw.window_hint(glfw.VISIBLE, glfw.FALSE)
    # Default (compatibility) context: Cubism 5 glInit crashes on a 3.3 core profile.
    win = glfw.create_window(width, height, "offscreen", None, None)
    if not win:
        raise SystemExit("window creation failed")
    glfw.make_context_current(win)
    return win


def grab(width: int, height: int) -> Image.Image:
    GL.glFinish()
    data = GL.glReadPixels(0, 0, width, height, GL.GL_RGBA, GL.GL_UNSIGNED_BYTE)
    arr = np.frombuffer(data, dtype=np.uint8).reshape(height, width, 4)
    arr = np.flipud(arr)
    img = Image.fromarray(arr, "RGBA")
    # Cubism renders premultiplied alpha; un-premultiply for a clean composite.
    a = arr[:, :, 3:4].astype(np.float32) / 255.0
    rgb = np.where(a > 0.004, arr[:, :, :3].astype(np.float32) / np.maximum(a, 1e-4), 0)
    rgb = np.clip(rgb, 0, 255).astype(np.uint8)
    return Image.fromarray(np.dstack([rgb, arr[:, :, 3]]), "RGBA")


POSES = {
    # name: {param id: value}
    "neutral": {"ParamAngleX": 0, "ParamAngleY": 0, "ParamAngleZ": 3, "ParamEyeLOpen": 1, "ParamEyeROpen": 1},
    "sleepy": {"ParamAngleX": -8, "ParamAngleY": 4, "ParamAngleZ": 8, "ParamEyeLOpen": 0.3, "ParamEyeROpen": 0.3},
    "closed": {"ParamAngleX": -5, "ParamAngleY": 6, "ParamAngleZ": 10, "ParamEyeLOpen": 0.0, "ParamEyeROpen": 0.0},
    "wave": {"ParamAngleX": 10, "ParamAngleY": 0, "ParamAngleZ": -4, "ParamEyeLOpen": 0.8, "ParamEyeROpen": 0.8},
}


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", default=r"F:\M5Stack\art\shiroko\live2d_test.png")
    parser.add_argument("--pose", default="neutral")
    parser.add_argument("--bg", default="none", choices=["none", "night"])
    parser.add_argument("--scale", type=float, default=1.0)
    parser.add_argument("--ox", type=float, default=0.0)
    parser.add_argument("--oy", type=float, default=0.0)
    args = parser.parse_args()

    win = make_context(W, H)
    log("context ok")

    live2d.init()
    log("live2d.init ok")
    live2d.glInit()
    log("glInit ok")

    model = live2d.Model()
    model.LoadModelJson(str(MODEL))
    log("model loaded")
    log(f"canvas {model.GetCanvasSize()} px {model.GetCanvasSizePixel()} ppu {model.GetPixelsPerUnit()}")

    model.Resize(W, H)
    log("resized")
    model.SetAutoBreath(False)
    model.SetAutoBlink(False)
    model.SetScaleY(args.scale)
    model.SetScaleX(args.scale)
    model.SetOffsetX(args.ox)
    model.SetOffsetY(args.oy)

    for param, value in POSES.get(args.pose, {}).items():
        try:
            model.SetParamById(param, value)
        except Exception as exc:  # noqa: BLE001
            log(f"param {param} failed: {exc!r}")
    log(f"pose {args.pose} applied")

    GL.glClearColor(0, 0, 0, 0)
    GL.glClear(GL.GL_COLOR_BUFFER_BIT | GL.GL_DEPTH_BUFFER_BIT)
    model.Update()
    model.Draw()
    log("drawn")

    img = grab(W, H)
    if args.bg == "night":
        # Night-sky backdrop for the screensaver: soft vertical gradient plus a
        # vignette, so the bright character reads as lit by the screen.
        bg = np.zeros((H, W, 3), dtype=np.uint8)
        for y in range(H):
            t = y / (H - 1)
            bg[y, :, :] = (int(14 + 12 * t), int(20 + 16 * t), int(32 + 24 * t))
        yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)
        r = np.sqrt(((xx - W / 2) / (W / 2)) ** 2 + ((yy - H * 0.55) / (H / 2)) ** 2)
        vig = np.clip(1.08 - 0.45 * r, 0, 1)[:, :, None]
        bg = np.clip(bg * vig, 0, 255).astype(np.uint8)
        base = Image.fromarray(bg, "RGB").convert("RGBA")
        img = Image.alpha_composite(base, img).convert("RGB")
    out = Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    img.save(out)
    log(f"saved {out} ({img.size})")

    live2d.dispose()
    glfw.destroy_window(win)
    glfw.terminate()
    return 0


if __name__ == "__main__":
    sys.exit(main())


