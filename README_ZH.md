# LPZ Framegen 简体中文 + 待机修复版

本仓库基于上游 [Lilpez/LPZ-Framegen](https://github.com/Lilpez/LPZ-Framegen)（`v1.3.3`，GPL-3.0-or-later）制作，在保持上游全部补帧功能与 `lossless.pack` 完全兼容的基础上，新增以下改进：

## 核心改进

### 1. PS5 待机模式（Rest Mode）彻底修复（修复上游 Issue #83）
在原版 v1.3.3 中，启用补帧进入待机模式容易导致 PS5 卡在 `SUSPEND_ON_GOING`（橘灯闪烁无法关机 / 唤醒报错 `CE-108262-9`）。本版本通过纯原生 `libkernel` EventFlag 实现完整生命周期管理（**零固件偏移依赖**）：
- **仅在电源待机/关机事件触发卸载**：每 20 ms 轮询 `SceSystemStateMgrInfo` / `SceSystemStateMgrStatus`，日常按 PS 键回主页、切控制中心、打开 Payload Manager 均**不会**卸载补帧。
- **待机快速响应与唤醒自动恢复**：检测到电源切换立即发送 `req_stop=1`、关闭 `:7979` 端口并静默休眠；唤醒后安全完成残余帧清理、恢复游戏原钩子并缓存已校验纹理描述符（`reattach_cache.bin`），约 **5 秒**自动恢复 60 FPS，无需重启游戏。
- **完美兼容 LeonidaLoader 等外部手柄钩子插件**：待机期间将 `MH_PAD_GOT` 保持为零 GPU 占用的纯透传桥，唤醒后复用既有调用链（`GTA6 → Leonida → LPZ → libScePad`），无论 LeonidaLoader 开机自启还是游戏途中手动启动，均不会再触发 `PAD_LOST` 或菜单失效。
- **修复冷启动偶发 `eh_make_exec` 失败**：在 `ehcave.h` 中按 16 KB 页检查内存权限，已为 RWX（`0x7`）时跳过冗余 `kernel_mprotect`。

### 2. 全界面简体中文本地化
- **4K 游戏内叠加菜单**：完整汉化所有菜单项、预设说明、底部提示及状态信息，内嵌基于 **Noto Sans SC**（SIL OFL 1.1）生成的 8-bit 抗锯齿中文位图字库（[mkfont_zh.py](source/menu/mkfont_zh.py)）。
- **网页控制台（`http://<PS5 IP>:7979`）**：全中文响应式界面与实时状态同步。
- **PS5 系统通知**：所有就绪、检测、切换、待机重连及异常提示全部汉化。

## 安装与使用

### 方式一：通过 PS5 Payload Manager 订阅（推荐）
在 PS5 Payload Manager 中添加源地址：
```
https://raw.githubusercontent.com/melon0918/LPZ-Framegen/zh-cn/payloads.json
```
下载并启用 `LPZ Framegen (简体中文 + 待机修复)`，建议开启自启。

### 方式二：手动上传 ELF
从本仓库 [Releases](https://github.com/melon0918/LPZ-Framegen/releases) 下载 `lpz_framegen_zh.elf`，通过 FTP / PS5Upload 上传至 PS5 并加载。

### 默认快捷键
- **打开 / 关闭菜单**：按住 `L1 + R1 + 右`（或 `L3 + R3 + 右`，可在菜单内自定义以避开修改器热键）
- **开关 60 FPS 补帧**：按住 `L1 + R1 + 左`
- **网页控制台**：在手机或电脑浏览器访问 `http://<PS5 IP>:7979`

## 实机测试环境
- **主机与固件**：Base PS5，FW 12.00（HDR 开启）
- **测试游戏**：GTA VI（`PPSA38500` `01.002.001`）
- **共存插件**：LeonidaLoader 1.8 / menu v0.5b（自启与中途手动注入均通过验证）
- **验证项目**：冷启动、主页切换、多次待机与唤醒自动恢复 60 FPS、LPZ 与 Leonida 双菜单同时响应。

## 致谢与许可
- 原作者与上游项目：[Lilpez/LPZ-Framegen](https://github.com/Lilpez/LPZ-Framegen)
- 开源协议：遵循上游 **GNU General Public License v3.0 or later**（见 [LICENSE](LICENSE)）；英文字体 Inter 与中文字体 Noto Sans SC 均遵循 SIL Open Font License 1.1。
