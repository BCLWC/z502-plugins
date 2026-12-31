# Single-Point AF Subject Detection (`SPAF.WLM`)

## 维护者

- @BCLWC

## 支持环境与依赖

- 机型与固件：Nikon Z50II (C 1.03)
- 所需服务：`z63.menu`、`camera.af.spaf` (v1)、`card.files`
- 配置文件：`A:\FENESTRA\SPAF.CFG`

## 功能与使用

在 Fenestra 菜单的 **对焦** 分类中选择 **单点 AF 主体识别**（Single-pt subject AF），支持 5 档模式：

- `Off`：默认关闭，100% 原厂单点 AF 行为（不启用主体识别）。
- `3x3 + Dual`：推荐模式。1×1 格捕获主体、3×3 邻域保持防抖，并开启双框共存显示（单点光标 + 主体识别框）。
- `1x1 + Dual`：严格 1×1 格捕获与保持，开启双框共存显示。
- `3x3 Single`：1×1 捕获 / 3×3 保持，关闭额外双框状态覆盖。
- `1x1 Single`：严格 1×1 格捕获与保持，关闭额外双框状态覆盖。

设计边界：

- 仅对精确单点 AF 生效（`AF_CFG+0x14 == 0 && +0xc0 == 0`），精点 AF、动态区域 AF（S/M/L）与触控追踪均保持原厂行为。
- 切换开关与双框选项时立即刷新原厂仲裁器状态；关闭或卸载时自动调用 `FX_SPAF_RESTORE` 回退原厂。
- 设置持久化到 `A:\FENESTRA\SPAF.CFG`。

## 测试记录

- 主机状态机与适配器测试：`z502-fenestra` `z50ii_spaf_host`（游标解码与边界钳制、1×1 捕获 / 3×3 保持迟滞、1×1 严格释放、fallback 框、禁用/精点/动态/触控追踪透传、仲裁器刷新与主开关关闭门控）
- 原厂固件指令与签名校验：`test_spaf_matches_stock_firmware`（对照 Z50II C 1.03 EG 验证全部 14 个路由点位与 10 个原厂辅助函数签名）
- 插件 EL0 协议与持久化测试：`z502-plugins` `tests/run.py`（含 `cycle`/`persist`/`restore`/`off_*` 全部用例）
- 真机实测：待用户上机验证 AF-S/AF-C 主体捕获、3×3 保持与双框显示效果。

## 更新日志

- `0.1.0`：首发支持 Z50II C 1.03 单点 AF 开启主体识别，提供 3×3 保持/1×1 严格与双框显示 5 档选择及持久化。
