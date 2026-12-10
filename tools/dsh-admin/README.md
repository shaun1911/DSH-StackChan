# DSH-StackChan 管理工具（桌面端）

设备固件现在是**纯 DSH 单 app 镜像**：屏幕上没有 Setup 了，Wi-Fi / 亮度 / 音量 / 提示测试
全部通过 USB 串口控制台完成（固件 `firmware/main/apps/app_dsh/dsh_console.cpp`）。
这个工具就是那个控制台的图形界面。

## 安装

```powershell
pip install PySide6          # 界面 + 串口
pip install esptool          # 只有"一键烧录"需要
```

## 运行

```powershell
python dsh_admin.py          # 默认 COM3
python dsh_admin.py COM5     # 指定串口
```

插好 USB-C 线（StackChan 的 USB 是 ESP32-S3 原生 USB，同一根线也走日志），点「连接」。

## 功能

| 页签 | 内容 |
|---|---|
| **概览** | IP / Wi-Fi 状态 / SSID / 空闲内存 / 运行时长，每 2 秒自动刷新 |
| **显示** | 背光 0–100 滑条（会顺便唤醒屏保） |
| **音频** | 音量 0–100 滑条；「测试完成提示」「测试待确认提示」两个按钮 |
| **网络** | 读取状态；**启动配置 AP**（手机连设备热点 → `http://192.168.4.1` 填 Wi-Fi）→ **回到 Station** |
| **测试** | 头部 yaw/pitch 校准、重启设备 |
| **局域网面板** | 直接走 HTTP 8099：连通性检测、**屏幕截图**（RGB565 解码显示）、**直发通知**（类型/标题/文字） |
| **烧录** | 选 `.bin` → 选整片（0x0）或仅 app（0x20000）→ 调 `python -m esptool` 烧录，输出实时进日志 |
| **日志** | 原始串口输出（日志 + 命令回复混在一起，方便排查） |

## 串口协议

命令一行一条（`\r\n` 结尾），回复是单行 JSON，以 `## ` 开头，夹在普通日志里也能过滤：

```
host: info
dev : ## {"cmd":"info","ok":true,"bright":100,"vol":90,"heap":8332023,
           "uptime_ms":15231,"ip":"192.168.3.134","ssid":"...",
           "wifi":true,"config_ap":false,"app":"dsh"}
```

| 命令 | 说明 |
|---|---|
| `info` | 状态汇总（工具每 2 秒轮询一次） |
| `bright` / `bright 0-100` | 读 / 设背光 |
| `vol` / `vol 0-100` | 读 / 设音量 |
| `wifi status` / `wifi ap` / `wifi station` | Wi-Fi 状态、启动配置热点、回到站模式 |
| `test done` / `test decision` | 发一条示例通知（气泡 + 提示音） |
| `look <yaw> <pitch>` | 头部绝对角度（校准用） |
| `reboot` | 重启设备 |
| `help` | 命令列表 |

## 注意

- 烧录自动识别 esptool **v4/v5** 的命令名（`write_flash` / `write-flash`），已实测 v5.7.0 可用\n- **不要开串口的 DTR/RTS**：这块板子会把它们接到复位脚上。工具里已经固定关闭。
- Wi-Fi 断开时工具照常可用（走 USB 串口），恢复网络后再回 Station 模式。
- 波特率固定 115200（USB-CDC 下其实不敏感）。
