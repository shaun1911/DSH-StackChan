#!/usr/bin/env python3
"""DSH-StackChan 桌面管理工具（PySide6 + 串口）。

设备固件现在是纯 DSH 单 app 镜像，屏幕上没有 Setup 了，所以 Wi-Fi、亮度、音量、
提示测试这些全部走 USB 串口控制台（固件 dsh_console.cpp）：

    host: info
    dev : ## {"cmd":"info","ok":true,...}

运行：

    pip install PySide6
    python dsh_admin.py            # 默认 COM3，115200
    python dsh_admin.py COM5
"""

from __future__ import annotations

import json
import struct
import sys
import time
import urllib.error
import urllib.request
from dataclasses import dataclass, field

from PySide6.QtCore import QObject, QProcess, Qt, QThread, QTimer, Signal, Slot
from PySide6.QtGui import QFont, QImage, QPixmap, QTextCursor
from PySide6.QtSerialPort import QSerialPort, QSerialPortInfo
from PySide6.QtWidgets import (
    QApplication,
    QComboBox,
    QFileDialog,
    QFormLayout,
    QLineEdit,
    QGroupBox,
    QHBoxLayout,
    QLabel,
    QMainWindow,
    QMessageBox,
    QPlainTextEdit,
    QPushButton,
    QSlider,
    QSpinBox,
    QTabWidget,
    QVBoxLayout,
    QWidget,
)

BAUD = 115200
POLL_MS = 2000

STYLE = """
QMainWindow, QWidget { background: #12161d; color: #e6ecf5; }
QGroupBox { border: 1px solid #2a3444; border-radius: 8px; margin-top: 10px; padding: 8px; }
QGroupBox::title { subcontrol-origin: margin; left: 10px; padding: 0 4px; color: #8fb8ff; }
QPushButton { background: #1d2634; border: 1px solid #33425a; border-radius: 6px; padding: 6px 12px; }
QPushButton:hover { background: #25324a; }
QPushButton:disabled { color: #5b6779; border-color: #263041; }
QPushButton#primary { background: #2b6cf6; border-color: #2b6cf6; color: white; font-weight: 600; }
QPushButton#primary:hover { background: #3d7bff; }
QComboBox, QSpinBox { background: #1a2130; border: 1px solid #33425a; border-radius: 6px; padding: 4px 8px; }
QSlider::groove:horizontal { height: 6px; background: #1d2634; border-radius: 3px; }
QSlider::handle:horizontal { width: 16px; margin: -6px 0; border-radius: 8px; background: #2b6cf6; }
QPlainTextEdit { background: #0d1117; border: 1px solid #2a3444; border-radius: 6px; font-family: Consolas, monospace; }
QTabWidget::pane { border: 1px solid #2a3444; border-radius: 8px; }
QTabBar::tab { background: #161d28; padding: 8px 16px; border-top-left-radius: 6px; border-top-right-radius: 6px; }
QTabBar::tab:selected { background: #22304a; color: #cfe0ff; }
QLabel#hint { color: #7d8ba1; }
QLabel#value { color: #9fd2ff; font-weight: 600; }
"""


@dataclass
class DeviceState:
    bright: int = -1
    vol: int = -1
    heap: int = -1
    uptime_ms: int = -1
    ip: str = ""
    ssid: str = ""
    wifi: bool = False
    config_ap: bool = False
    raw: dict = field(default_factory=dict)


