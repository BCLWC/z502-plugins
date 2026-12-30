# Double-press ISO Auto Toggle (`ISOAUTO.WLM`)

## 维护者

- @BCLWC

## 支持环境与依赖

- 机型与固件：Nikon Z50II (C 1.03)
- 所需服务：`z63.menu`、`camera.exposure.iso_double` (v1)、`card.files`
- 配置文件：`A:\FENESTRA\ISOAUTO.CFG`

## 功能与使用

在照片菜单的 Fenestra 分类中开启 **双击 ISO 切换自动**（Double-press ISO）后：

- 在拍摄待机界面，于 450 ms 内连续快速短按两次物理 **ISO** 键（每次按下不超过 300 ms），即可快速切换当前模式下的自动 ISO 开关（照片模式切换 `eDSID_Setting_IsoSenseAutoControl`，视频 M 档切换 `eDSID_Setting_IsoSenseAutoControlMovie`）。
- 完整保留原厂手势：按住 ISO 键配合前后拨盘、单击 ISO 后操作其他按键或拨盘时会自动取消双击识别，不影响原厂调参。
- 自动遵循原厂可用性约束：仅当当前曝光模式支持切换自动 ISO（如照片 P/S/A/M、视频 M 档）且处于拍摄界面时触发；AUTO/SCN 或视频 P/S/A 等锁定模式下不会强行写入。
- 关闭插件开关后立即恢复原厂行为并持久化到 `ISOAUTO.CFG`。

## 测试记录

- 主机状态机与边界测试：`z502-fenestra` `z50ii_iso_double_host`（短按/长按/拨盘打断/他键打断/超时/原厂锁定拦截/照片与视频模式切换/回滚）
- 原厂固件指令与地址校验：`test_iso_double_matches_stock_firmware`（对照 Z50II C 1.03 EG 验证全部锚点与指令签名）
- 插件 EL0 协议与持久化测试：`z502-plugins` `tests/run.py`（含 `cycle`/`persist`/`restore`/`off_*` 全部用例）

## 更新日志

- `0.1.0`：首发支持拍摄界面双击 ISO 键快速切换自动 ISO（照片与视频模式），遵循原厂可用性判断并支持设置持久化。
