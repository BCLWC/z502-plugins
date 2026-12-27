# AGENTS.md — z502-plugins (Nikon Z50II C 1.03)

本仓库维护面向 **Nikon Z50II (C 1.03)** Fenestra 的独立 EL0 `.wlm` 插件源码、宿主测试与离线打包工具。

## 仓库定位与零冲突协作模型

- **零固件依赖**：本仓库只依赖 `BCLWC/z502-fenestra` 导出的独立 SDK（`FENESTRA_SDK`），不需要任何原厂固件、密钥或平台私有代码。
- **一插件一目录（自包含）**：每个插件独立位于 `plugins/<name>/`（含 `plugin.json`、`README.md`、`module.c` 及自包含单测 `tests/test_*.c` / `test_*.py`），采用 FAT 8.3 短文件名 `id`（≤ 8 个小写字母/数字/下划线），避免卡上出现 `~1.WLM` 别名。
- **零冲突单目录 PR（CI 强制拦截）**：插件分支命名为 `plugin/<name>` 或 `plugin/<name>/<topic>`，**只允许修改单个 `plugins/<name>/` 目录内的文件**，不得触碰根目录 `Makefile`、`release.json`、`tools/`、`common/`、`tests/` 或其他插件目录；`.github/workflows/plugin-ci.yml` 会运行 `tools/check_pr.py origin/main` 自动拦截越界改动（仅维护者打 `infra` 标签的基建 PR 可改根目录）。
- **`release.json` 自动生成**：严禁在插件 PR 中手改 `release.json`；由维护者在合入/发版时运行 `make release-json` 自动生成。

## 常用命令

```sh
# 1. 校验全部插件清单、README 规范与 release.json 一致性
make validate

# 2. 运行全部治理检查、自包含插件单测与 SDK 宿主模拟测试
FENESTRA_SDK=<path-to-sdk> make test

# 3. 构建全部或单个插件（需安装 LLVM clang + ld.lld 或设置 FENESTRA_LLVM_BIN）
FENESTRA_SDK=<path-to-sdk> python3 -B tools/build.py
FENESTRA_SDK=<path-to-sdk> python3 -B tools/build.py grid

# 4. 生成新插件骨架（自动带 5 节 README、FAT 8.3 校验与本地 tests/test_smoke.c）
python3 -B tools/new_plugin.py color_lut --id colorlut --service camera.color.lut --maintainer @your-handle --menu list --category photo --with-file-io

# 5. 提交 PR 前检查单目录范围与脱敏零违规
make check
python3 -B tools/check_pr.py main
```

## 硬约束

1. **新功能默认关闭（default-off）**：启动仅注册菜单，显式选择后再绑定服务；选回 Off、退出或故障时完整释放绑定。
2. **开机不扫卡**：严禁在 `APP_READY` 前或未进入菜单时自动扫描存储卡；读卡只能通过 `z63.file` 只读访问 `A:\FENESTRA\<subdir>\`。
3. **只用公开 SDK 头文件**：不得申请 `FX_SDK_NATIVE`，不得包含固件地址、指针或平台私有头。
4. **不写实体卡、不提交素材二进制**：`.cube`、`.np3`、`.wav`、`.wlm`、`.bin`、`.zip`、本机路径与测试日志一律禁止入库；每次提交前必须通过 `tools/check_public_export.py`。
5. **诚实标注验证边界**：宿主测试、QEMU 虚拟卡测试、物理真机测试必须在插件 `README.md` 的 `## 测试记录` 中分开填写。