class SerialWorker(QObject):
    """Owns the port on a worker thread; UI only talks to it through signals."""

    opened = Signal(str)
    closed = Signal()
    failed = Signal(str)
    raw_line = Signal(str)
    reply = Signal(dict)
    state = Signal(object)

    def __init__(self) -> None:
        super().__init__()
        self._port: QSerialPort | None = None
        self._poll: QTimer | None = None
        self._buf = b""

    @Slot()
    def init(self) -> None:
        """Create Qt children in the worker thread (called on QThread.started)."""
        self._port = QSerialPort(self)
        self._port.readyRead.connect(self._on_ready_read)
        self._port.errorOccurred.connect(self._on_error)
        self._poll = QTimer(self)
        self._poll.setInterval(POLL_MS)
        self._poll.timeout.connect(lambda: self.send("info"))

    @Slot(str)
    def open(self, name: str) -> None:
        if self._port is None or self._poll is None:
            self.init()
        assert self._port is not None and self._poll is not None
        if self._port.isOpen():
            self._port.close()
        self._port.setPortName(name)
        self._port.setBaudRate(BAUD)
        self._port.setDataBits(QSerialPort.DataBits.Data8)
        self._port.setParity(QSerialPort.Parity.NoParity)
        self._port.setStopBits(QSerialPort.StopBits.OneStop)
        self._port.setFlowControl(QSerialPort.FlowControl.NoFlowControl)
        # Never toggle DTR/RTS: on this board they reset the ESP32-S3.
        if not self._port.open(QSerialPort.OpenModeFlag.ReadWrite):
            self.failed.emit(f"打开 {name} 失败：{self._port.errorString()}")
            return
        self._buf = b""
        self._poll.start()
        self.opened.emit(name)
        QTimer.singleShot(200, lambda: self.send("help"))
        QTimer.singleShot(400, lambda: self.send("info"))

    @Slot()
    def close(self) -> None:
        if self._poll is not None:
            self._poll.stop()
        if self._port is not None and self._port.isOpen():
            self._port.close()
        self.closed.emit()

    @Slot(str)
    def send(self, line: str) -> None:
        if self._port is None or not self._port.isOpen():
            return
        self._port.write((line.strip() + "\r\n").encode("utf-8"))

    def _on_ready_read(self) -> None:
        assert self._port is not None
        self._buf += bytes(self._port.readAll())
        while b"\n" in self._buf:
            raw, self._buf = self._buf.split(b"\n", 1)
            text = raw.decode("utf-8", "replace").rstrip("\r")
            if not text:
                continue
            if text.startswith("## "):
                try:
                    payload = json.loads(text[3:])
                except json.JSONDecodeError:
                    self.raw_line.emit(text)
                    continue
                self.reply.emit(payload)
                if payload.get("cmd") == "info":
                    st = DeviceState(
                        bright=payload.get("bright", -1),
                        vol=payload.get("vol", -1),
                        heap=payload.get("heap", -1),
                        uptime_ms=payload.get("uptime_ms", -1),
                        ip=payload.get("ip", ""),
                        ssid=payload.get("ssid", ""),
                        wifi=bool(payload.get("wifi", False)),
                        config_ap=bool(payload.get("config_ap", False)),
                        raw=payload,
                    )
                    self.state.emit(st)
            else:
                self.raw_line.emit(text)

    def _on_error(self, err: QSerialPort.SerialPortError) -> None:
        assert self._port is not None
        if err in (
            QSerialPort.SerialPortError.ResourceError,
            QSerialPort.SerialPortError.DeviceNotFoundError,
            QSerialPort.SerialPortError.PermissionError,
        ):
            self.failed.emit(self._port.errorString())


