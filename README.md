# StackChan · DSH 通知终端

[![build](https://github.com/shaun1911/DSH-StackChan/actions/workflows/build.yml/badge.svg)](https://github.com/shaun1911/DSH-StackChan/actions/workflows/build.yml)

把 M5Stack StackChan 变成 **DeepSeek Harness (DSH) 的桌面状态终端**：
任务完成 / 需要确认时，屏幕上用神宫白子的气泡播报，配提示音与语音，并且可以点屏幕上的
「批准 / 拒绝」把决定回传给 DSH。

## 实机截图

| 任务完成 | 待确认（可以直接点） |
|---|---|
| ![通知](docs/images/01-notify.png) | ![审批](docs/images/02-approve.png) |
| **屏保（60 s 后：暗幕 + Zzz）** | **8 帧素材** |
| ![屏保](docs/images/03-screensaver.png) | ![帧](docs/images/04-frames.png) |

```
       ┌──────────────────────────┐
       │                          │
       │        (神宫白子)          │   黑底立绘，8 帧微动作
       │                          │
       │  ┌────────────────────┐  │
       │  │ 已完成          ×  │  │   气泡：状态 + 会话名
       │  │ M5Stack            │  │
       │  └────────────────────┘  │
       └──────────────────────────┘
```

## 能力

| 能力 | 说明 |
|---|---|
| 通知 | `POST /notify` → 气泡 + 提示音 + 语音（Piper TTS，异步播放） |
| 会话状态 | 只显示 `已完成 / 待确认` + **会话标题**（不是工作区目录名），不刷正文 |
| 审批 | 屏上「批准 / 拒绝」→ 回传 DSH 插件，真正解决审批 |
| 触摸 | 点按关气泡、长按重播、左右滑切音频模式（normal/silent/visual） |
| 无设置页 | 镜像里只有 DSH 一个 app；Wi-Fi/亮度/音量走 **USB 串口**，用 `tools/dsh-admin/` 桌面工具管理 |
| 动态 | 8 帧（正视/左右看/低头/眨眼/耳朵/身体轻晃），滑动转向，无运行时缩放 |
| 物理动作 | 待机随机**看一边 / 摇头 / 点头 / 侧头**（±3–21°，有事件自动让位） |
| 屏保 | 60 s 无事件 → 背光 8 + 55% 暗幕 + `Zzz`，触摸/摇一摇/通知唤醒 |
| 摄像头 | 提醒后 6 秒窗口，帧差找人并转头看过去（待机零开销） |
| 唤醒 | 触摸（原始轮询，绕过 LVGL 命中测试）+ IMU 摇动 + 通知 |

## 一键编译（GitHub Actions）

push 到 main 或手动 workflow_dispatch 即触发 uild：

- 容器 espressif/idf:v6.1.1，python fetch_repos.py 拉上游依赖（带缓存）
- 产物 DSH-StackChan-firmware：DSH-StackChan-full.bin（16 MB 整片merged，可直接 esptool write_flash 0x0）+ bootloader / 分区表 / app / assets

## 硬件与固件

- M5Stack **CoreS3**（StackChan 套件），ESP32-S3 / 16 MB flash / 8 MB PSRAM
- ESP-IDF **v6.1.1**，mooncake app 框架
- 固件 4.74 MB / 6.19 MB app 分区（余 20%）
- 编译进固件的 app：**只有 `DSH`**（launcher / Setup / xiaozhi 启动路径全部移除）

## 直接下固件（推荐）

打 * tag 会自动编译并发 Release，附件就是可烧的镜像：

`
https://github.com/shaun1911/DSH-StackChan/releases
`

`powershell
esptool.py --chip esp32s3 -p COM3 -b 460800 write_flash 0x0 DSH-StackChan-full.bin
`

## 本地构建

```powershell
F:\M5Stack\tools\idf-env.ps1        # 载入 IDF 环境（按需改路径）
cd stackchan\firmware
python fetch_repos.py               # 拉取 xiaozhi-esp32 / mooncake 等上游依赖
idf.py build
idf.py -p COM3 -b 460800 flash
```

`xiaozhi-esp32/`、`managed_components/`、`components/{mooncake,ArduinoJson,esp-now,...}`
都由 `repos.json` / IDF 组件管理器拉取，不在仓库里。

## 主机侧（DSH 插件）

`dsh-plugin/` 是 DSH 插件 `@dsh-external/dsh-stackchan`：

- 订阅 `session/event`：`turn/end` → `已完成`、`approval/asked` → `待确认`
- POST 到设备 `:8099/notify`，并在 `:8098` 上等设备的决定回传
- Piper 合成语音（`STACKCHAN_PIPER` 指向 onnx，留空则只响提示音）

## 文档

- [docs/DSH-LINK.md](docs/DSH-LINK.md) —— 设备端协议、通知/审批/屏保/跟踪、性能实测
- [docs/AVATAR.md](docs/AVATAR.md) —— 立绘烘焙、8 帧微动作、离线渲染 Live2D 的方法
- [docs/CODE-REVIEW.md](docs/CODE-REVIEW.md) —— 性能/溢出/重启风险审视
- [docs/SCREENSAVER-LESSONS.md](docs/SCREENSAVER-LESSONS.md) —— 屏保这一轮的踩坑复盘

## 目录

```
stackchan/firmware/main/apps/app_dsh/   DSH app（HTTP / 音频 / 触摸 / 跟踪）
stackchan/firmware/main/apps/common/shiroko/  立绘 + 气泡 + 微动作
stackchan/firmware/main/               板级 HAL、栈机、资产
docs/                                  设计与复盘
tools/                                 Live2D 离线渲染、帧转换、抓屏工具
tools/dsh-admin/                        桌面管理工具（PySide6 + 串口）
art/shiroko/                           8 帧素材源图
dsh-plugin/                            DSH 侧插件
```

## 许可

固件部分 MIT（见 `stackchan/firmware/LICENSE`）。角色「神宫白子」的立绘/模型版权归原作者，
仓库里只放本项目**自己渲染/裁切**的帧，不含原始模型文件。
