# 默认角色：神宫白子

> **本文按时间线记录了多轮改版**：中间出现的 5 帧、缩放呼吸、`oy -1.60 / -1.72` 都是历史方案。
> 当前实现以文末《当前取景（以此为准）》和《8 帧 + 240 宽画幅》两节为准。

StackChan 的默认脸现在是「神宫白子」：屏幕上是她的立绘，DSH 说的话以气泡形式浮在画面下方。

## 资产生成链路

```
神宫白子/神宫白子模型/72d86db84cfa9730b894c241fd24c0db.png   (1496x1585 立绘)
        │  tools/make_shiroko_frames.py        裁剪 4:3 脸部 → 320x240
        ▼
art/shiroko/shiroko_open.png
        │  tools/png_to_lvgl_rgb565.py        打包成 LVGL RGB565 描述符
        ▼
firmware/main/apps/app_dsh/shiroko_frame.h   (150 KiB 像素，放 flash)
```

重新生成：

```powershell
python F:\M5Stack\tools\make_shiroko_frames.py
python F:\M5Stack\tools\png_to_lvgl_rgb565.py `
  F:\M5Stack\art\shiroko\shiroko_open.png `
  F:\M5Stack\stackchan\firmware\main\apps\app_dsh\shiroko_frame.h `
  shiroko_frame
