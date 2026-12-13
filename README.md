# LLuvc · 安卓三路版

> 面向 **Meta Quest** 与 **PICO** 头显 · 三路 UVC 摄像头直推

把插在头显 USB-C 口上的 UVC 摄像头，以**原始 MJPEG** 低延迟推到局域网。
浏览器、VLC、OBS 直接打开即可。支持**同时三路**。

![界面](docs/ui-main.png)

---

## 直接安装

| 文件 | 说明 |
| --- | --- |
| `dist/LLuvc-release.apk` | 发布版，已签名，**优先用这个** |
| `dist/LLuvc-debug.apk` | 调试版，带 JNI 调试符号 |

侧载（Quest / PICO 通用）：

```bash
adb install -r dist/LLuvc-release.apk
```

- **Quest**：开发者模式打开 → `adb devices` 能看到设备 → 安装后出现在「未知来源」
- **PICO**：设置 → 通用 → 关于 → 连点版本号开开发者模式 → `adb install`

> 两份 APK 都只用 **Android Debug 证书**签名。侧载完全够用；
> 如果要上架商店，用自己的 keystore 重新签。

---

## 三路怎么用

1. 打开应用，默认已有**通道 1**。
2. 点 **`+ 添加通道`** 加到三路（最多三路）。
3. 每路各选一台摄像头 → **选分辨率** → **选帧率**（两级联动）。
4. 分别点每路的 **`开始采集`**，第一次会弹 USB 授权，勾选「默认使用」。
5. 同网电脑打开：

   ```
   一路：http://<头显IP>:8080/stream/1.mjpg
   二路：http://<头显IP>:8080/stream/2.mjpg
   三路：http://<头显IP>:8080/stream/3.mjpg
   ```

   `http://<头显IP>:8080/` —— 只显示已添加通道的预览页
   `http://<头显IP>:8080/status` —— JSON 状态（含每路订阅数、帧数）

`/stream.mjpg` 保留为一路的兼容地址。

删除通道（`−`，仅第 2/3 路可删）：该路停止，**后面的通道编号前移**，
原第三路继续采集、地址变成 `/stream/2.mjpg`。

### 行为开关

界面中部的三个开关对应上游同名选项，默认都关：

| 开关 | 作用 |
| --- | --- |
| 打开应用后自动开始传画面 | 有已授权设备时直接开流，不用手点 |
| 插入摄像头时自动打开应用 | 插上 UVC 设备唤起本应用 |
| 切到别的应用后继续传画面 | 持有 CPU + Wi-Fi 锁，配合前台服务常驻 |

---

## 为什么是 libusb 直连，而不是系统相机

这是本项目和「用 Camera2 打开摄像头」的根本区别，也是它能在 Quest / PICO 上跑起来的原因：

| | 系统相机栈（Camera2） | **本项目：UVC 直连** |
| --- | --- | --- |
| 依赖 | 厂商 HAL 必须把外部 UVC 暴露成 camera id | 只依赖内核 USB Host |
| Quest / PICO | 通常不暴露第三方 UVC | **可用** |
| 三路并发 | 受 HAL 限制 | 每路独立 USB 句柄 |
| 原始 MJPEG | 可能被强制转码 | **零转码直通** |

实现路径与主流 UVC 直连方案一致：`UsbDeviceConnection` 拿文件描述符 →
`ioctl(USBDEVFS_*)` 直接做控制传输与批量/等时传输 → 自己解析 UVC 描述符、
`VS_PROBE/VS_COMMIT` 协商格式、按 UVC Payload Header 装配帧。

---

## 构建

> ⚠️ **必须放在纯 ASCII 路径下构建。**
> AGP 会拒绝含中文的工程路径（`Your project path contains non-ASCII characters`）。
> 如果仓库在中文目录里，先复制到例如 `J:\android\LLuvc`。

```bat
build.bat debug      :: assembleDebug
build.bat release    :: assembleRelease
build.bat test       :: 单元测试
```

