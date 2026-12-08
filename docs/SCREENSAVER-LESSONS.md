# 屏保这一轮的经验（2026-12-08）

> 一句话：**"屏幕上是原生的那个东西，不是我的"** —— 这类判断在本项目里必须用设备截图证明，
> 不能靠串口日志和代码推断。

---

## 1. 实际发生了什么（时间线）

| 步骤 | 我做了什么 | 我当时的判断 | 实际发生了什么 |
|---|---|---|---|
| 1 | 用 `live2d-py` 离屏渲染全身 → 3 张夜景帧 → 各 150 KB 编进 app | 屏保会显示全身白子 | **LVGL 图像渲染整体崩掉**（连唤醒态的近景都变成占位方块） |
| 2 | 回滚全身帧，屏保改成"变暗 + 慢呼吸" | 提醒应该正常 | 用户报"还是原生的屏保，收不到提醒" |
| 3 | 加 `/shot` 截图接口 | 用它看清屏幕 | 拍到了 DVD 弹跳方块 → 才意识到是 launcher |

**教训 1：先怀疑"我看到的是不是我的画面"，再怀疑代码。** 我在第 1 步就烧了 4 个固件去调
`set_screensaver` 的逻辑，而真正的问题从头到尾都不是它。

---

## 2. 三个真坑（按代价排序）

### 坑 1：launcher 会自己跑，并且画在所有 app 之上 ★★★

`main.cpp` 里 `installApp(AppLauncher)` 会让 launcher 进入运行态；随后 `openApp(dsh)` **不会关掉它**。
launcher 的 `screensaver_update()` 在 30 秒无触摸后创建 `view::Screensaver`（DVD 弹跳 logo），
它画在 top layer **盖住一切**：头像、气泡、批准/拒绝按钮全被遮住，用户看到的只有那个方块。

```cpp
// 修复（两处，缺一不可）
const int launcher_app_id = GetMooncake().installApp(std::make_unique<AppLauncher>());
GetMooncake().openApp(dsh_app_id);
GetMooncake().closeApp(launcher_app_id);      // ← 只留一个 app 拥有屏幕

// app_launcher.cpp
// screensaver_update();                       // ← 彻底关掉原生屏保
```

**代价**：Home 失效、Setup 没有 UI 入口（Wi-Fi 改了得重烧）。下次要预留入口（长按手势）。

### 坑 2：往 `.rodata` 里加 450 KB 图像 → LVGL 画图能力整体失效 ★★★

三张 320x240 RGB565（各 150 KB）编进去后：

- `/state` 报告：`dec=1 magic=0x19 cf=18 320x240 data0=41004100`（源完全正常，首字节也对）
- 屏幕：LVGL 的"图片无法解析"占位方块，**唤醒态也一样坏**
- 回滚（去掉这 450 KB）后立刻恢复正常

根因未定位（怀疑 flash mmap / LVGL 图像缓存边界），但边界很明确：**4.65 MB 正常，5.04 MB 坏**。

**下次别走这条路**，直接走 assets 分区：

| 方案 | 说明 |
|---|---|
| ✅ 推荐 | 图片放 `assets` 分区（2.5 MB，当前只用 1.75 MB），`LV_USE_LODEPNG` 已开，运行时读 PNG 解码进 PSRAM |
| ⚠️ 可试 | 只烧**一张** 150 KB 全身帧，先确认是不是体积/边界问题 |
| ❌ 已证明不可行 | 一次塞 3 张进 .rodata |

### 坑 3：中文字体不是全局的 ★★

| 症状 | 原因 | 修法 |
|---|---|---|
| 批准/拒绝按钮只有色块没文字 | `lv_label` 用默认字体，无 CJK 字形 | `lv_obj_set_style_text_font(label, shiroko::cjk_font(), 0)` |
| 顶部状态行中文变方块 | 用的是 `lv_font_montserrat_16` | 同上换成 `cjk_font()` |
| 按钮压住气泡 | 两者都对齐到底部 | 按钮改 `LV_ALIGN_TOP_MID`，显示时隐藏状态行 |

**教训 2：任何新加的 label 都要显式设 `shiroko::cjk_font()`**，不设就等着看方块。

---

## 3. 这轮真正赚到的东西：观测工具

调试全靠"串口日志 + 代码推断"时，走了大量弯路。补上设备自省后，一切变快：

