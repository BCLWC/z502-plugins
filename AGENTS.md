# AGENTS.md — z502-plugins (Nikon Z50II C 1.03)

本仓库维护面向 **Nikon Z50II (C 1.03)** Fenestra 的独立 EL0 `.wlm` 插件源码、宿主测试与离线打包工具。

## 仓库定位

- **零固件依赖**：本仓库只依赖 `BCLWC/z502-fenestra` 导出的独立 SDK（`FENESTRA_SDK`），不需要任何原厂固件、密钥或平台私有代码。
- **插件隔离原则**：每个插件位于 `plugins/<name>/`，自带 `plugin.json` 和 `module.c`，采用 FAT 8.3 短文件名 `id`（≤ 8 个小写字母/数字/下划线），避免卡上出现 `~1.WLM` 别名。

## 常用命令

```sh
# 1. 校验 SDK 完整性
FENESTRA_SDK=<path-to-sdk> python3 -B tools/build.py --check-sdk

# 2. 运行全部宿主模拟测试（macOS 自动使用 /usr/bin/clang，不受交叉 LLVM 影响）
FENESTRA_SDK=<path-to-sdk> python3 -B tests/run.py -v

# 3. 构建全部或单个插件（需安装 LLVM clang + ld.lld 或设置 FENESTRA_LLVM_BIN）
FENESTRA_SDK=<path-to-sdk> python3 -B tools/build.py
FENESTRA_SDK=<path-to-sdk> python3 -B tools/build.py grid

# 4. 生成新插件骨架（例如 LUT 插件）
python3 -B tools/new_plugin.py color_lut --id colorlut --service camera.color.lut --menu list --category photo --with-file-io

# 5. 打包离线发布 ZIP（不含固件与卡镜像）
FENESTRA_SDK=<path-to-sdk> python3 -B tools/package.py

# 6. 公开仓库脱敏检查（提交前必须 0 违规）
python3 -B tools/check_public_export.py
```

## 硬约束

1. **新功能默认关闭（default-off）**：启动仅注册菜单，显式选择后再绑定服务；选回 Off、退出或故障时完整释放绑定。
2. **开机不扫卡**：严禁在 `APP_READY` 前或未进入菜单时自动扫描存储卡；读卡只能通过 `z63.file` 只读访问 `A:\FENESTRA\<subdir>\`。
3. **只用公开 SDK 头文件**：不得申请 `FX_SDK_NATIVE`，不得包含固件地址、指针或平台私有头。
4. **不写实体卡、不提交素材二进制**：`.cube`、`.np3`、`.wav`、`.wlm`、`.bin`、`.zip`、本机路径与测试日志一律禁止入库；每次提交前必须通过 `tools/check_public_export.py`。
5. **诚实标注验证边界**：宿主测试、QEMU 虚拟卡测试、物理真机测试必须分开报告。