工具链（脚本里有默认值，可用环境变量覆盖）：

| 组件 | 版本 |
| --- | --- |
| JDK | 21（AGP 8.2 不支持 JDK 25） |
| Gradle | 8.2 |
| AGP | 8.2.2 |
| Kotlin | 1.9.22 |
| compileSdk / targetSdk / minSdk | 34 / 32 / 29 |
| NDK | 26.3.11579264 |
| ABI | arm64-v8a |

---

## 结构

```
app/src/main/
  java/com/lluvc/app/
    MainActivity.kt          三路界面、USB 授权、预览
    ChannelManager.kt        三路编排：分配/开流/停流/路由表
    ChannelSlot.kt           单路状态 + 独立 USB 会话
    StreamModes.kt           分辨率/帧率两级选择模型
    UvcNative.kt             JNI 声明（24 个方法）
    UvcDeviceFinder.kt       UVC 设备识别（class 0x0E / subclass 1+2）
    HttpStreamController.kt  HTTP 生命周期与端口持久化
    NetworkAddresses.kt      可访问地址分层（局域网优先）
    CaptureService.kt        前台服务 + 通知栏停止
    KeepAliveLocks.kt        CPU / Wi-Fi 保活锁
    CaptureKeepAlive.kt      保活意图持久化
    AutoStartPrefs.kt        自动开始开关
    UsbAutoLaunch.kt         插入设备自动唤起
  cpp/
    uvc_engine.cpp           UVC 协议：描述符解析、PROBE/COMMIT、帧装配、等时/批量传输
    frame_pipeline.cpp       三路独立帧槽（drop-old，零拷贝快路径）
    capture_manager.cpp      每路一个采集线程 + 帧率限速
    jpeg_encoder.cpp         YUV→JPEG 编码器（自研，零依赖）
    http_server.cpp          HTTP MJPEG 服务与 /stream/1..3 路由
    jni_bridge.cpp           JNI 出口
  res/                       布局、字符串、USB 设备过滤器
app/src/test/                单元测试（17 项）
```

---

## 和上游的对照

| 上游能力 | 本版本 |
| --- | --- |
| 枚举/打开 UVC、协商 MJPEG | ✅ UVC 直连（`VS_PROBE`/`VS_COMMIT`） |
| 原生 MJPEG 直通不转码 | ✅ |
| HTTP MJPEG `multipart/x-mixed-replace` | ✅ 自研 socket 服务，boundary 一致 |
| `/stream.mjpg`、`/`、`/status` | ✅ |
| 改端口、按网卡列地址并复制 | ✅ |
| 本机预览（默认关） | ✅ |
| 前台服务 + 通知停止 | ✅ |
| 插入摄像头唤起应用 | ✅ `USB_DEVICE_ATTACHED` intent-filter |
| **单路** | **三路**：`/stream/1..3.mjpg` |
| — | 增删通道、编号自动前移、同设备不可重复分配、三路独立缓冲/订阅/计数 |

差异：上游用 libuvc + libhv + vcpkg；本版本把 UVC 协议与 HTTP 服务都自己实现，
**零第三方 native 依赖**，只链 `log` / `android` / `c++_shared`。

---

## 已知限制

- 只编译 **arm64-v8a**（Quest 2/3、PICO 4 都是 arm64）。
- **传输方式**：有 bulk 端点时优先 bulk（更省 CPU），只有 iso 端点时自动切等时传输
  （8 个 URB × 32 包）。两种都已实现，无需手动选择。
- 部分相机插入后会同时出现音频接口，应用只取视频流。
- 明文 http，本来就是局域网自用，不要把地址发到公网。
- **真机未验证**：本机构建环境没有 Quest/PICO 设备与可用 UVC 摄像头，
  描述符解析与带宽表现需在真机确认，详见 [构建与验证记录](docs/构建与验证记录.md)。

---

## 许可

上游是 AGPL-3.0。本仓库是对其功能的独立复刻实现（未复制上游源码），
同样以 **AGPL-3.0** 释出。
