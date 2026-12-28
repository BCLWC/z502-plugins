# z502-plugins

> [!WARNING]
> **风险提示与免责声明 / Risk Notice & Disclaimer**
> - 本仓库包含面向 **Nikon Z50II（固件 C 1.03）** 的实验性 Fenestra EL0 插件源码，与尼康公司（Nikon）或 RED 无任何隶属、授权或背书关系。
> - 插件按**「现状」（AS IS）**提供，不附带任何明示或暗示的担保。请勿将其用于重要商业拍摄或不可重拍任务；使用前请做好 SD 卡备份。使用本项目所产生的一切风险及直接/间接后果均由使用者自行承担。

> [!TIP]
> 安装教程与打包好的卡文件请直接查看 [z502-fenestra 安装教程](https://github.com/BCLWC/z502-fenestra/blob/main/docs/INSTALL-zh.md) 和 [Releases](https://github.com/BCLWC/z502-fenestra/releases)。

面向 Nikon Z50II C 1.03 的 Fenestra EL0 便携插件集合。本仓库仅维护插件源码、单测与打包脚本，**不包含** Loader、任何尼康原厂固件、解密密钥或平台实现。

## 独立构建

使用 Python 3.11+、LLVM `clang`、`ld.lld` 和 `z502-fenestra` 导出的独立 SDK。将已受信任的 SDK 解压到本目录下的 `sdk/`，或设置环境变量 `FENESTRA_SDK` 指向包含 `build_module.py` 与 `SDK-INVENTORY.json` 的目录。也可以在 `z502-fenestra` 源码仓运行 `make sdk`，使用其 `build/sdk`。

```sh
python3 -B tools/build.py --check-sdk
python3 -B tools/build.py
python3 -B tests/run.py -v
python3 -B tools/check_public_export.py
```

工具先核对 SDK 清单和文件摘要。插件仅使用独立 SDK 的公开声明；每个插件以自己的目录、版本号、`.WLM` 和依赖清单独立构建。分发时以同名文件替换旧版，避免同一功能并存多份。生成物留在本地 `build/`，不会提交到源码仓。

## 安全与合规边界

- **默认关闭与可逆**：新装或无有效配置时默认关闭；菜单确认的选择保存在活动启动盘 `FENESTRA\` 下各插件各自的 32 字节 `.CFG` 文件（CRC-32 + 文件名标签校验），下次启动自动恢复；选回 Off、退出或异常故障时释放运行态服务并恢复原厂行为。删除 `.CFG` 即可重置默认设置。
- **沙箱限制**：插件运行在 EL0 沙箱内，仅通过声明的服务 ABI 与相机交互，不申请原生执行权限，**不写入机身 NOR/NAND/NVM 内部存储**。
- **零原厂资产**：不随源码分发任何 Nikon 固件、字体、音频素材、编译缓存或验证日志。

## 插件概览与验证状态

| 文件 | Fenestra 菜单位置 | 开启后的行为 | 配置文件 | 验证状态 |
| --- | --- | --- | --- | --- |
| `shuttr.wlm` | 照片 → 自定义快门声 / 电子快门声音 | 用 `FENESTRA/SND/` WAV 替换快门声（1–5 档音量），可选静音模式电子快门声音（类 Z8） | `SHUTTR.CFG` | **Host / QEMU / 真机实测** |
| `colorlut.wlm` | 照片 → Color LUT | 直出 JPEG 套 3D `.cube` LUT 配方与可选取景预览（维护者 [@JackyHii](https://github.com/JackyHii)） | — | Host / QEMU 验证（真机待测） |
| `huddemo.wlm` | 拍摄辅助 → HUD demo | 取景安全框 + 中心十字叠加层 | `HUDDEMO.CFG` | Host / QEMU 验证；`.CFG` 真机写入验证 |
| `grid.wlm` | 拍摄辅助 → Unlock grids | 扩展照片、视频构图线菜单，关闭恢复原厂菜单 | `GRID.CFG` | Host / QEMU 验证；`.CFG` 真机写入验证 |
| `hilight.wlm` | 照片 → Highlight trim | 为高光重点测光叠加临时微调（±2 EV 额外，合计 ±3 EV），不改变原厂测光模式 | `HILIGHT.CFG` | Host / QEMU 验证；`.CFG` 真机写入验证 |
| `orient.wlm` | 视频 → Video orientation | Off 跟随原厂；可选 90 CW、90 CCW、180 或 Auto，仅修改新视频轨 `tkhd` 显示矩阵 | `ORIENT.CFG` | Host / QEMU 验证；`.CFG` 真机写入验证 |
| `language.wlm` | 系统 → Unlock languages | 放行语言列表，保持当前语言；关闭撤销放行 | `LANG.CFG` | Host / QEMU 验证 |
| `battery.wlm` | 系统 → Battery | 显示电量百分比、外接电源、未知或耗尽状态，不修改电量阈值 | `BATTERY.CFG` | Host / QEMU 验证 |
| `memory.wlm` | 系统 → Pool / max (KiB) | 查询扣除保留空间后的可借总量与最大单块（只查询，不借用） | `MEMORY.CFG` | Host / QEMU 验证 |
| `recbeep.wlm` | 视频 → Rec beep | 录像启停提示音与自定义 WAV（默认关闭） | `RECBEEP.CFG` | **实验性**（Host / QEMU 验证，真机发声排查中） |

> `card.files` 不可用时，插件仍可在本次会话内正常开关，只是不写入 `.CFG` 持久化配置。各插件详细说明见 `plugins/<插件名>/README.md`。

### 单独构建、测试与打包

```sh
python3 -B tools/build.py grid
python3 -B tests/run.py -v
python3 -B tools/package.py
```

- 构建工具按插件清单授予最小必要能力（`FX_SDK_QUERY`、`FX_SDK_BINDING`，需要读写卡配置的插件另得 `FX_SDK_FILES`）。EL0 入口 ABI 为 1。
- `tests/run.py` 在宿主编译每个实际入口，以模拟服务应答验证调用顺序、配置读写、异常回退、关闭与快速重开。
- 搭配 `z502-fenestra` 的 `BOOTPKG.BIN` 使用时，若增删 `FENESTRA/PLUGINS/` 中的 `.WLM`，请重新生成或删除 `BOOTPKG.BIN` 以免旧单包覆盖目录。

## 致谢（Acknowledgments）

- **[WonderLantern/Fenestra](https://github.com/WonderLantern/Fenestra)** 与 **[Make-Z63-Great-Again/M6GA-Fenestra](https://github.com/Make-Z63-Great-Again/M6GA-Fenestra)** 及其贡献者：提供 EL0 插件 SDK、服务 ABI 规范与参考实现。
- **[@JackyHii](https://github.com/JackyHii)**：开发并维护 [`plugins/color_lut/`](plugins/color_lut/) 3D Color LUT 插件与完整测试集。

## 许可证与免责声明 / License & Disclaimer

- 本仓库沿用 Fenestra 的 [PolyForm Noncommercial 1.0.0](LICENSE) 许可证、附带 [商业摄影例外](EXCEPTIONS.md) 及必留署名声明 [NOTICE](NOTICE)。允许用于个人及商业摄影创作，**严禁**售卖软件、收费提供代刷/代装服务或擅自去除版权与署名声明。
- 本项目与 Nikon 或 RED 无任何关联或背书。所有代码均按「现状」（"AS IS"）提供，不附带任何明示或暗示担保；因使用本插件导致的任何设备异常、数据丢失或其他损失均由使用者自行承担。