```

裁剪窗口在 `make_shiroko_frames.py` 里：源图 `(58,550)-(1438,1585)`（1380x1035 → 4:3），
窗口底边贴住立绘底边，所以下巴、蓝色蝴蝶结和两侧肩膀都在画面里。
想再缩放就改这 4 个数（`left, top, right, bottom`）：窗口越大角色越小。

## 为什么是烘焙单帧而不是 Live2D

模型是 Cubism 3（`.moc3` + 4096 贴图 + physics），ESP32-S3 上没有可用的 Cubism 渲染器；
离线渲染需要 Cubism Native SDK + OpenGL 上下文，在这台无显示环境的 PC 上跑不起来（试过 live2d-py，进程直接崩）。
所以画面只有一帧，**"活"的感觉靠程序化微动 + 舵机 + 灯带 + 气泡**来演。

## 现在的动态：方向姿态 + 滑动转向（2026-12-08 二次改版）

上一版只有"脸在动"（眨眼/瞟眼/耳朵），但 Live2D 跟鼠标时的丰富度来自**头带着身体一起转**。
所以帧换成了方向姿态（`ParamAngleX` + `ParamAngleZ` + `ParamBodyAngleX` + `ParamEyeBallX` 一起给）：

| 帧 | 内容 | 关键参数 |
|---|---|---|
| 0 | 正视 | — |
| 1 | **看左边**（头+身体转） | AngleX -7, AngleZ -2.5, BodyAngleX -5, EyeBallX -0.7 |
| 2 | **看右边** | 镜像 |
| 3 | **略微低头** | AngleY -6, EyeBallY -0.5 |
| 4 | 眨眼 | EyeLOpen/ROpen = 0 |
| 5 | 耳朵抖一下 | Param46 = -1 |
| 6 / 7 | 身体轻晃 | BodyAngleX ±2.5, AngleZ ∓1.2 |

时序：

- 1 px 上下浮动（6.5 s 周期，屏保 9.5 s）——不缩放，不晕
- 每 3.5–8 秒随机选一个方向看，保持 1.4–2.6 秒再回正视（屏保时 9–18 秒）
- 眨眼每 2.6–5.2 秒一次（170 ms），耳朵每 6–11 秒一次（300 ms），**只在正视时**触发
- 换姿态时先横向滑 8 px、中点换图、再滑回（6 步 ≈ 400 ms）

### 为什么不是交叉淡入

先试过双图层 alpha 淡入淡出：**硬边动漫图会出重影**（两张脸叠在半透明里），像残影。
改成滑动之后没有重影，观感变成"转头"，代价只是切换瞬间多两次重绘。

### 取景

`scale 3.0 / ox -0.05 / oy -1.60` —— 整头 + 双猫耳露出，角色比上一版**下移**了一点。

**不再做连续缩放呼吸**。旧的 `0.97 ↔ 1.03` 缩放循环在 2.4" 屏上读起来像晕船，
而且头顶耳朵被裁掉了。现在：

| 帧 | 内容 | 参数 |
|---|---|---|
| 0 | 基底（正视） | 无 |
| 1 | 眨眼 | `ParamEyeLOpen/ROpen = 0` |
| 2 | 瞟一眼 | `ParamEyeBallX = -0.9`, `ParamEyeBallY = 0.2` |
| 3 | 耳朵抖一下 | `Param46 = -1` |
| 4 | 耳朵回位 | `Param46 = +1` |

调度（`shiroko_avatar.cpp::update()`）：

- 基底常驻，只有 **1 px 上下浮动**（周期 6.5 s，屏保时 9.5 s）——不缩放，不晕
- 每 3–6 秒随机来一次微动作（屏保时 7–14 秒）：眨眼 170 ms、瞟眼 650 ms、耳朵 320 ms
- 帧率仍是 ~15 fps，换帧只是一次指针交换

取景：`scale 3.0 / ox -0.05 / oy -1.72` —— 整个头 + 两只猫耳都完整露出，取代过去贴脸的裁切。

### 关键坑：参数顺序

live2d-py 里 **`Update()` 会把手设参数覆盖掉**，所以必须：

```
model.Update()          // 先推进动作/物理
model.SetParamById(...) // 再设参数
model.Draw()            // 最后画
```

顺序反了的表现是"每帧看起来都一模一样"，我因此白烧了一轮固件——`tools/render_avatar_frames.py` 里已按正确顺序写死。

## 呼吸微动（历史：旧的连续缩放方案）

单帧立绘也能"活"起来：`ShirokoAvatar::update()` 每 45 ms（约 22 fps）用一条 4.2 秒的正弦波驱动三件事：

| 通道 | 幅度 | 作用 |
|---|---|---|
| 垂直位移 `dy` | ±2 px | 呼吸起伏（主视觉） |
| 水平位移 `dx` | ±2 px，周期 8.4 s | 轻微重心摆动 |
| **缩放呼吸** | **5 帧预烘焙**（0.97 / 0.985 / 1.00 / 1.015 / 1.03），按正弦连续映射换图 | 胸腔起伏，比 3 帧平滑 |

**为什么缩放要用 3 张图而不是 `lv_image_set_scale`**：对 320x240 RGB565 做软件变换，S3 上一帧几十毫秒，
15fps 就把渲染线程吃满（实测表现为"画面定格、触摸无响应"）。换图只换指针，零成本。
代价是 flash：5 帧 = 750 KB（当前固件 4.59 MB / 分区 6.19 MB，余 23%）。


要点：`scale` 始终 ≥ 1.0（262/256），所以边角永远填满，浮动不会露背景；
缩放/位移都走 LVGL 的图像变换，不额外占 flash。

调参在 `firmware/main/apps/app_dsh/shiroko_avatar.cpp` 的 `update()`：
- 想更明显：`dy` 的 2.0 → 3.0；或把 5 帧的缩放因子跨度从 0.97–1.03 放大到 0.96–1.04（改 `make_shiroko_frames.py` 重烘焙）
- 想更慢：`4.2f` → `5.5f`
- 卡顿就把 `now - _last_tick < 66` 调大（10 fps ≈ 100 ms）

## 眨眼：已经有了（推翻前一版结论）

试过两种合成：把眼睛那条压扁贴回去（模糊横带糊在脸上）、以及按色域定位眼睛后用肤色覆盖再画眼睑
（色域把头顶蓝色装饰一起框进去，涂平后又像"眼睛没了"）。两种都不可用，**方案放弃**，
相关试点文件已删除。

真要做只能从 Cubism / VTube Studio 导出闭眼帧（`ParamEyeLOpen / ParamEyeROpen = 0`，320x240 PNG）。
接口已预留：`make_shiroko_frames.py` 生成 → `png_to_lvgl_rgb565.py` 转换 → 在 5 帧序列里插两帧 +
随机定时切换，成本约 +300 KB flash。


## 气泡

`shiroko_avatar.cpp` 里的 `ShirokoSpeechBubble`：

- 白色圆角框 + 深色文字，宽 88%，贴屏幕底部
- **背景 85% 不透明度**：说话时下面的蝴蝶结/肩膀还能透出来
- 字体：`font_noto_sans_common_14_1.bin`（78/xiaozhi-fonts 的预编译 cbin，263 KiB），
  运行时 `cbin_font_create()` 加载 → **支持中文**；失败时回落到 `font_noto_sans_basic_16_4`（部分字形）
- 单条上限 480 字节，超长截断

数据来源是 `display.show`：

```json
{"heading": "DSH", "text": "你好，我是神宫白子。"}
```

- `text` → 气泡
- `heading` → 气泡首行（DSH app 只用 `title`/`text` 两行，`heading` 交给设置页的旧接口）

## 本地自测（不经过网关）

串口控制台（`dsh> `）：

```text
octest display.show {"heading":"DSH","text":"hello bubble"}
octext e4bda0e5a5bd            # "你好"，hex 是为了绕过串口的非 ASCII 限制
octest display.clear
```

> `esp_console` 会过滤/转义非 ASCII 输入，所以直接敲中文进不来；`octext` 用 hex 传 UTF-8。

## DSH 对话怎么进气泡

agent 侧调用节点命令即可（`docs/AGENT.md` 有提示词片段）：

```
dsh nodes invoke --node <id> --command display.show \
  --params '{"heading":"DSH","text":"这句话会出现在气泡里"}' --json
