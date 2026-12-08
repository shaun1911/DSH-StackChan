"""Try a few GL context flavours until live2d.glInit() survives."""
import sys
import glfw
import live2d


def attempt(label, major, minor, profile):
    glfw.init()
    glfw.window_hint(glfw.VISIBLE, glfw.FALSE)
    if major:
        glfw.window_hint(glfw.CONTEXT_VERSION_MAJOR, major)
        glfw.window_hint(glfw.CONTEXT_VERSION_MINOR, minor)
    if profile:
        glfw.window_hint(glfw.OPENGL_PROFILE, profile)
    win = glfw.create_window(64, 64, "probe", None, None)
    if not win:
        print(f"{label}: window failed", flush=True)
        glfw.terminate()
        return False
    glfw.make_context_current(win)
    try:
        live2d.init()
        live2d.glInit()
        print(f"{label}: glInit OK", flush=True)
        ok = True
    except Exception as exc:  # noqa: BLE001
        print(f"{label}: glInit raised {exc!r}", flush=True)
        ok = False
    glfw.destroy_window(win)
    glfw.terminate()
    return ok


if __name__ == "__main__":
    variants = [
        ("default", 0, 0, glfw.OPENGL_ANY_PROFILE),
        ("3.3-core", 3, 3, glfw.OPENGL_CORE_PROFILE),
        ("3.3-compat", 3, 3, glfw.OPENGL_COMPAT_PROFILE),
        ("2.1", 2, 1, glfw.OPENGL_ANY_PROFILE),
    ]
    for label, major, minor, profile in variants:
        print(f"--- {label}", flush=True)
        try:
            if attempt(label, major, minor, profile):
                break
        except BaseException as exc:  # noqa: BLE001
            print(f"{label}: crashed {exc!r}", flush=True)
