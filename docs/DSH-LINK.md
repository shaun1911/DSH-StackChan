# DSH 联动（StackChan 通知屏）

StackChan 上有一个专用 app：**DSH**。DSH 每跑完一轮任务、或者某个工具在等用户批准时，
它会通过局域网把消息推过来 —— 屏幕上的神宫白子用气泡说出来，同时"叮咚"两声 + 语音播报。

```
DSH (本机)  --HTTP POST /notify-->  StackChan 192.168.1.100:8099
  插件 @dsh-external/dsh-stackchan          app_dsh + 神宫白子头像
```

不经过 DSH 网关：DSH 和机器人在同一网段，直连最短。

## 设备侧：`app_dsh`

| 文件 | 作用 |
|---|---|
| `main/apps/app_dsh/app_dsh.cpp` | App 生命周期：装头像、起 Wi-Fi、开 HTTP、屏保与跟踪调度 |
| `main/apps/app_dsh/dsh_server.cpp` | `GET /health`、`POST /notify`（JSON，音频走 PSRAM，最大 512 KiB） |
| `main/apps/app_dsh/dsh_audio.cpp` | 直接驱动板载 codec：提示音 + PCM 播放（必要时线性重采样） |
| `main/apps/common/shiroko/` | 神宫白子头像（common 共享，不再和 DSH app 并存） |

固件是启动即进 DSH app；`HOME` 回启动器，那里只剩 Setup（Wi-Fi 重配）。DSH 节点 app 已移到 `firmware/_unused_apps/app_dsh`，要用再搬回。

### 接口

```http
GET /health
{"ok":true,"rate":24000,"app":"dsh"}          # rate = codec 输出采样率

POST /notify
{
  "kind": "task_done" | "need_decision" | "info",
  "title": "任务完成",          # 气泡第一行（可省）
  "text": "……",                # 气泡正文
  "tone": true,                # 播"叮咚"提示音
  "pcm_b64": "<base64>",       # 可选：16-bit 单声道 PCM
  "pcm_rate": 22050            # PCM 采样率，设备会重采样到 24000
}
```

## 主机侧：DSH 插件

位置 `F:\dsh\03-dev-infra\dsh-stackchan`，包名 `@dsh-external/dsh-stackchan`。

- `lib/index.js` 手写 ESM（这台机器的 npm 安装版 DSH 没有 `packages/` 源码树，`build.sh` 的 tsc 用不了）
- 挂 `ctx.on('session/event')`：
  - `turn/end` → 取最后一条 `assistant/message` 的文本 → `kind: task_done`
  - `approval/asked` → `kind: need_decision`，正文是 `工具名：理由`
- 语音：调 `python -m piper`（默认模型 `F:/M5Stack/voice/piper/zh_CN-huayan-medium.onnx`），
  把 WAV 去掉头当作 PCM 发过去；Piper 缺失或失败就只发文字 + 提示音

环境变量（宿主进程读取）：

| 变量 | 默认 | 说明 |
|---|---|---|
| `STACKCHAN_HOST` | `192.168.1.100` | 设备 IP |
| `STACKCHAN_PORT` | `8099` | 设备端口 |
| `STACKCHAN_PIPER` | `F:/M5Stack/voice/piper/zh_CN-huayan-medium.onnx` | 置空 = 关语音 |
| `STACKCHAN_PY` | `python` | Python 解释器 |

### 安装 / 重装

```powershell
# 注入（运行时生效，不重启）
#   dev_inject_plugin {"dir": "F:/dsh/03-dev-infra/dsh-stackchan"}
# 卸载
#   dev_uninject_plugin "dsh-stackchan"
```

> 注入是运行时注册，DSH 重启后需要重新注入（或用 `dev_install_package` 写进 profile 做持久装配）。

## 验证

```powershell
# 1. 设备活着
curl.exe http://192.168.1.100:8099/health

# 2. 推一条（含中文）
curl.exe -X POST http://192.168.1.100:8099/notify -H "Content-Type: application/json" `
  --data-binary "@F:\M5Stack\tools\notify.json"

