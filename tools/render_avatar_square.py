"""Render the avatar into a 240x240 viewport.

Narrower frames cost 112 KB instead of 150 KB, which buys two extra poses within
the same flash budget. The art background is white, so the 40 px gaps on either
side of the 320-wide screen are filled by the root object instead.
"""

from __future__ import annotations

import sys
from pathlib import Path

import glfw
import live2d
import numpy as np
from OpenGL import GL
from PIL import Image

MODEL = Path(r"F:\M5Stack\神宫白子\神宫白子模型\面饼0.model3.json")
OUT = Path(r"F:\M5Stack\art\shiroko")
S = 240  # square viewport
SCALE, OX, OY = 3.0, 0.0, -2.00

FRAMES = [
    ("center", {}),
    ("look_left", {"ParamAngleX": -7.0, "ParamAngleZ": -2.5, "ParamBodyAngleX": -5.0, "ParamEyeBallX": -0.7}),
    ("look_right", {"ParamAngleX": 7.0, "ParamAngleZ": 2.5, "ParamBodyAngleX": 5.0, "ParamEyeBallX": 0.7}),
    ("look_low", {"ParamAngleY": -6.0, "ParamEyeBallY": -0.5, "ParamAngleZ": 1.0}),
    ("blink", {"ParamEyeLOpen": 0.0, "ParamEyeROpen": 0.0}),
    ("ear", {"Param46": -1.0}),
    ("sway_left", {"ParamBodyAngleX": -2.5, "ParamAngleZ": -1.2, "ParamAngleX": -1.5}),
    ("sway_right", {"ParamBodyAngleX": 2.5, "ParamAngleZ": 1.2, "ParamAngleX": 1.5}),
]


def make_context():
    glfw.init()
    glfw.window_hint(glfw.VISIBLE, glfw.FALSE)
    win = glfw.create_window(S, S, "probe", None, None)
    glfw.make_context_current(win)
    return win


def main() -> int:
    win = make_context()
    live2d.init()
    live2d.glInit()
    model = live2d.Model()
    model.LoadModelJson(str(MODEL))
    model.Resize(S, S)
    model.SetAutoBreath(False)
    model.SetAutoBlink(False)
    model.SetScaleX(SCALE)
    model.SetScaleY(SCALE)
    model.SetOffsetX(OX)
    model.SetOffsetY(OY)

    images = []
    for index, (name, params) in enumerate(FRAMES):
        GL.glClearColor(0, 0, 0, 0)
        GL.glClear(GL.GL_COLOR_BUFFER_BIT | GL.GL_DEPTH_BUFFER_BIT)
        model.Update()
        for pid, value in params.items():
            model.SetParamById(pid, value)
        model.Draw()
        GL.glFinish()

        data = GL.glReadPixels(0, 0, S, S, GL.GL_RGBA, GL.GL_UNSIGNED_BYTE)
        arr = np.flipud(np.frombuffer(data, dtype=np.uint8).reshape(S, S, 4))
        bg = np.zeros((S, S, 3), dtype=np.uint8)  # black backdrop
        alpha = arr[:, :, 3:4].astype(np.float32) / 255.0
        composed = (arr[:, :, :3].astype(np.float32) * alpha + bg * (1 - alpha)).astype(np.uint8)
        img = Image.fromarray(composed, "RGB")
        img.save(OUT / f"sq_{index}_{name}.png")
        images.append(img)
        print(f"saved sq_{index}_{name}.png")

    sheet = Image.new("RGB", (S * len(images), S), (255, 255, 255))
    for index, img in enumerate(images):
        sheet.paste(img, (S * index, 0))
    sheet.save(OUT / "preview_square.png")
    print("sheet ok")

    live2d.dispose()
    glfw.destroy_window(win)
    glfw.terminate()
    return 0


if __name__ == "__main__":
    sys.exit(main())