class HttpWorker(QObject):
    """LAN side of the device (port 8099): health, screenshots, notifications."""

    result = Signal(str, object)   # (op, payload dict)
    failed = Signal(str, str)      # (op, error text)
    frame = Signal(QImage)         # decoded screenshot

    def _request(self, op: str, url: str, data: dict | None = None, raw: bool = False) -> None:
        try:
            body = None
            headers = {}
            if data is not None:
                body = json.dumps(data, ensure_ascii=False).encode("utf-8")
                headers["content-type"] = "application/json"
            req = urllib.request.Request(url, data=body, headers=headers,
                                         method="POST" if body else "GET")
            with urllib.request.urlopen(req, timeout=6) as resp:
                if raw:
                    info = json.loads(resp.headers.get("X-Shot-Info", "{}"))
                    payload = resp.read()
                    img = self._decode_rgb565(payload, info)
                    if img is None or img.isNull():
                        self.failed.emit(op, "截图解码失败")
                    else:
                        self.frame.emit(img)
                    return
                payload = json.loads(resp.read().decode("utf-8", "replace"))
                self.result.emit(op, payload)
        except urllib.error.HTTPError as exc:
            self.failed.emit(op, f"HTTP {exc.code}")
        except Exception as exc:  # noqa: BLE001 - surface anything to the UI
            self.failed.emit(op, str(exc))

    @staticmethod
    def _decode_rgb565(raw: bytes, info: dict) -> QImage | None:
        w, h, stride = int(info.get("w", 320)), int(info.get("h", 240)), int(info.get("stride", 640))
        if len(raw) < stride * h:
            return None
        img = QImage(w, h, QImage.Format.Format_RGB32)
        for y in range(h):
            row = raw[y * stride: y * stride + w * 2]
            for x in range(w):
                lo, hi = row[2 * x], row[2 * x + 1]
                v = (hi << 8) | lo
                r = ((v >> 11) & 0x1F) * 255 // 31
                g = ((v >> 5) & 0x3F) * 255 // 63
                b = (v & 0x1F) * 255 // 31
                img.setPixel(x, y, (0xFF << 24) | (r << 16) | (g << 8) | b)
        return img

    @Slot(str)
    def health(self, base: str) -> None:
        self._request("health", f"{base}/health")

    @Slot(str)
    def shot(self, base: str) -> None:
        self._request("shot", f"{base}/shot", raw=True)

    @Slot(str, dict)
    def post(self, base_and_path: str, payload: dict) -> None:
        op, _, path = base_and_path.partition("|")
        self._request(op, f"{path}", payload)

