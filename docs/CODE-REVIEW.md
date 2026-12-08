# 代码审视：性能 / 溢出 / 重启风险（2026-12-08）

审视范围：`main/apps/app_dsh/*`（server / audio / ui / track / app）、`main/apps/common/shiroko/*`、`main/main.cpp`。
结论：**没有发现必然触发重启的逻辑**，但找到 6 处值得修的问题（其中 2 处是真风险），已全部修掉并上机验证。

---

## 一、已修（按风险排序）

| # | 位置 | 问题 | 风险 | 修法 |
|---|---|---|---|---|
| 1 | `app_dsh.cpp::post_decision` | 在 **LVGL 按钮回调**里做阻塞 HTTP POST（timeout 4s） | 点"批准"时 UI 冻结最多 4 秒；任务看门狗 10s 虽未设 panic，但会刷 WDT 报错 | 改成独立任务（6144 栈、优先级 4）执行 POST |
| 2 | `dsh_audio.cpp::set_volume` | HTTP 任务直接调 `codec->SetOutputVolume()`，此时音频 worker 可能正在 `OutputData()` | 并发访问 codec，理论上可崩溃/破音 | 只记录目标音量，由 worker 在下一段音频开始前应用 |
| 3 | `dsh_audio.cpp::play_pcm_now` | 每 512 采样 `std::vector` 新建一次 | 播放期间每秒上百次 malloc/free，堆抖动 | 复用同一个静态 chunk 缓冲（`resize` + `memcpy`） |
| 4 | `shiroko_avatar.cpp::update` | 每 tick（15fps）都 `lv_obj_align`，1px 抖动 | 每次 align 都让 240×240 区域失效 → 每秒约 15 次整图重绘 | 只在 `dy` 变化时才 align（Zzz 同理，只在浮动值变化时） |
| 5 | `app_dsh.cpp::onOpen` | 等 Wi-Fi 最多 10 秒，期间不喂狗 | 任务看门狗超时 10s（`CONFIG_TASK_WDT_TIMEOUT_S=10`，panic 未开）→ 日志刷 WDT | 循环里 `GetHAL().feedTheDog()` |
| 6 | `dsh_server.cpp` | `/state` 的 `body[320]` 装不下 256 字符的 info；`max_uri_handlers=8` 正好等于已注册路由数（加第 9 个会静默 404） | JSON 截断（不崩溃）／新路由失效 | `body[384]`、`max_uri_handlers=12` |

---

## 二、看过、判定安全（附依据）

| 检查项 | 判定 | 依据 |
|---|---|---|
| `read_body` 溢出 | 安全 | 上限 512 KB；`malloc(len+1)`，末尾写 `buf[len]='\0'`；recv 失败即 free 返回 |
| base64 解码缓冲 | 安全 | `cap = b64_len/4*3 + 4`，是标准上界；`mbedtls_base64_decode` 传入 cap |
| `note.pcm.assign` | 安全 | `heap_caps_malloc` 4 字节对齐，转 `int16_t*` 合法；`CONFIG_SPIRAM_USE_MALLOC=y`，大块走 PSRAM（实测 93k 采样 = 187 KB 正常） |
| `snprintf` 截断/下溢 | 安全 | `debug_info` 改成单次 `snprintf(out,len,...)`，没有 `len - used` 那种可下溢写法 |
| 帧索引越界 | 安全 | `kFrames[8]`，`_pose/_pending_pose` 由常量与 `%3/%4` 约束在 0..7 |
| `/shot` 内存泄漏 | 安全 | 所有路径 `lv_draw_buf_destroy`；发送失败 `break` 后仍补结束帧再释放 |
| 摄像头跟踪缓冲区 | 安全 | `_cur/_prev` 各 80×60=4.8 KB，`assign` 复用容量；整帧运动 >45% 直接忽略（防自激） |
| 中文字体 | 安全 | 气泡/按钮/状态都用 `shiroko::cjk_font()`，无缺字形问题 |
| 事件回调递归 | 安全 | `mark_activity()` 内部持锁，调用方（HTTP 任务/主循环/IMU 回调）都不持锁；已经确认不是递归锁 |

---

## 三、遗留风险（已知，未修，按需要再动）

1. **HTTP 端点无鉴权** —— 局域网内任何人都能 `/notify`（弹气泡+播报）、`/shot`（截屏）、`/volume`、`/brightness`。这是家用终端，暂时接受；要收紧的话加一个 token 头即可。
2. **`/shot` 会阻塞 LVGL 约 50 ms**（快照期间持锁），只用于调试，正常不调。
3. **音频队列深度 2**：连发超过 2 条会丢音频（设计如此，日志 `queue full, dropping audio`）。实测 10 连发不崩、堆稳定。
4. **`free()` 释放 `heap_caps_malloc(SPIRAM)` 指针**：IDF 里合法，但语义上应用 `heap_caps_free()`；不影响正确性。
5. **主循环被摄像头拖住**：跟踪窗口内每次采集 30–60 ms，若相机驱动卡死会拖慢主循环（看门狗 panic 未开，所以只会降级不会重启）。
6. **INT_WDT 800ms**：任何关中断超过 0.8 s 的操作会重启，目前代码里没有这种段。

---

## 四、实测数据（修完后的固件）

| 场景 | 结果 |
|---|---|
| 空闲 fps | 11.4–12.5 |
| 转向滑动瞬间 | ~9–11 |
| 摄像头跟踪窗口内 | ~5.7（6 秒窗口） |
| 10 连发通知 | 全部处理，无 panic / 无 WDT，`free sram` 稳定 82 KB，heap 8.06 MB |
| 单条通知上屏 | 0–12 ms（异步音频入队 0–6 ms） |
| 固件 | 4.74 MB / 6.19 MB（余 20%） |

---

## 五、若要继续加固，建议顺序

1. `/notify` 加共享 token（插件与设备各存一个），杜绝局域网误触发
2. 把 `dsh_track` 的采集放到独立任务，主循环只读结果（彻底消除主循环被拖的可能）
3. 音频队列改 4 深度 + 合并策略（连发时不丢，而是"最后一条生效"）
4. `/shot` 改成可选项（编译开关），出货固件不带