# 3. 插件本身（脱离 DSH 事件总线，模拟一次 turn/end）
node F:\M5Stack\tools\plugin_smoke.mjs
```

设备串口会打印 `DSH-SRV: notify kind=task_done text_len=78 pcm=117760 samples`。

## 已知限制

- **本镜像是 DSH 专用**：只编译 launcher / DSH / Setup 三个 app，其余上游 app 已从 `main/apps/` 移除 
- **完成通知可能很吵**：每一轮 `turn/end` 都会响。要降噪可以在插件里加"仅当有工具调用/长任务"的过滤。
- **语音是 Piper 音色**（女声、近似但不是样本本人）；要更接近，需要 GPU 侧克隆模型，见 `docs/AVATAR.md` 末尾。
- 设备侧音频长度上限 512 KiB（≈ 12 秒 @22050Hz 16-bit），更长的会被拒（`400 body`）。


## 交互方式（触摸 + 反向通道）

设备当前支持的手势（LVGL indev 已由 HAL 建好，`dsh_ui.cpp` 绑定行为）：

| 手势 | 行为 |
|---|---|
| **点气泡右上角的 ×** | 关闭气泡 |
| **点气泡本体** | 关闭气泡（整个面板可点） |
| 点屏幕空白处 | 关闭气泡 |
| 长按屏 | 重播上一条语音 |
| 左右滑 | 循环切音频模式：`normal`（提示音+语音）→ `silent`（只提示音）→ `visual`（全静音） |
| **待决定时点「批准 / 拒绝」**（顶部条） | 把决定 POST 回 DSH 插件，真正解决审批 |

**气泡不会自动消失**：提醒会一直挂在屏幕上，直到你点掉。
这对"别错过提醒"更安全，代价是待机时也会留在画面里（屏保变暗时同样可见）。

模式只影响声音：`silent` 静音、`visual` 只闪不响、`normal` 正常播报（屏幕上不再有状态行）。

### 反向通道

设备不写死主机地址：它记住**最近一次 `/notify` 的来源 IP**，点按决定时 POST 到
`http://<那个 IP>:8098/decision`：

```json
{ "request_id": "…", "decision": "approve" | "deny" }
```

插件侧 `:8098` 收到后：

- `GET /health` → `{"ok":true,"waiting":["<request_id>…"]}`
- `POST /decision` → 命中等待中的审批就 resolve（`approve`→`allowed-once`，`deny`→`rejected`），
  未知 id 返回 404
- 插件同时在 `approval/request` waterfall 里等最多 120 秒；超时就 `next()` 交还给 DSH 自己的
  界面应答器，不会把审批卡死

> 本机这个会话把审批提示关掉了（`approval` 策略为 never），所以"点按钮 → 解决真实审批"
> 只能等有审批的实际场景再验；`/decision` 端点本身已用未知 id 验过（404 "no such request"）。

## 屏保与待机动态

| 行为 | 触发 | 说明 |
|---|---|---|
| **屏幕待机** | 60 秒无通知、无触摸 | 背光 100 → **8**，**再叠一层 55% 黑色暗幕**，右上角出现 `Zzz` |
| **Zzz 标记** | 待机中 | 右上角 `Z z z`，缓慢上下浮动 3 px |
| **慢呼吸** | 待机中 | 呼吸周期 6.5 s → 9.5 s；看向一边 4–8 s → 9–18 s；身体轻晃 1.8–2.8 s → 3.2–6.4 s |
| **唤醒** | 触摸屏幕 / 摇一摇 / 收到通知 | 恢复背光 100、撤掉暗幕和 Zzz |
| **待机不生效** | 有审批按钮挂着时 | 避免"要你决定"时屏幕黑掉 |
| **物理 idle** | 清醒 3.5–9 秒 / 待机 9–20 秒 | 随机选一种头部动作：**看一边（±9–21°）／快速摇头／点头／侧头抬下巴**；待机时幅度降到 3–6°、速度减半；有通知/跟踪/播报/待审批时自动让位 |

