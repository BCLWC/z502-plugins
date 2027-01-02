# 对焦 AI 模型热切换 (`AFMODEL.WLM`)

Nikon Z50II (C 1.03) Slot 19 (`camera.af.models` v2) 卡内动态热更新对焦模型插件。

## 维护者

- `@BCLWC`

## 支持环境与依赖

- 目标机型与固件：Nikon Z50II C 1.03（Port `camera.af.models` v2）
- 服务依赖：`z63.menu`、`camera.af.models`、`card.files`
- 版权边界：本仓库与发布包**不包含任何原厂或第三方 AI 模型权重文件**，仅提供通用卡内加载器与格式校验器。

## 功能与使用

1. 将兼容 EXPEED 7 的 `Z8M1`（`.BIN`）或裸 `PCNNP` drop-in 优化模型文件放入 SD 卡的 `FENESTRA/AI_MODELS/`（兼容 `AI_MODELS/`）目录。
2. 在相机中进入 **Fenestra → 对焦**，可见 **AI 识别灵敏度** 与 5 个独立主体槽位菜单：
   - **AI 识别灵敏度** / AF Sensitivity（EXPEED 7 CEVA-XM6 后处理置信度阈值：`标准 / Stock`、`高敏 / High`、`精准 / Strict`，断电/关闭总开关自动回退原厂）
   - **鸟类模型 (744)** / Bird model (744)
   - **动物模型 (740)** / Animal model (740)
   - **飞机模型 (754)** / Airplane model (754)
   - **人物模型 (700)** / People model (700)
   - **车辆模型 (750)** / Vehicle model (750)
3. Port 启动/刷新时会扫描卡内目录，通过 7 重硬件校验（`Z8M1`/`PCNNP` 头校验、精确 `(hoff, plen)` 自动归类、文件长度、全量载荷 CRC-32、前 16 字节 IPU 指令头、短持锁写 DRAM + 分块刷 Cache、读回 CRC 校验）并自动忽略 macOS `._*` 元数据文件。
4. 后续 Z8 社区发布新版本 drop-in 模型时，直接把新文件拷进卡内，在任意槽位点击 **刷新卡内模型 / Refresh**（或重新选择已覆盖的同名文件）即可热更新，无需重编 Port 或插件。
5. 5 个槽位的选择持久化保存在 `FENESTRA/AFMODEL.CFG`，重启后自动恢复；任意异常、卸载插件或关闭总开关时自动从原厂 ROM 恢复（绝不修改 ROM）。

## 测试记录

- **宿主单测**：`plugins/af_models/tests/test_af_models_plugin.c` 通过（冷启动 `AFMODEL.CFG` 恢复、多槽热切换、动态刷新发现新文件、单槽回退原厂、损坏配置拒绝）。
- **宿主单测（服务中断）**：主开关关闭再打开、开机时主开关已关、机身自行恢复原厂模型、开机时对焦识别尚未就绪，均能恢复，且不覆盖已保存的选择。真机未验证。
- **Port 与原厂固件校验**：`tests/z50ii_af_models_host.c` 与 7 处 IPU preimage + 5 个 Z50II C1.03 原厂 ROM PCNNP 槽位校验通过。
- **真机实测**：待上 Z50II 真机验证 IPU 实拍追焦效果与切换延迟。

## 更新日志

- `0.3.0`：新增 **AI 识别灵敏度**（`标准 / 高敏 / 精准`），通过 XM6 MMU 校验同步调整 `.data.external` 与 `.data.external.clone` 后处理阈值，支持 `AFMODEL.CFG` v2 持久化并向下兼容 v1 配置与旧版 Port。
- `0.2.0`：接入 `camera.af.models` v2 卡内动态扫描、5 槽独立热更新（支持 `Z8M1` 与裸 `PCNNP`）与 `AFMODEL.CFG` 持久化。
