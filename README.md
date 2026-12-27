# z502-plugins

> [!TIP]
> 安装教程与打包好的插件见 [z502-fenestra 安装教程](https://github.com/BCLWC/z502-fenestra/blob/main/docs/INSTALL-zh.md) 和 [Releases](https://github.com/BCLWC/z502-fenestra/releases)。

面向 Nikon Z50II C 1.03 的 Fenestra EL0 插件。仅在宿主及离线 QEMU 环境开发，尚未实机验收。仓库只维护源码与测试，不包含 Loader、固件或平台实现。

## 独立构建

使用 Python 3.11+、LLVM clang、ld.lld 和 z502-fenestra 导出的独立 SDK。将已受信任的 SDK 解压到本目录下的 `sdk/`，或设置环境变量 `FENESTRA_SDK` 指向包含 `build_module.py` 与 `SDK-INVENTORY.json` 的目录。也可以在含服务头导出修复的 z502-fenestra 源码仓运行 `make sdk`，使用其 `build/sdk`。

```sh
python3 -B tools/build.py --check-sdk
python3 -B tools/build.py
python3 -B tools/check_public_export.py
```

工具先核对 SDK 清单和文件摘要。摘要用于检测误改，来源可信性由提供 SDK 的渠道保证。插件仅使用独立 SDK 的公开声明。每个插件以自己的目录、版本号、WLM 和依赖清单独立构建。分发时以同名文件替换旧版，避免同一功能并存多份。生成物留在本地 `build/`。运行时仍需目标 Port 提供相应服务，通过包预检只说明格式兼容。

## 边界

- 新装或没有有效设置文件时默认关闭。菜单确认的选择保存在活动启动盘 `FENESTRA\` 下各插件自己的 32 字节 `.CFG` 文件（CRC-32 与文件名标签校验），下次启动自动恢复；选回 Off 或退出仍会释放运行态服务并恢复原厂行为。缺失、损坏或校验失败的配置回退为默认值，写入失败不覆盖上次有效记录。插件只读用户素材，不申请原生执行权限，不写机身内部存储。
- 不随源码分发固件、字体、编译缓存或验证日志。只在虚拟卡上进行集成验证。
- 保留 Fenestra 的 [许可证](LICENSE)、[商业摄影许可说明](EXCEPTIONS.md) 与 [署名](NOTICE)。本项目与 Nikon 或 RED 无隶属或背书关系。

## 插件概览

| 文件 | Fenestra 菜单 | 开启后的行为 |
| --- | --- | --- |
| `grid.wlm` | Shooting Assist → Unlock grids | 扩展照片、视频构图线菜单。起始选择跟随原厂值，关闭恢复原厂菜单 |
| `hilight.wlm` | Photo → Highlight trim | 为高光重点测光叠加临时微调，不改变原厂测光模式 |
| `orient.wlm` | Video → Video orientation | Off 跟随原厂。可选 90 CW、90 CCW、180 或 Auto，仅设置新视频的显示方向 |
| `language.wlm` | System → Unlock languages | 放行语言列表，保持当前语言。关闭撤销放行 |
| `battery.wlm` | System → Battery | 显示百分比、外接电源、未知或耗尽状态。不修改电量阈值 |
| `memory.wlm` | System → Pool / max (KiB) | 扣除保留空间后的可借总量和最大单块，单位 KiB。只查询，不借用 |

菜单文字采用 ASCII。开关按 OK 切换，方向和测光列表需选中一行后按 OK 确认。等待数值稳定后再操作。每个插件启动时只注册一条菜单，初始为 Off。首次开启时才申请对应服务。服务已占用或不可用时，菜单会回到 `Off (retry)`。确认条件恢复后按 OK 重试。监控插件在开启时读取一次，之后每 5 秒查询，数值不变时不请求重绘。

本表六个插件的选择在恢复成功后写入 `GRID.CFG`、`HILIGHT.CFG`、`ORIENT.CFG`、`LANG.CFG`、`BATTERY.CFG`、`MEMORY.CFG`。另有 `shuttr.wlm`（`SHUTTR.CFG`）、`recbeep.wlm`（`RECBEEP.CFG`）和 `huddemo.wlm`（`HUDDEMO.CFG`）；它们的行为及验证范围见各自 README。`card.files` 不可用时插件仍可在本次会话正常开关，只是不保存选择。

### 高光重点测光微调

使用提供 `camera.exposure.highlight` v1 的 Port（Z50II C 1.03 从 v0.3.3-p4 起）。运行 `python3 -B tools/package.py highlight`，保留 8.3 短文件名 `hilight.wlm`。

1. 在相机原厂菜单中选择高光重点测光。插件不会替你切换模式；矩阵、中央重点和点测光仍按原厂设置工作。
2. 在 Fenestra → Photo → Highlight trim 选择 −1/3、−1、−2、+1/3、+1 或 +2 EV。按 OK 后星号标出已确认的微调值。方向与原厂微调一致，正常范围内合计限制为 ±3 EV。
3. 选择 Off 并按 OK 会释放服务。退出或故障清理恢复原厂行为。选择会保存为插件偏好并在下次启动恢复，仍不写入相机原厂设置。宿主和 QEMU 可检查计算与菜单状态，实际照片及视频曝光尚未实机验收。

### 视频方向

使用提供 `camera.video.orientation` v1 的 Z50II C 1.03 Port（v0.3.2-p3）。插件只从独立 SDK 引用 `port_orientation.h` 和菜单声明。

1. 运行 `python3 -B tools/package.py orientation`，从生成的离线包中取出 `orient.wlm`。保留 8.3 短文件名，避免虚拟卡目录枚举时出现带波浪号的别名。
2. 在 Fenestra → Video → Video orientation 选择新视频的方向。星号标出已确认的选项。上下移动光标不会申请服务。选中 Off 并按 OK 可恢复原厂行为，释放绑定。
3. 90 CW 为顺时针 90°，90 CCW 为逆时针 90°。Auto 在录制开始时读取机身姿态，无有效姿态时保留原厂矩阵。请在开始录制前选好方向。关闭或故障清理会取消尚未写入的覆盖。
4. 只修改视频轨 `tkhd` 的单位显示矩阵，不旋转像素或改写已有文件。方向选择保存在 `ORIENT.CFG` 并在下次启动恢复。播放器是否应用矩阵、实际重力方向和真实录制结果仍需实机验收。

### 单独构建、验证和打包

```sh
python3 -B tools/build.py grid
python3 -B tests/run.py -v
python3 -B tools/package.py
```

- 构建工具按插件声明授予能力；本仓插件使用 `FX_SDK_QUERY`、`FX_SDK_BINDING`，声明 `card.files` 的插件另得 `FX_SDK_FILES`。EL0 入口 ABI 为 1。请求间隔提示 125 ms，沿用默认执行预算 100 ms。Core 和 Port 的 ABI v3 与插件入口 ABI 分开计数。
- `tests/run.py` 在宿主编译每个实际入口，以模拟服务应答检查调用顺序、关闭、异常和快速重开。另需运行 Port 宿主回归及 QEMU 测试来验证服务自身的清理。
- `tools/package.py grid` 只打包一个插件。省略名称生成六个独立 ZIP，位于 `build/packages/`。每份包含 WLM、服务依赖与版本清单、文档、许可证和校验表。
- 在离线虚拟卡测试时只将选定的 WLM 加入 `FENESTRA/PLUGINS/`。不要把测试夹具、旧版副本或开发用插件放在同一实例中。升级和回退时先停止仿真，在新的虚拟卡副本上替换同名 WLM 并重新校验。此流程没有运行时热替换。插件的 `.CFG` 与 WLM 分开保存，所以替换 WLM 不要求删除设置；删除对应 `.CFG` 即可恢复首次启动的默认值。
- 服务通过 `z63.menu` v1 绑定的 v2 消息交互。每次入口最多提交一个请求，暂忙最多重试三次。停止时先尝试释放已知业务和菜单绑定，再排空事件。若停止窗口已过或插件故障，由 Port 负责清理持有的绑定。实机关机恢复及异常断电均未验证。

### 原有四个插件的离线验收

1. 使用含 Grid 合入点 `677a221` 的 Z50II C 1.03 运行时。虚拟卡冷启动后确认四个插件均运行，初始为 Off，照片和视频构图线为 5 / 7 行。
2. 连续开启、关闭、再次开启 Grid，确认 9 / 9 → 5 / 7 → 9 / 9。进入 System，开启语言解锁并核对当前语言没有改变。
3. 依次开启电量与模块内存，核对显示与服务返回一致。依次关闭监控、语言解锁和 Grid，确认菜单、语言和其他插件的状态没有被误改。
4. 核对关闭后的回滚结果与各插件的状态。另做故障、冷重启和资源压力测试，分别记录环境。实机结论需要单独验收。
