# Live Focal Length & Focus Distance HUD (`LENSINFO.WLM`)

## 维护者

- @BCLWC

## 支持环境与依赖

- 机型与固件：Nikon Z50II (C 1.03)
- 所需服务：`z63.menu`、`camera.lens.info` (v1)、`card.files`
- 配置文件：`A:\FENESTRA\LENSINFO.CFG`

## 功能与使用

在 Fenestra 菜单的 **拍摄辅助** 分类中选择 **焦距与对焦距离**（Focal & Distance），实时在取景画面（后屏 LCD `720×480` 与 EVF `1024×768`）叠加显示当前镜头焦距与对焦距离：

- `Off`：默认关闭并清除叠加层。
- `Top-L (m)` / `Top-R (m)` / `Bot-L (m)` / `Bot-R (m)`：四角位置，米制距离（`0.35m` / `1.85m` / `12.4m` / `105m` / `INF`）。
- `Top-L (35eq/m)` / `Top-R (35eq/m)` / `Bot-L (35eq/m)`：附带 DX 1.5x 等效全画幅焦距（例如 `50mm(75)`）。
- `Top-L (ft)` / `Top-R (ft)`：英尺制距离（`6.1ft` / `15ft` / `INF`）。

设计特点：

- **零额外固件 Hook**：只读静态 RAM 焦距（DataService `0x2448` + 电动变焦精确值）与对焦距离（属性 `0x40000415`..`417`、`0x4000040b`），双读栅栏防撕裂。
- **不覆盖原厂图标**：复用现有 `display_scene` 换层钩子与 16 字节 `ldp`/`stp` 非缓存行读写，仅绘制透明像素；菜单、回放与纯净取景模式自动隐藏并无残留擦除。
- 设置持久化到 `A:\FENESTRA\LENSINFO.CFG`。

## 测试记录

- 主机服务与渲染测试：`z502-fenestra` `z50ii_lens_info_host`（焦距/距离格式化边界、INF/未知值、LCD 与 EVF 绘制与原厂像素保留、位置切换无残留擦除、菜单/纯净模式自动隐藏与恢复）
- 原厂固件地址与签名校验：`test_lens_info_matches_stock_firmware`（对照 Z50II C 1.03 验证 DataService `0x2448` 与 4 处指令签名）
- 插件 EL0 协议与持久化测试：`z502-plugins` `tests/run.py`（含 `cycle`/`persist`/`restore`/`off_*` 全部用例）
- 真机实测：待用户上机验证 AF-S / AF-C / MF 下的距离刷新行为及 LCD/EVF 四角位置。

## 更新日志

- `0.1.0`：首发支持 Z50II C 1.03 实时焦距与对焦距离 HUD 叠加（米/英尺/35mm 等效与四角位置）。