| 接口 | 用途 | 关键细节 |
|---|---|---|
| `GET /shot` | 抓当前屏幕（原始 RGB565） | 响应头 `X-Shot-Info: {"w","h","cf","stride"}`；PC 侧 `tools/grab_shot.py` 转 PNG |
| `GET /state` | 头像运行时诊断 | `frame/paused/src/data/dec/magic/cf/box`，能一眼看出"源有效但没画出来" |
| `POST /track {"ms":N}` | 手动开摄像头跟踪窗口 | 也是验证转向方向的入口 |
| `POST /brightness {"level":0..100}` | 运行时调背光 | 不用重烧即可试 25/50/100 |
| `GET /health` | `ok/rate/level/app` | `level` 直接反映屏保是否生效 |

### 踩到的元坑

1. **`max_uri_handlers` 默认 4**：加到第 5 个路由后新路由静默 404（`/shot` 就中过这个）。
2. **PowerShell 传中文 JSON 给 curl 会坏**：`--data-binary '{"text":"中文"}'` 会变成非 UTF-8，
   设备回 `{"ok":false,"error":"json"}`。**必须写 UTF-8 文件再 `@file`**。
3. **`fps` 日志会骗人**：暂停渲染期间"不计帧但计时"，停 4 秒后显示 5.7 fps。
   真实健康指标是 `pcm N: feed Xms / playback Yms`（X 略小于 Y = 供数跟得上）。
4. **两个 Python**：`export.ps1` 会把 IDF 的 python 塞到 PATH 前面，它没有 numpy/PIL。
   跑 PC 侧脚本用绝对路径 `C:\Python313\python.exe`。
5. **PIL 的 `Image.frombytes` 解 RGB565 不可靠**：自己按位拆 `(v>>11)&0x1F` 等更稳。

---

## 4. 已确认的数字（复用这些基线）

| 项 | 数值 |
|---|---|
| 正常构建 | 4.58 MB / 6.19 MB（余 23%） |
| 加 450 KB 全身帧后 | 5.04 MB → **渲染坏**（上限在两者之间） |
| 稳态 fps | 12.5–14.3 |
| 通知上屏 | 31–38 ms（语音播放中再来一条：28 ms） |
| 屏保进入 | 60 s 无事件 → 背光 8 + 55% 暗幕 + Zzz（醒时 100） |
| 屏保唤醒 | 通知/触摸 → 背光 100 + 气泡，实测同一轮完成 |
| 跟踪采样 | 4 fps，跟踪期间 fps 12.0 |

---

## 5. 下次开发的检查清单

**动手前**

- [ ] 加图像前先算 flash：一张 320x240 RGB565 = **150 KB**；现在余量约 1.57 MB
- [ ] 超过 2 张新图 → 走 assets 分区，别塞 `.rodata`
- [ ] 新 label 一律 `shiroko::cjk_font()`

**改 UI 后**

- [ ] `GET /shot` 拍一张，肉眼确认是我的画面
- [ ] `GET /state` 确认 `dec=1 magic=0x19` 且 `box=320x240`
- [ ] 等 65 s 再拍一张，确认屏保没有把它盖掉

**改装配（main.cpp / app 生命周期）后**

- [ ] 确认 `closeApp(launcher)` 还在（它决定"谁是屏幕上唯一的主人"）
- [ ] 确认 `screensaver_update()` 仍是注释状态

**测试通知**

- [ ] JSON 用 UTF-8 文件传，别用 PowerShell 内联字符串
- [ ] `curl /health` 看 `level` 是否随屏保/唤醒变化

---

## 6. 可复用资产

| 文件 | 作用 |
|---|---|
| `tools/render_live2d.py` | 离线渲染 moc3（全身/任意姿态，`--pose/--bg night/--scale`） |
| `tools/gl_probe.py` | 探测可用 GL 上下文（**必须默认上下文，3.3 core 会让 `glInit` 崩**） |
| `tools/make_shiroko_frames.py` | 烘焙呼吸帧（0.97–1.03 五档） |
| `tools/png_to_lvgl_rgb565.py` | PNG → LVGL RGB565 头文件 |
| `tools/grab_shot.py` | 抓设备屏幕 → PNG（配 `/shot`） |
| `art/shiroko/sleep_*.png` | 全身夜景三姿态（**已渲染好，只差搬运方式**） |

---

## 7. 遗留

1. **全身屏保没上机**：图已渲染，等 assets 分区方案（步骤见 §2 坑 2）
2. **Setup 无入口**：长按手势打开（手势框架已在 `dsh_ui.cpp`）
3. **跟踪转向方向未验证**：`/track` + 挥手，看 `yaw` 符号是否要翻