> **为什么还要加暗幕**：AXP2101 把 1–100 只映射到 8 档寄存器（20–28），
> 背光从 100 调到 25 只差 2 档，在黑底立绘上肉眼几乎看不出。
> 所以真正的"屏保感"来自 LVGL 那层半透明黑色 veil（`shiroko_avatar.cpp` 的 `_scrim`）。

串口观察点：

```
I APP-DSH: tick idle=55s dim=0 pending=0
I APP-DSH: screensaver on (was 75)          ← 60 s 后进待机，记录原亮度
I DSH-SRV: notify kind=task_done …
I APP-DSH: tick idle=6s dim=0 pending=0     ← 通知把计时器清零并唤醒
```

调参都在 `app_dsh.cpp` 顶部：`kDimAfterMs`（60 s）、`kDimBrightness`（12）、
`idle_motion()` 里的幅度，以及 `shiroko_avatar.cpp` 的 `period/amp`（calm 分支）。

## 提醒时的"看向你"（摄像头运动跟踪）

只在**提醒窗口**里开相机：收到 `POST /notify` 后打开 6 秒，用帧差找画面里在动的人，把头部转向那个方向。
窗口关闭后相机不再采样，待机零开销。

| 参数 | 值 | 位置 |
|---|---|---|
| 窗口长度 | 6 s（提醒）/ 可传参（调试） | `on_notification()` 里的 `dsh_track::begin(6000)` |
| 采样率 | 4 fps（250 ms 一次） | `kSampleMs` |
| 分辨率 | 320x240 YUYV，降到 80x60 亮度网格 | `kGridW/kGridH` |
| 触发阈值 | 变化像素 > 120，且 < 45% 整帧 | `kMoveThreshold` / 整帧保护 |
| 转向 | 重心偏离中心 → yaw ±32°，死区 6° | `kYawPerUnit/kYawLimit/kDeadZone` |
| 冷却 | 900 ms（等画面稳定） | `kMoveCooldownMs` |

三个防自激保护（因为相机装在头上，自己转头会让整幅画面位移）：

1. **整帧保护**：变化像素超过 45% 视为"相机自己在动"，忽略
2. **冷却**：发出转向指令后 900 ms 内不再判方向
3. **暂停 idle 微动**：跟踪窗口内不做随机轻摇

手动测试（跟踪 20 秒，期间对着镜头挥手）：

```powershell
curl.exe -X POST http://192.168.1.100:8099/track -H "Content-Type: application/json" --data-binary '{"ms":20000}'
```

串口观察：

```
I DSH-TRACK: tracking window 20000 ms
I DSH-TRACK: frame 320x240 fmt=0x59565955      ← YUYV
I DSH-TRACK: sample #4 moving=812
I DSH-TRACK: motion at x=22.4 (812 px) -> yaw=-13
```

如果转向和你相反（画面镜像），把 `dsh_track.cpp` 里 `yaw` 的符号取反即可。

## 性能与"通知优先"保证

任务状态提示是这台设备的主功能，所以做了三条硬保证，并用实测数据钉住：

### 三条保证

1. **先回包再干活**：`/notify` 的 HTTP 响应在渲染和播报之前发出，发送方不会被几秒的语音拖住
2. **先上屏再出声**：气泡文本先设置，音频最后才入队 —— 状态永远不等声音
3. **音频异步**：播报在独立 worker 任务（4 KB 栈，队列深度 2），HTTP 任务立刻空闲；播报期间头像暂停重绘，把 CPU 让给 codec

### 实测（串口日志）

| 场景 | 上屏延迟 | 说明 |
|---|---|---|
| 普通通知（带语音） | **31–38 ms** | `notify task_done: ui ready 31ms (audio 3942ms)` |
| 语音播放中**再来一条** | **28 ms** | 不被前一条阻塞（音频异步队列） |
| 摄像头跟踪窗口中收到通知 | 141 ms | 提示音当时还是同步逻辑，现已改异步 |
| 音频喂数 | 5039 ms / 应有 5085 ms | 与实时同步，无欠载（`feed / playback` 比值） |
| 音频占用期间 fps | 5.7 → 12.4 | 播报时头像暂停重绘，播完恢复 |

