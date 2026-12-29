# RAW Pre-Capture (`precap.wlm`)

## 维护者

- @BCLWC

## 支持环境与依赖

- 目标机型：Nikon Z50II（固件 C 1.03）
- 依赖服务：`z63.menu`、`camera.photo.raw_precapture` v1（`port_raw_precapture.h`）、`card.files`
- `card.files` 需要 `FX_SDK_FILES` 权限，`tools/build.py` 会自动授予。
- 仅作用于 Z50II C15 / C30 预释放拍摄模式（转为高效率 HE RAW），其他拍摄模式保持原厂不变；不写机身 Flash / NOR / NAND / NVM。

## 功能与使用

- 菜单位置：**Fenestra → 照片（Photo）→ RAW precapture**
- 开启后先由 Port 端回读确认真实状态，再更新菜单显示（`On (RAW)` / `On (wait mode)` / `On (in flight)` / `Off (draining)`）。
- 仅在相机处于 **C15** 或 **C30** 预释放连拍模式时接管写入流程；采用 40 帧有界账本，关闭或退出时已入队帧会平稳写完后再完全回退原厂。
- 开关选择保存在 `FENESTRA/PRECAP.CFG`（32 字节 + CRC-32），下次冷启动自动恢复；删除该文件即恢复默认 `Off`。

## 测试记录

- Host 宿主单测：通过（覆盖 731 行 Z50II Port 账本/指针边界/满载拒收/回滚单测 + 18 项以上 `precapture_exchange` 协议与持久化单测）。
- Host 宿主单测（服务中断）：主开关关闭再打开后，先关闭失效绑定再重新打开。真机未验证。
- Z50II C 1.03 原厂固件预像：11 条直接 BL 路由及周边指令前像全部校验通过。
- 物理 Z50II 实机 C15/C30 预拍出片与持续写卡：待实机验收。

## 更新日志

- `0.2.0`：合入 Z50II C 1.03 Slot 18 `camera.photo.raw_precapture` v1，并增加 `PRECAP.CFG` 持久化支持。