```

前提仍是网关侧的命令三道闸（`docs/GATEWAY.md` §2）：节点声明 → 命令面批准 → allowlist 放行。



## 离线渲染 Live2D（全身 / 任意姿态）

设备上没有 Cubism 运行时，但可以**在 PC 上把 moc3 渲染成帧**再烧进固件。
`tools/render_live2d.py` 用 live2d-py 1.1.1（CsmSDK 5-r.5）+ PyOpenGL + glfw 离屏渲染：

```powershell
# 全身、夜景背景、指定姿态
python tools/render_live2d.py --pose closed --bg night --scale 1.0 `
  --out F:\M5Stack\art\shiroko\sleep_closed.png
```

| 参数 | 作用 |
|---|---|
| `--pose` | `neutral` / `sleepy` / `closed` / `wave`（内部是 `SetParamById` 的一组参数） |
| `--bg night` | 烘焙夜景渐变 + 暗角，省得在 LVGL 里画背景 |
| `--scale` | 模型缩放（1.0 = 全身刚好占满 240 高） |

### 踩过的三个坑

1. **必须用默认 GL 上下文**：设成 3.3 core profile 时 `live2d.glInit()` 直接在 CsmSDK 里崩溃
   （`gl_probe.py` 就是干这个的，四种上下文逐个试）。
2. **`SetOffsetX/Y` 的单位是 canvas 单位**（模型 canvas 高 2.155），`-8` 会把模型整个移出画面 —— 表现是"渲染出来纯背景"。
3. Cubism 输出是**预乘 alpha**，合成前要反预乘，否则压在深色背景上会发灰。

### 屏保用的夜景三姿态

`art/shiroko/sleep_neutral|sleepy|closed.png` → `shiroko_sleep_0..2.h`（各 150 KB）。
屏保时每 7 秒换一个姿态：站立 → 犯困（半闭眼、歪头）→ 睡着（闭眼、低头），配合慢呼吸和 ±3° 轻摇。

## 全身屏保：渲染成功，烧进固件失败（已回滚）

> 完整复盘与下次的检查清单见 [SCREENSAVER-LESSONS.md](SCREENSAVER-LESSONS.md)。

`tools/render_live2d.py` 能正常渲染全身（`art/shiroko/sleep_neutral|sleepy|closed.png` 三张夜景），
但把三张 320x240 RGB565（共 450 KB）链进 app 后，**LVGL 图像渲染崩了**：

- `/state` 显示源完全正常：`dec=1 magic=0x19 cf=18 320x240 data0=41004100`
- 屏幕上却画成 LVGL 的"图片无法解析"占位方块（`/shot` 实拍确认），连唤醒态也一起坏

已回滚到可用版本（4.65 MB，余 23%），屏保暂时仍是"近景 + 变暗 + 慢呼吸"。

下次尝试的两条路（都绕开 450 KB 的 .rodata）：

1. **只烧一张全身帧**（150 KB），先验证是不是尺寸/边界问题
2. **放进 assets 分区**：`assets` 分区 2.5 MB 目前只用 1.75 MB，余 ~750 KB；
   `LV_USE_LODEPNG` 已开，可运行时从 SPIFFS 读 PNG 解码进 PSRAM，完全不占 .rodata












## 当前取景（以此为准）

```
tools/render_avatar_square.py:
SCALE, OX, OY = 3.0, 0.0, -2.00     # 240x240 画幅
bg            = 纯黑                 # 人物背景黑
root 背景      = 纯黑                 # 320 宽屏两边的 40px 用黑补
```

屏幕顶部**没有状态文字**（已移除），只有立绘 + 气泡。
文中若还有 `oy -1.60 / -1.72 / -2.40` 之类数字，都是历史版本，忽略。