> 注意：播报期间 `SHIROKO: fps` 会显示偏低，那是"暂停期间仍在计时段"的统计假象；
> 真正的健康指标是 `pcm N: feed Xms / playback Yms` —— X 略小于 Y 就说明 DMA 供数跟得上。

### 摄像头跟踪的开销

| 指标 | 数值 |
|---|---|
| 采样率 | 4 fps（250 ms 一次） |
| 单次耗时 | 30–60 ms（取帧 + 降采样 + 帧差） |
| 跟踪期间 fps | 12.0（基线 12.5–14.3，下降约 5–15%） |
| 空闲时 | 相机不采样，**零开销** |
| 触发条件 | 只在 `/notify` 之后的 6 秒窗口内 |

也就是说：**不看人时它不存在**；看人时会让呼吸动画掉 1–2 帧，不影响上屏和播报。

## 亮度

StackChan 的背光走 AXP2101 的 DLDO1，厂家把 1–100 映射到 **只有 8 档**（寄存器 20–28）：

```
reg = 20 + level * 8 / 100      // level 88..100 全部等于 reg 28，即硬件上限
```

所以：

| 状态 | level | 说明 |
|---|---|---|
| 正常 | **100** | 硬件上限，开屏即设（`kAwakeBrightness`） |
| 屏保 | **25** | 比原来的 12 亮不少，能看清但不刺眼（`kDimBrightness`） |

运行时微调（不用重烧）：

```powershell
curl.exe -X POST http://192.168.1.100:8099/brightness -H "Content-Type: application/json" --data-binary '{"level":80}'
curl.exe http://192.168.1.100:8099/health
# {"ok":true,"rate":24000,"level":80,"app":"dsh"}
```

`/health` 会回报当前 level，方便确认。注意 level 100 就是这块屏的天花板 ——
再亮只能改 DLDO1 的电压映射（超出厂家标定，有烧屏/伤背光风险，不建议）。

## 调试接口：真的能看到屏幕

| 接口 | 用途 |
|---|---|
| `GET /shot` | 抓当前屏幕，原始 RGB565（`X-Shot-Info` 里带 `w/h/cf/stride`）。PC 侧 `tools/grab_shot.py` 转 PNG |
| `GET /state` | 头像运行时诊断：`screensaver/frame/paused/src/data/dec/magic/cf/box` |
| `POST /track {"ms":N}` | 手动开跟踪窗口 |
| `POST /brightness {"level":0..100}` | 运行时调背光 |
| `POST /volume {"level":0..100}` | 运行时调喇叭音量（默认 90，`GET /health` 里 `vol` 可查） |

`/shot` 的价值：之前判断"屏保到底显示了什么"只能靠猜，现在能直接拍下来看。
注意 `httpd` 的 `max_uri_handlers` 要 ≥ 路由数（这里设 8），否则新路由静默 404。

## 为什么之前收不到提醒（2026-12-08 定位）

> 复盘与通用陷阱清单：[SCREENSAVER-LESSONS.md](SCREENSAVER-LESSONS.md)。

现象：屏幕上是一个会移动的小方块（原生 DVD 屏保），DSH 的提醒完全不显示。

根因在 `main.cpp` 的装配顺序：

1. `installApp(AppLauncher)` 时 launcher 会自动进入运行态
2. 随后 `openApp(dsh)` 只打开了 DSH，**没有关掉 launcher**
3. launcher 的 `screensaver_update()` 在 30 秒无触摸后创建 `view::Screensaver`（DVD 弹跳 logo），
   而它画在所有 app 之上 → 盖住了 DSH 的头像、气泡和按钮

修复（两处，缺一不可）：

