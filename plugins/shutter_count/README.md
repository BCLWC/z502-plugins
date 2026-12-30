# shutter_count（`SHUTRCNT.WLM`）

在 Fenestra **系统** 菜单中只读显示 Nikon Z50II 实时快门释放次数（总快门 / 机械快门）。

## 维护者

- `@BCLWC`

## 支持环境与依赖

- 目标机身：Nikon Z50II（固件 C 1.03）
- 必需服务：`z63.menu`、`camera.system.shutter_count`（Slot 24，v1）、`card.files`
- 零固件代码 Hook、零额外堆分配、零 NVM 写入

## 功能与使用

- 菜单位置：**Fenestra → 系统 → 快门次数 (总/机)**（`Shutter (All/Mech)`）
- 首次开机默认关闭；开启后将开关状态保存至 `A:\FENESTRA\SHUTRCNT.CFG` 并随开机自动恢复
- 开启后每 `2000 ms` 自动刷新一次，直接显示 `<总快门>/<机械快门>`（例如 `12345/8900`）：
  - **总快门（`DSID 0x4905`）**：机械 + 电子前帘 + 纯电子快门总数（与相机写入 EXIF MakerNote `0x00A7` 的快门数完全同源）
  - **机械快门（`DSID 0x4904`）**：机械 + 电子前帘快门次数（不含纯电子快门）
  - **纯电子快门**：`总快门 - 机械快门`

## 测试记录

- **Host（宿主机）**：`z502-fenestra` Slot 24 `z50ii_shutter_count_host`（共享多客户端、实时递增、边界饱和、错误分支）及 C 1.03 原厂固件 `DataService` 表项与预映像核验通过；`z502-plugins` `tests/run.py` 全量 22 项交换与持久化用例通过
- **Synthetic QEMU / Standard QEMU**：未运行
- **Physical Camera（真机 Z50II C 1.03）**：实测通过（系统菜单实时显示总快门与机械快门计数正常）

## 更新日志

- `0.1.0`：初版发布，支持系统菜单实时显示总快门与机械快门释放次数并自动保存开关状态
