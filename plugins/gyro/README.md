# 陀螺仪防抖 (`gyro.wlm`)

Nikon Z50II (C 1.03) 200 Hz `ICM-42605` 陀螺仪采集与 **GyroflowProtobuf v1** 无损内嵌防抖插件，绑定 Port Slot 23 `camera.motion.gyro` v1。

## 维护者

- `@BCLWC`

## 支持环境与依赖

- 目标机型：Nikon Z50II（固件 C 1.03，Fenestra Port 含 Slot 23 `camera.motion.gyro` v1）
- 服务依赖：`z63.menu` v1、`camera.motion.gyro` v1、`card.files` v1
- 权限要求：`FX_SDK_QUERY | FX_SDK_BINDING | FX_SDK_FILES`（仅读写自己的 `GYRO.CFG`）
- 硬件基础：已在 Z50II 真机通过 I2C 只读探测确认板载 TDK InvenSense `ICM-42605`（`WHO_AM_I = 0x42`，地址 `0x68`，`INTF_CONFIG0 = 0x22`）。

## 功能与使用

将 `GYRO.WLM` 放入 `SD:\FENESTRA\PLUGINS\` 后，在相机菜单打开 `拓展功能 -> 视频 -> 防震记录 Gyro`（已替换缺字字形，通过完整 1,374 字 `font[2]` 审计）：

- **关闭**（默认，零内存占用、零 I2C 写入）
- **内嵌视频 (.MOV)**：录完视频后分片异步在 `.MOV` / `.MP4` 原文件末尾无损追加 GyroflowProtobuf v1 轨道（不修改原视频 1 个字节），直接拖入 Gyroflow 即可防抖
- **独立文件 (.gcsv)**：生成同名 Gyroflow 1.3 `.gcsv` 边车文件
- **双份记录 (.MOV+.gcsv)**：同时内嵌视频轨道并输出 `.gcsv`
- **方向**：循环切换 `XYZ` / `xYZ` / `XyZ` / `XYz` / `YxZ` / `yXZ` / `YXz` / `yxZ`
- **状态**：点击刷新传感器状态（无传感器时显示 `无传感器`）、已嵌入段数及丢帧计数

安全与优化（相比旧版 `z502patch` 修复）：
- 启动前读取并保存原厂 `PWR_MGMT0 (0x4E = 0x23)` 与 `GYRO_CONFIG0 (0x4F = 0x06)`，停止/停用/关机时精确恢复。
- 单调时钟平抑采样抖动（消除 41 ns 扎堆时间戳）。
- 停止录像后按每拍 24 帧分片异步写入 `.MOV`，长视频不卡菜单。
- 延迟分配约 21 KB 上下文，受 `PORT_MEMORY_RESERVE` 保护。
- 使用 `fw_flush`（`dc civac` + `dsb sy`）同步 DMA 读写缓存。
- 规范化 Proto3 varint 编码。
- 支持连拍/快速启停视频不漏录，且监听 `movie_rec_state` 作为停止兜底。

## 测试记录

- **宿主单测**：`z502-fenestra/tests/test_z502_gyro.c` 7/7 通过（含单任务 I2C 归属与 `movie_stop` 并发竞态回归 + ASan/UBSan）；`plugins/gyro/tests/test_gyro.c` 与 `test_glyphs.py` 通过（0 缺失字形）。
- **Port 契约与固件校验**：`z502-fenestra` `test_z50ii_port` 验证 4 个直接 `bl` 路由预像（80 routes）。
- **真机硬件探测**：已确认 `ICM-42605`（`WHO_AM_I = 0x42`、`INTF_CONFIG0 = 0x22`、`PWR_MGMT0 = 0x23`）。
- **真机实测**：待导入 Gyroflow 实测防抖效果与轴向方向。

## 更新日志

- **0.1.0**：首个版本，支持内嵌 `.MOV/.MP4` GyroflowProtobuf v1、`.gcsv` 边车、8 档轴向预设、状态查询与 `GYRO.CFG` 持久化。