```cpp
// main.cpp：只留一个 app 拥有屏幕
const int launcher_app_id = GetMooncake().installApp(std::make_unique<AppLauncher>());
...
GetMooncake().openApp(dsh_app_id);
GetMooncake().closeApp(launcher_app_id);

// app_launcher.cpp：彻底关掉原生屏保
// screensaver_update();
```

顺带修掉的两个显示问题：

| 问题 | 原因 | 修法 |
|---|---|---|
| 批准/拒绝按钮没有文字 | 按钮 label 用的是默认字体，没有 CJK 字形 | `lv_obj_set_style_text_font(label, shiroko::cjk_font(), 0)` |
| 状态行中文是方块 | 同上（用的是 montserrat_16） | 换成 `shiroko::cjk_font()` |
| 按钮压在气泡上 | 两者都在底部 | 按钮移到顶部条（`LV_ALIGN_TOP_MID`），显示时隐藏状态行 |

**代价**：launcher 被关掉后，Home 不再回到桌面，Setup 也就没有 UI 入口。
要恢复 Setup，给 DSH app 加个长按手势即可（代码里已有手势框架）。



## 通知内容：只报"会话名 + 状态"（2026-12-08）

气泡是"瞥一眼就知道"的状态牌，不是转录窗口。插件只发两行：

| 字段 | 内容 | 例子 |
|---|---|---|
| `title` | 状态 | `已完成` / `待确认` |
| `text` | **会话标题**（DSH 侧栏显示的那个名字，自动生成或用户改名）；取不到时退回工作区目录名，再退回 id 前 8 位 | `StackChan` |

```
已完成            ← title
M5Stack          ← 会话目录名
```

- **顶部状态条已移除**：屏幕上只有立绘 + 气泡，开机/网络诊断只进串口日志（`status: …`）
- 语音念整条且**顺序与屏幕一致**：`"已完成 M5Stack"`（不是把正文念出来）
- 具体内容留在 GUI 里，设备上不再显示

实现位置：插件 `sessionLabel()` + `say()`（`lib/index.js`），设备侧只负责把 title/text 画两行。



### 唤醒的三条独立通道

触摸曾经不生效，原因是**头像根对象可点击**，点在它身上事件就停在它那里，屏幕的处理器收不到。
现在三条互相独立：

1. **原始触摸轮询**（`AppDsh::onRunning` 读 `hal_bridge::get_touch_point()`）—— 完全绕过 LVGL 命中测试
2. **LVGL 屏幕事件**（头像根已设为不可点击，事件能落到屏幕）
3. **IMU 摇动**（`onImuMotionEvent` 的 `Shake`）—— `hal_imu.cpp` 只发 Shake，PickUp 是注释掉的

任何一条触发都走同一个 `mark_activity()`：背光回 100、撤暗幕、清气泡。
串口关键词：`raw touch x=.. y=..`、`screen event code=..`、`Shake Detected!`。




### 待机随机摇头（2026-12-09）

`app_dsh.cpp` 里是 `idle_tick()` 状态机，每次循环推进，**不占渲染**、不加帧：

| 动作 | 概率 | 幅度（清醒 / 待机） | 时长 |
|---|---|---|---|
| 看一边并保持 | 45% | ±9–21° / ±3–6° | 0.9–2.2 s |
| 快速摇头（左右左右） | 17% | ±7–12° / ±3–5° | ~0.9 s，每 260 ms 一次 |
| 点头（两下） | 16% | 俯仰 ±4° / ±2° | ~1.0 s |
| 侧头 + 抬下巴 | 22% | ±5–10° / ±2° | 1.2–2.1 s |

- 间隔：清醒 3.5–9 s，待机 9–20 s（浮动随机）
- **让位规则**：摄像头跟踪窗口、语音播报、待审批按钮、以及任何活动后 2.5 s 内，都不启动新动作
- 每次收尾都会缓慢回正（速度 45–80），不会有"甩头"

串口日志：`idle look yaw=17 calm=0` / `idle shake yaw=-7 calm=0` / `idle tilt` / `idle nod`。
