# LPZ Framegen 简体中文 + 待机增强修复版

本仓库基于上游 [Lilpez/LPZ-Framegen](https://github.com/Lilpez/LPZ-Framegen)（`v1.3.4`，GPL-3.0-or-later）制作，同步上游 `v1.3.4` 全部新特性与 `lossless.pack` 兼容能力，并叠加了主动式待机生命周期管理、LeonidaLoader 手柄链兼容及全界面简体中文本地化：

## 核心特性

### 1. 同步上游 `v1.3.4` 全部新特性与修复
- **原生 1440p / 1080p 输出支持**（由 thegl0w 移植）：在「更多设置 → 输出分辨率」中支持 **自动 / 4K / 1440p / 1080p**（支持 SDR 与 HDR）。
- **HDR 首启即准确识别**：首次启动即可读取 PS5 注册表 HDR 状态。
- **更多实用改进**：移除会带来拖影和噪点的动态模糊选项、修复启动偶发噪点方块 / GPU Fault（过滤损坏纹理描述符）、32.5 ms 帧率下限（避免与其他 60 FPS 补丁冲突）、多手柄按键合并防闪烁、FW 10.20 系统通知兜底、`config.txt` 原子保存，以及更新不再重置 Lossless 选择。

### 2. 主动式 PS5 待机修复 + LeonidaLoader 共存（源自 PR #95）
在原版被动等待 `SSTOP` 静默的基础上，进一步通过纯原生 `libkernel` EventFlag 实现零固件偏移的主动管理：
- **仅在电源待机/关机事件触发卸载**：每 20 ms 轮询 `SceSystemStateMgrInfo` / `SceSystemStateMgrStatus`，日常按 PS 键回主页、切控制中心、打开 Payload Manager 均**不会**卸载补帧。
- **开着游戏与未开游戏待机全覆盖**：无论是运行 GTA6 时进入待机，还是游戏未启动时待机（对应上游 Issue #96），均会提前停写 `auto.pid` 心跳与日志、关闭 `:7979` 端口；唤醒后利用 `reattach_cache.bin` 缓存已校验纹理描述符，约 **5 秒**自动恢复 60 FPS。
- **完美兼容 LeonidaLoader 等外部手柄钩子插件**：待机期间将 `MH_PAD_GOT` 保持为零 GPU 占用的纯透传桥，唤醒后复用既有调用链（`GTA6 → Leonida → LPZ → libScePad`），无论 LeonidaLoader 开机自启还是游戏途中手动注入，均不再触发 `PAD_LOST` 或菜单失效。
- **修复冷启动偶发 `eh_make_exec` 失败**：在 `ehcave.h` 中按 16 KB 页检查 RWX 权限，避免冗余 `kernel_mprotect` 调用失败。

### 3. 全界面简体中文本地化
- **4K 游戏内叠加菜单**：完整汉化所有菜单项、预设说明、底部提示及状态信息，内嵌基于 **Noto Sans SC**（SIL OFL 1.1）生成的 8-bit 抗锯齿中文位图字库（[mkfont_zh.py](source/menu/mkfont_zh.py)）。
- **网页控制台（`http://<PS5 IP>:7979`）**：全中文响应式界面与实时状态同步。
- **PS5 系统通知**：所有就绪、检测、切换、待机重连及异常提示全部汉化。

## 安装与使用

### 方式一：通过 PS5 Payload Manager 订阅（推荐）
在 PS5 Payload Manager 中添加源地址：
```
https://raw.githubusercontent.com/melon0918/LPZ-Framegen/zh-cn/payloads.json
```
下载并启用 `LPZ Framegen (中文待机修复版)`，建议开启自启。

### 方式二：手动上传 ELF
从本仓库 [Releases](https://github.com/melon0918/LPZ-Framegen/releases) 下载 `lpz_framegen_zh.elf`，通过 FTP / PS5Upload 上传至 PS5 并加载。

### 默认快捷键
- **打开 / 关闭菜单**：按住 `L1 + R1 + 右`（或 `L3 + R3 + 右`，可在菜单内自定义以避开修改器热键）
- **开关 60 FPS 补帧**：按住 `L1 + R1 + 左`
- **网页控制台**：在手机或电脑浏览器访问 `http://<PS5 IP>:7979`

## 致谢与许可
- 原作者与上游项目：[Lilpez/LPZ-Framegen](https://github.com/Lilpez/LPZ-Framegen)（`v1.3.4` 致谢 `thegl0w`、`Doru` 等贡献者）
- 开源协议：遵循上游 **GNU General Public License v3.0 or later**（见 [LICENSE](LICENSE)）；英文字体 Inter 与中文字体 Noto Sans SC 均遵循 SIL Open Font License 1.1。
