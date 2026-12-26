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
