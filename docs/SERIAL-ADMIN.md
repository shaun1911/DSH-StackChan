# 串口控制台 + 桌面管理工具（替代 Setup）

2026-12-09：固件砍成**纯 DSH 单 app 镜像**，屏幕上的 Setup 和 Launcher 都移除了，
Wi-Fi / 亮度 / 音量 / 提示测试改走 USB 串口，由桌面工具 `tools/dsh-admin/dsh_admin.py` 驱动。

## 为什么砍

| 问题 | 说明 |
|---|---|
| Setup 是"第二个 UI" | 它和 DSH 抢屏幕、抢事件，还带来"怎么回到 DSH"的心智负担 |
| Launcher 是逃生门 | 它空转跑着一个 DVD 屏保，会盖住提醒；而且要额外关掉、额外维护 |
| 设备只该做一件事 | 通知终端不该有第二条交互路径 |

砍完的收益（实测）：

| 指标 | 之前 | 现在 |
|---|---|---|
| app 镜像 | 4.74 MB | **3.67 MB**（分区余 38%） |
| 内部 SRAM 空闲 | 82 KB | **132 KB** |
| 同时运行的 app | 3 | **1** |
| 原生屏保/其他 UI 干扰 | 需特殊处理 | **不存在** |

## 串口协议

```
host: info
dev : ## {"cmd":"info","ok":true,"bright":100,"vol":90,"heap":8332023,
           "uptime_ms":15231,"ip":"192.168.3.134","ssid":"...","wifi":true,
           "config_ap":false,"app":"dsh"}
```

- 命令一行一条，`\r\n` 结尾
- 回复单行 JSON，前缀 `## `，可以从日志流里直接过滤
- 波特率 115200；**不要开 DTR/RTS**（这块板子会把它们接复位）

| 命令 | 说明 |
|---|---|
| `info` | bright / vol / heap / uptime / ip / ssid / wifi / config_ap |
| `bright` `bright 0-100` | 读 / 设背光（同时唤醒屏保） |
| `vol` `vol 0-100` | 读 / 设音量 |
| `wifi status` | 连接状态、SSID、IP、MAC、是否配置模式 |
| `wifi ap` | 启动配置热点（ESP32 自己的 Web UI：`http://192.168.4.1`） |
| `wifi station` | 关配置热点、回到站模式 |
| `test done` / `test decision` | 发一条示例通知（气泡 + 叮咚） |
| `look <yaw> <pitch>` | 头部绝对角度，校准用 |
| `reboot` | 重启 |

## 实现要点

- `dsh_console.cpp`：独立任务（4096 栈、优先级 3），**直接读 `usb_serial_jtag_read_bytes()`**
  - 踩过的坑：一开始用 VFS/stdin 接管串口，和 IDF console 抢驱动 → 收到第一个字节就 `LoadProhibited` 重启。改成读驱动环形缓冲后稳定。
- `AppDsh::onRunning()` 每 40 ms 调一次 `GetStackChan().update()`
  - 踩过的坑：立绘动画原本由 **launcher** 的 onRunning 驱动，HAL 的那个 pump 只在 xiaozhi 模式启动。砍掉 launcher 后画面直接冻在第一帧（`/state` 里 `frame=-1` 不再变化）。现在由 DSH app 自己驱动，`frame/pose` 正常轮转。
- Wi-Fi 用 `WifiManager`：站模式 + `StartConfigAp()`（自带 Web 配置页），不再需要屏幕上的 Setup。

## 桌面工具

`tools/dsh-admin/dsh_admin.py`（PySide6 + QtSerialPort）：

```powershell
pip install PySide6
python tools/dsh-admin/dsh_admin.py COM3
```

六个页签：概览 / 显示 / 音频 / 网络 / 测试 / 日志。串口读写放在 `QThread` 里，
UI 只发信号；每 2 s 自动 `info` 轮询；关掉窗口会正常断连。

## 验证记录

```
help / info / bright 60 / vol 85 / wifi status / test done / look -10 28   —— 全部回应正常
{"cmd":"info",...,"heap":8332023,...}        串口
{"ok":true,...,"level":60,"vol":85,...}      HTTP 侧同步可见
test done → 气泡「已完成 / 串口测试」+ 提示音
fps 11.2–11.3（改动前 11.9，差异在噪声内）
free sram 132 KB（改动前 82 KB）
```
