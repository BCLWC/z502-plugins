# 自定义快门声（`shuttr.wlm`）

## 维护者

- `@BCLWC`

## 支持环境与依赖

- 目标机型：Nikon Z50II（固件 C 1.03），Port `v0.3.4-p5` 及以上
- 依赖服务：`z63.menu`、`camera.photo.wav_shutter`（v2）、`z63.file`
- 能力位：`0x250000`（`FX_SDK_QUERY | FX_SDK_BINDING | FX_SDK_FILES`）
- 打包文件名：`SHUTTR.WLM`（FAT 8.3 短名 `shuttr`）

## 功能与使用

1. 将 16-bit PCM WAV 放到卡内 `FENESTRA/SHUTTER_SOUND/`（或短目录 `FENESTRA/SND/`）：
   - 默认模式：`SHUT1.WAV` .. `SHUT8.WAV`（最多 8 槽）；
   - 自定义清单：同目录下放可选 ASCII `PLAYLIST.TXT`，每行一个 `.WAV` 文件名（最多 8 个，`#` 开头为注释，单行最长 48 字节）。清单非法时自动回落默认 8 槽。
2. 开机后进入 `设定菜单 → Fenestra → Photo → 自定义快门声`：
   - 切换 **关闭** 或各槽位自定义快门声（默认关闭，仅本次会话生效）；
   - 音量支持 1–5 档切换并试听；静音摄影优先。
3. 切回关闭、卸载模块或关机时自动恢复原厂快门声槽位、开关、类型与音量。

## 测试记录

- 宿主单测 + ASan/UBSan：全部通过（含 8 槽清单、重采样、截断提示、五档音量、回滚与 `SND/` 回落）。
- 全系统 QEMU（`BCLWC/z50ii-qemu`）：实名 `PLAYLIST.TXT`、菜单切换、ping-pong 双缓冲、五档音量与关闭恢复验收通过。
- 物理 Z50II 实机试听：自定义快门声音效实测通过。

## 更新日志

- `0.2.0`：支持最多 8 个实名 WAV、`PLAYLIST.TXT` 清单、`SND/` 8.3 回落、1–5 档会话音量与 `FX_SDK_FILES` 自动能力推导。