class AdminWindow(QMainWindow):
    open_requested = Signal(str)
    close_requested = Signal()
    send_requested = Signal(str)

    def __init__(self, default_port: str) -> None:
        super().__init__()
        self.setWindowTitle("DSH-StackChan 管理工具")
        self.resize(900, 620)
        self._connected = False
        self._state = DeviceState()

        self._thread = QThread(self)
        self._worker = SerialWorker()
        self._worker.moveToThread(self._thread)
        self._thread.started.connect(self._worker.init)
        self._thread.start()
        self.open_requested.connect(self._worker.open)
        self.close_requested.connect(self._worker.close)
        self.send_requested.connect(self._worker.send)
        self._worker.opened.connect(self._on_opened)
        self._worker.closed.connect(self._on_closed)
        self._worker.failed.connect(self._on_failed)
        self._worker.raw_line.connect(self._on_raw)
        self._worker.reply.connect(self._on_reply)
        self._worker.state.connect(self._on_state)

        self._http_thread = QThread(self)
        self._http = HttpWorker()
        self._http.moveToThread(self._http_thread)
        self._http_thread.start()
        self._http.result.connect(self._on_http_result)
        self._http.failed.connect(self._on_http_failed)
        self._http.frame.connect(self._on_http_frame)
        self._last_ip = ""

        self._build_ui(default_port)

    # ---------------- UI ----------------
    def _build_ui(self, default_port: str) -> None:
        root = QWidget()
        outer = QVBoxLayout(root)

        conn = QGroupBox("连接")
        row = QHBoxLayout(conn)
        self.port_box = QComboBox()
        self._reload_ports(default_port)
        refresh = QPushButton("刷新")
        refresh.clicked.connect(lambda: self._reload_ports(default_port))
        self.btn_connect = QPushButton("连接")
        self.btn_connect.setObjectName("primary")
        self.btn_connect.clicked.connect(self._toggle)
        self.lbl_conn = QLabel("未连接")
        self.lbl_conn.setObjectName("hint")
        row.addWidget(QLabel("串口"))
        row.addWidget(self.port_box, 1)
        row.addWidget(refresh)
        row.addWidget(self.btn_connect)
        row.addWidget(self.lbl_conn)
        outer.addWidget(conn)

        self.tabs = QTabWidget()
        self.tabs.addTab(self._tab_overview(), "概览")
        self.tabs.addTab(self._tab_display(), "显示")
        self.tabs.addTab(self._tab_audio(), "音频")
        self.tabs.addTab(self._tab_network(), "网络")
        self.tabs.addTab(self._tab_tests(), "测试")
        self.tabs.addTab(self._tab_lan(), "局域网面板")
        self.tabs.addTab(self._tab_flash(), "烧录")
        self.tabs.addTab(self._tab_log(), "日志")
        outer.addWidget(self.tabs, 1)

        self.setCentralWidget(root)
        self.setStyleSheet(STYLE)

    def _tab_overview(self) -> QWidget:
        w = QWidget()
        lay = QVBoxLayout(w)
        box = QGroupBox("设备状态")
        form = QFormLayout(box)
        self.lbl_ip = QLabel("-")
        self.lbl_ssid = QLabel("-")
        self.lbl_wifi = QLabel("-")
        self.lbl_heap = QLabel("-")
        self.lbl_uptime = QLabel("-")
        for lbl in (self.lbl_ip, self.lbl_ssid, self.lbl_wifi, self.lbl_heap, self.lbl_uptime):
            lbl.setObjectName("value")
        form.addRow("IP 地址", self.lbl_ip)
        form.addRow("Wi-Fi", self.lbl_wifi)
        form.addRow("SSID", self.lbl_ssid)
        form.addRow("空闲内存", self.lbl_heap)
        form.addRow("运行时长", self.lbl_uptime)
        lay.addWidget(box)
        hint = QLabel("每 2 秒自动读取一次。命令走 USB 串口，Wi-Fi 断开也能用。")
        hint.setObjectName("hint")
        lay.addWidget(hint)
        lay.addStretch(1)
        return w

    def _tab_display(self) -> QWidget:
        w = QWidget()
        lay = QVBoxLayout(w)
        box = QGroupBox("屏幕亮度")
        row = QVBoxLayout(box)
        self.slider_bright = QSlider()
        self.slider_bright.setRange(0, 100)
        self.slider_bright.setValue(100)
        self.lbl_bright = QLabel("100")
        self.lbl_bright.setObjectName("value")
        line = QHBoxLayout()
        line.addWidget(self.slider_bright, 1)
        line.addWidget(self.lbl_bright)
        row.addLayout(line)
        apply_btn = QPushButton("应用亮度")
        apply_btn.clicked.connect(self._apply_bright)
        row.addWidget(apply_btn)
        lay.addWidget(box)
        hint = QLabel("屏保（60 秒无事件）会把背光压到 8 并叠暗幕；改动亮度会顺便唤醒屏幕。")
        hint.setObjectName("hint")
        lay.addWidget(hint)
        lay.addStretch(1)
        return w

    def _tab_audio(self) -> QWidget:
        w = QWidget()
        lay = QVBoxLayout(w)
        box = QGroupBox("喇叭音量")
        row = QVBoxLayout(box)
        self.slider_vol = QSlider()
        self.slider_vol.setRange(0, 100)
        self.slider_vol.setValue(90)
        self.lbl_vol = QLabel("90")
        self.lbl_vol.setObjectName("value")
        line = QHBoxLayout()
        line.addWidget(self.slider_vol, 1)
        line.addWidget(self.lbl_vol)
        row.addLayout(line)
        apply_btn = QPushButton("应用音量")
        apply_btn.clicked.connect(self._apply_vol)
        row.addWidget(apply_btn)
        lay.addWidget(box)

        test = QGroupBox("本机发声测试")
        trow = QHBoxLayout(test)
        b1 = QPushButton("测试完成提示")
        b1.clicked.connect(lambda: self._quick_test("done"))
        b2 = QPushButton("测试待确认提示")
        b2.clicked.connect(lambda: self._quick_test("decision"))
        trow.addWidget(b1)
        trow.addWidget(b2)
        lay.addWidget(test)
        hint = QLabel("语音由 PC 端 DSH 插件合成后推流；这里只测提示音 + 气泡。")
        hint.setObjectName("hint")
        lay.addWidget(hint)
        lay.addStretch(1)
        return w

    def _tab_network(self) -> QWidget:
        w = QWidget()
        lay = QVBoxLayout(w)
        box = QGroupBox("Wi-Fi 配置")
        blay = QVBoxLayout(box)
        self.lbl_net = QLabel("未读取")
        self.lbl_net.setObjectName("value")
        blay.addWidget(self.lbl_net)
        row = QHBoxLayout()
        b_status = QPushButton("读取状态")
        b_status.clicked.connect(lambda: self._send("wifi status"))
        b_ap = QPushButton("启动配置 AP")
        b_ap.clicked.connect(self._start_ap)
        b_station = QPushButton("回到 Station")
        b_station.clicked.connect(self._back_station)
        row.addWidget(b_status)
        row.addWidget(b_ap)
        row.addWidget(b_station)
        blay.addLayout(row)
        lay.addWidget(box)
        hint = QLabel(
            "更换 Wi-Fi：点「启动配置 AP」→ 用手机/电脑连上设备发出的热点 →\n"
            "浏览器打开 http://192.168.4.1 填写新 Wi-Fi → 完成后点「回到 Station」。"
        )
        hint.setObjectName("hint")
        lay.addWidget(hint)
        lay.addStretch(1)
        return w

    def _tab_tests(self) -> QWidget:
        w = QWidget()
        lay = QVBoxLayout(w)
        box = QGroupBox("头部姿态校准")
        form = QFormLayout(box)
        self.spin_yaw = QSpinBox()
        self.spin_yaw.setRange(-45, 45)
        self.spin_pitch = QSpinBox()
        self.spin_pitch.setRange(0, 60)
        self.spin_pitch.setValue(30)
        form.addRow("Yaw (°)", self.spin_yaw)
        form.addRow("Pitch (°)", self.spin_pitch)
        look = QPushButton("转到该姿态")
        look.clicked.connect(lambda: self._send(f"look {self.spin_yaw.value()} {self.spin_pitch.value()}"))
        form.addRow(look)
        lay.addWidget(box)

        box2 = QGroupBox("维护")
        row = QHBoxLayout(box2)
        reboot = QPushButton("重启设备")
        reboot.clicked.connect(self._reboot)
        row.addWidget(reboot)
        row.addStretch(1)
        lay.addWidget(box2)
        lay.addStretch(1)
        return w

    def _tab_lan(self) -> QWidget:
        w = QWidget()
        lay = QVBoxLayout(w)

        conn = QGroupBox("设备地址")
        row = QHBoxLayout(conn)
        self.edit_ip = QLineEdit()
        self.edit_ip.setPlaceholderText("192.168.1.100")
        ping = QPushButton("测试连接")
        ping.clicked.connect(self._lan_ping)
        row.addWidget(QLabel("IP"))
        row.addWidget(self.edit_ip, 1)
        row.addWidget(ping)
        lay.addWidget(conn)
        self._lan_state = QLabel("未测试")
        self._lan_state.setObjectName("hint")
        lay.addWidget(self._lan_state)

        shot_box = QGroupBox("屏幕截图")
        sl = QVBoxLayout(shot_box)
        self.shot_view = QLabel("点「抓取截图」")
        self.shot_view.setAlignment(self.shot_view.alignment())
        self.shot_view.setMinimumHeight(240)
        self.shot_view.setStyleSheet("background:#0d1117; border:1px solid #2a3444; border-radius:6px;")
        sl.addWidget(self.shot_view)
        btn_shot = QPushButton("抓取截图")
        btn_shot.clicked.connect(self._lan_shot)
        sl.addWidget(btn_shot)
        lay.addWidget(shot_box)

        note = QGroupBox("直发通知")
        form = QFormLayout(note)
        self.edit_title = QLineEdit("已完成")
        self.edit_text = QLineEdit("手动测试")
        self.edit_kind = QComboBox()
        self.edit_kind.addItems(["task_done", "need_decision", "info"])
        form.addRow("类型", self.edit_kind)
        form.addRow("标题", self.edit_title)
        form.addRow("文字", self.edit_text)
        send = QPushButton("发送")
        send.clicked.connect(self._lan_notify)
        form.addRow(send)
        lay.addWidget(note)
        lay.addStretch(1)
        return w

    def _tab_flash(self) -> QWidget:
        w = QWidget()
        lay = QVBoxLayout(w)

        box = QGroupBox("固件")
        form = QFormLayout(box)
        row = QHBoxLayout()
        self.edit_bin = QLineEdit()
        self.edit_bin.setPlaceholderText("选择 .bin")
        pick = QPushButton("浏览…")
        pick.clicked.connect(self._pick_bin)
        row.addWidget(self.edit_bin, 1)
        row.addWidget(pick)
        form.addRow("镜像", row)

        self.combo_offset = QComboBox()
        self.combo_offset.addItems([
            "整片镜像 @ 0x0（DSH-StackChan-full.bin）",
            "仅 app @ 0x20000（stack-chan.bin）",
        ])
        form.addRow("烧录位置", self.combo_offset)
        lay.addWidget(box)

        box2 = QGroupBox("烧录")
        bl = QVBoxLayout(box2)
        self.btn_flash = QPushButton("开始烧录")
        self.btn_flash.setObjectName("primary")
        self.btn_flash.clicked.connect(self._start_flash)
        self.lbl_flash = QLabel("空闲")
        self.lbl_flash.setObjectName("hint")
        bl.addWidget(self.btn_flash)
        bl.addWidget(self.lbl_flash)
        lay.addWidget(box2)

        hint = QLabel(
            "烧录会占用串口并重启设备，期间请勿拔线。\n"
            "工具调用 `python -m esptool`，需要 pip install esptool。"
        )
        hint.setObjectName("hint")
        lay.addWidget(hint)
        lay.addStretch(1)
        return w

    def _pick_bin(self) -> None:
        path, _ = QFileDialog.getOpenFileName(self, "选择固件", "", "Firmware (*.bin);;All files (*)")
        if path:
            self.edit_bin.setText(path)

    def _lan_base(self) -> str | None:
        ip = self.edit_ip.text().strip() or self._last_ip
        if not ip:
            QMessageBox.information(self, "没有地址", "先连接串口自动读取 IP，或手动填写设备 IP。")
            return None
        return f"http://{ip}:8099"

    def _lan_ping(self) -> None:
        base = self._lan_base()
        if base:
            self._http.health(base)

    def _lan_shot(self) -> None:
        base = self._lan_base()
        if base:
            self.shot_view.setText("抓取中…")
            self._http.shot(base)

    def _lan_notify(self) -> None:
        base = self._lan_base()
        if not base:
            return
        payload = {
            "kind": self.edit_kind.currentText(),
            "title": self.edit_title.text(),
            "text": self.edit_text.text(),
            "tone": True,
        }
        self._http._request("notify", f"{base}/notify", payload)

    def _start_flash(self) -> None:
        path = self.edit_bin.text().strip()
        if not path:
            QMessageBox.warning(self, "缺少镜像", "先选择一个 .bin 文件。")
            return
        port = self.port_box.currentText().strip()
        if not port:
            QMessageBox.warning(self, "缺少串口", "请在顶部选择串口。")
            return
        if self._connected:
            self.close_requested.emit()
            self._on_raw("[host] 烧录前先断开串口")
        offset = "0x20000" if "0x20000" in self.combo_offset.currentText() else "0x0"
        if QMessageBox.question(
            self, "确认烧录", f"将 {path}\n烧到 {port} @ {offset}，设备会重启。继续？"
        ) != QMessageBox.StandardButton.Yes:
            return

        sub = self._flash_subcommand()
        if sub is None:
            QMessageBox.warning(
                self, "缺少 esptool",
                "当前 Python 没有 esptool。请先运行：\n\n    pip install esptool",
            )
            return
        self._flash = QProcess(self)
        self._flash.setProcessChannelMode(QProcess.ProcessChannelMode.MergedChannels)
        self._flash.readyReadStandardOutput.connect(self._flash_output)
        self._flash.finished.connect(self._flash_done)
        self._flash.start(
            sys.executable,
            ["-m", "esptool", "--chip", "esp32s3", "-p", port, "-b", "460800",
             sub, offset, path],
        )
        self.btn_flash.setEnabled(False)
        self.lbl_flash.setText("烧录中…")
        self.tabs.setCurrentIndex(6)

    def _flash_subcommand(self) -> str | None:
        """esptool v5 renamed the verb to `write-flash`; v4 uses `write_flash`."""
        probe = QProcess(self)
        probe.start(sys.executable, ["-m", "esptool", "--help"])
        if not probe.waitForFinished(6000) or probe.exitCode() != 0:
            return None
        text = bytes(probe.readAllStandardOutput()).decode("utf-8", "replace")
        if "write-flash" in text:
            return "write-flash"
        if "write_flash" in text:
            return "write_flash"
        # esptool exists but the help text is unexpected: assume v5 naming.
        return "write-flash"

    def _flash_output(self) -> None:
        if not hasattr(self, "_flash") or self._flash is None:
            return
        text = bytes(self._flash.readAllStandardOutput()).decode("utf-8", "replace")
        for line in text.splitlines():
            if line.strip():
                self._on_raw(f"[flash] {line.rstrip()}")

    def _flash_done(self, code: int, _status) -> None:
        self.btn_flash.setEnabled(True)
        ok = code == 0
        self.lbl_flash.setText("烧录成功，设备已重启" if ok else f"烧录失败（exit {code}）")
        self._flash = None

    def _on_http_result(self, op: str, payload: object) -> None:
        if op == "health" and isinstance(payload, dict):
            self._on_raw(f"[lan] health: {json.dumps(payload, ensure_ascii=False)}")
            self._lan_state.setText(f"在线 · 背光 {payload.get('level')} · 音量 {payload.get('vol')}")
        elif op == "notify":
            self._on_raw(f"[lan] notify: {payload}")
        else:
            self._on_raw(f"[lan] {op}: {payload}")

    def _on_http_failed(self, op: str, why: str) -> None:
        self._on_raw(f"[lan] {op} 失败: {why}")
        if op == "shot":
            self.shot_view.setText("抓取失败")

    def _on_http_frame(self, img: QImage) -> None:
        self.shot_view.setPixmap(QPixmap.fromImage(img).scaled(
            self.shot_view.width(), self.shot_view.height(),
            Qt.AspectRatioMode.KeepAspectRatio, Qt.TransformationMode.SmoothTransformation))
        self._on_raw(f"[lan] screenshot {img.width()}x{img.height()}")
    def _tab_log(self) -> QWidget:
        w = QWidget()
        lay = QVBoxLayout(w)
        self.log = QPlainTextEdit()
        self.log.setReadOnly(True)
        self.log.setMaximumBlockCount(4000)
        lay.addWidget(self.log, 1)
        row = QHBoxLayout()
        clear = QPushButton("清空")
        clear.clicked.connect(self.log.clear)
        row.addWidget(clear)
        row.addStretch(1)
        lay.addLayout(row)
        return w

    # ---------------- behaviour ----------------
    def _reload_ports(self, default_port: str) -> None:
        self.port_box.clear()
        ports = [p.portName() for p in QSerialPortInfo.availablePorts()]
        self.port_box.addItems(ports)
        if default_port in ports:
            self.port_box.setCurrentText(default_port)
        elif ports:
            self.port_box.setCurrentIndex(0)

    def _toggle(self) -> None:
        if self._connected:
            self.close_requested.emit()
            return
        name = self.port_box.currentText().strip()
        if not name:
            QMessageBox.warning(self, "没有串口", "未发现可用串口，请插好 USB 线后点刷新。")
            return
        self.lbl_conn.setText(f"连接 {name} …")
        self.open_requested.emit(name)

    def _send(self, line: str) -> None:
        if not self._connected:
            QMessageBox.information(self, "未连接", "请先点「连接」。")
            return
        self.send_requested.emit(line)

    def _apply_bright(self) -> None:
        self._send(f"bright {self.slider_bright.value()}")

    def _apply_vol(self) -> None:
        self._send(f"vol {self.slider_vol.value()}")

    def _quick_test(self, kind: str) -> None:
        self._send(f"test {kind}")
        self.tabs.setCurrentIndex(5)

    def _start_ap(self) -> None:
        self._send("wifi ap")
        QMessageBox.information(
            self,
            "配置 AP 已启动",
            "设备现在会广播一个热点（SSID 见日志里的 ap_ssid）。\n"
            "连上后打开 http://192.168.4.1 填写 Wi-Fi，完成后回来点「回到 Station」。",
        )

    def _back_station(self) -> None:
        self._send("wifi station")

    def _reboot(self) -> None:
        if QMessageBox.question(self, "确认", "确定重启设备？") == QMessageBox.StandardButton.Yes:
            self._send("reboot")

    def _on_opened(self, name: str) -> None:
        self._connected = True
        self.btn_connect.setText("断开")
        self.lbl_conn.setText(f"已连接 {name}")
        self._on_raw(f"[host] 已连接 {name}")

    def _on_closed(self) -> None:
        self._connected = False
        self.btn_connect.setText("连接")
        self.lbl_conn.setText("未连接")
        self._on_raw("[host] 已断开")

    def _on_failed(self, why: str) -> None:
        self._connected = False
        self.btn_connect.setText("连接")
        self.lbl_conn.setText("连接失败")
        self._on_raw(f"[host] {why}")

    def _on_raw(self, line: str) -> None:
        self.log.appendPlainText(line)

    def _on_reply(self, payload: dict) -> None:
        cmd = payload.get("cmd", "?")
        if cmd == "wifi":
            if payload.get("ok"):
                self.lbl_net.setText(
                    f"connected={payload.get('connected')}  ssid={payload.get('ssid')}"
                    f"  ip={payload.get('ip')}  config_ap={payload.get('config_ap')}"
                    f"  ap_ssid={payload.get('ap_ssid', '')}"
                )
            else:
                self.lbl_net.setText(f"失败：{payload.get('error')}")
        elif cmd == "bright" and "bright" in payload:
            self.slider_bright.setValue(int(payload["bright"]))
            self.lbl_bright.setText(str(payload["bright"]))
        elif cmd == "vol" and "vol" in payload:
            self.slider_vol.setValue(int(payload["vol"]))
            self.lbl_vol.setText(str(payload["vol"]))

    def _on_state(self, st: DeviceState) -> None:
        self._state = st
        self.lbl_ip.setText(st.ip or "-")
        self.lbl_ssid.setText(st.ssid or "-")
        self.lbl_wifi.setText("已连接" if st.wifi else ("配置模式" if st.config_ap else "未连接"))
        self.lbl_heap.setText(f"{st.heap / 1024 / 1024:.2f} MB" if st.heap > 0 else "-")
        if st.uptime_ms > 0:
            sec = st.uptime_ms // 1000
            self.lbl_uptime.setText(f"{sec // 3600}:{sec % 3600 // 60:02d}:{sec % 60:02d}")
        if st.ip and st.ip != self._last_ip:
            self._last_ip = st.ip
            if not self.edit_ip.text().strip():
                self.edit_ip.setText(st.ip)
        if st.bright >= 0:
            self.slider_bright.setValue(st.bright)
            self.lbl_bright.setText(str(st.bright))
        if st.vol >= 0:
            self.slider_vol.setValue(st.vol)
            self.lbl_vol.setText(str(st.vol))

    def closeEvent(self, event) -> None:  # noqa: N802 (Qt API)
        self.close_requested.emit()
        self._thread.quit()
        self._thread.wait(1500)
        self._http_thread.quit()
        self._http_thread.wait(1500)
        super().closeEvent(event)


def main() -> int:
    default_port = sys.argv[1] if len(sys.argv) > 1 else "COM3"
    app = QApplication(sys.argv)
    app.setApplicationName("DSH-StackChan Admin")
    win = AdminWindow(default_port)
    win.show()
    return app.exec()


if __name__ == "__main__":
    sys.exit(main())

