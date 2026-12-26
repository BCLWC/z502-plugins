# z502-plugins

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

- 新功能默认关闭，显式操作只影响本次会话。插件不读写存储卡，不申请原生执行权限，不写机身内部存储。
- 不随源码分发固件、字体、编译缓存或验证日志。只在虚拟卡上进行集成验证。
- 保留 Fenestra 的 [许可证](LICENSE)、[商业摄影许可说明](EXCEPTIONS.md) 与 [署名](NOTICE)。本项目与 Nikon 或 RED 无隶属或背书关系。

## 插件 0.1.0

| 文件 | Fenestra 菜单 | 开启后的行为 |
| --- | --- | --- |
| `grid.wlm` | Shooting Assist → Unlock grids | 扩展照片、视频构图线菜单。起始选择跟随原厂值，关闭恢复原厂菜单 |
| `language.wlm` | System → Unlock languages | 放行语言列表，保持当前语言。关闭撤销放行 |
| `battery.wlm` | System → Battery | 显示百分比、外接电源、未知或耗尽状态。不修改电量阈值 |
| `memory.wlm` | System → Pool / max (KiB) | 扣除保留空间后的可借总量和最大单块，单位 KiB。只查询，不借用 |

菜单文字采用 ASCII。按 OK 切换，等待数值稳定后再操作。每个插件启动时只注册一条菜单，初始为 Off。首次开启时才申请对应服务。服务已占用或不可用时，菜单会回到 `Off (retry)`。确认条件恢复后按 OK 重试。监控插件在开启时读取一次，之后每 5 秒查询，数值不变时不请求重绘。

### 单独构建、验证和打包

```sh
python3 -B tools/build.py grid
python3 -B tests/run.py -v
python3 -B tools/package.py
```

- 构建工具只使用 `FX_SDK_QUERY`、`FX_SDK_BINDING`，EL0 入口 ABI 为 1。请求间隔提示 125 ms，沿用默认执行预算 100 ms。Core 和 Port 的 ABI v3 与插件入口 ABI 分开计数。
- `tests/run.py` 在宿主编译每个实际入口，以模拟服务应答检查调用顺序、关闭、异常和快速重开。另需运行 Port 宿主回归及 QEMU 测试来验证服务自身的清理。
- `tools/package.py grid` 只打包一个插件。省略名称生成四个独立 ZIP，位于 `build/packages/`。每份包含 WLM、服务依赖与版本清单、文档、许可证和校验表。
- 在离线虚拟卡测试时只将选定的 WLM 加入 `FENESTRA/PLUGINS/`。不要把测试夹具、旧版副本或开发用插件放在同一实例中。升级和回退时先停止仿真，在新的虚拟卡副本上替换同名 WLM 并重新校验。此流程没有运行时热替换。
- 服务通过 `z63.menu` v1 绑定的 v2 消息交互。每次入口最多提交一个请求，暂忙最多重试三次。停止时先尝试释放已知业务和菜单绑定，再排空事件。若停止窗口已过或插件故障，由 Port 负责清理持有的绑定。实机关机恢复及异常断电均未验证。

### 离线验收

1. 使用含 Grid 合入点 `677a221` 的 Z50II C 1.03 运行时。虚拟卡冷启动后确认四个插件均运行，初始为 Off，照片和视频构图线为 5 / 7 行。
2. 连续开启、关闭、再次开启 Grid，确认 9 / 9 → 5 / 7 → 9 / 9。进入 System，开启语言解锁并核对当前语言没有改变。
3. 依次开启电量与模块内存，核对显示与服务返回一致。依次关闭监控、语言解锁和 Grid，确认菜单、语言和其他插件的状态没有被误改。
4. 核对关闭后的回滚结果与各插件的状态。另做故障、冷重启和资源压力测试，分别记录环境。实机结论需要单独验收。
