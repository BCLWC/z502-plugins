# Contributing to z502-plugins

欢迎加入 **Nikon Z50II (C 1.03)** 插件协作开发！本仓库采用**零冲突单目录 PR 规范**，允许你在**完全不接触原厂固件**的情况下开发、测试并提交 EL0 插件。

## 零冲突 PR 核心规则

1. **分支命名**：从最新 `main` 切出 `plugin/<name>`（新插件）或 `plugin/<name>/<topic>`（更新/修复）。
2. **只改一个目录**：插件 PR **只能新增或修改 `plugins/<name>/` 下的文件**，不要修改根目录 `Makefile`、`release.json`、`tools/`、`common/`、`tests/` 或其他插件目录。
3. **CI 与 CODEOWNERS 门禁**：GitHub Actions（`.github/workflows/plugin-ci.yml`）会自动运行 `tools/check_pr.py origin/main`、`tools/validate_plugins.py --check-release` 与 `tools/check_public_export.py`。根目录共享文件受 `.github/CODEOWNERS` 保护，仅带 `infra` 标签的维护者 PR 可修改。
4. **`release.json` 由维护者生成**：不要在插件 PR 里手改 `release.json`；合入后由维护者统一运行 `make release-json` 更新。

## 10 分钟上手（以开发 LUT 插件为例）

### 1. 获取独立 SDK

在 `BCLWC/z502-fenestra` 仓库执行 `make sdk`，将生成的 `build/sdk` 路径设为环境变量：

```sh
export FENESTRA_SDK=<path-to-z502-fenestra>/build/sdk
```

### 2. 生成自包含插件骨架

```sh
python3 -B tools/new_plugin.py color_lut \
  --id colorlut \
  --service camera.color.lut \
  --maintainer @your-handle \
  --menu list \
  --category photo \
  --with-file-io
```

脚手架会自动创建完全自包含的目录：

```text
plugins/color_lut/
├── plugin.json          # 清单（id、maintainers、menu、sources、extra_services）
├── README.md            # 必填 5 节：维护者 / 支持环境与依赖 / 功能与使用 / 测试记录 / 更新日志
├── module.c             # 插件源码
└── tests/
    └── test_smoke.c     # 自包含宿主单测（tests/run.py 自动发现并编译执行）
```

你可以在 `plugins/color_lut/tests/` 下直接增加 `test_*.c` 或 `test_*.py`（例如 `.cube` / `.np3` 解析与数值单测），完全不用修改根目录的 `tests/run.py`。

`plugin.json` 支持的可选字段：
- `"id"`：FAT 8.3 短文件名（1–8 个 `[a-z0-9_]` 字符，输出 `<id>.wlm`）。
- `"maintainers"`：GitHub `@handle` 列表，需与 `README.md` 的 `## 维护者` 一致。
- `"menu"`：`"toggle"`、`"list"` 或 `"custom"`（自定义 `fenestra_module_entry`）。
- `"sources"`：插件目录内的额外 C/汇编源文件，如 `["cube_parse.c", "np3_parse.c"]`。
- `"extra_services"`：额外服务依赖，如 `["z63.file"]`。
- `"native_stack_bytes"` / `"user_stack_bytes"`：任务栈与模块栈的字节数（4096 的整数倍）。不写时为 32768 / 16384；全部插件共用相机 11 MB 的内存池，只有实测不够时才加大（实际用量见开机记录 `BOOT_nnn.TXT` 的 `stacks` 一行）。

### 3. 在 QEMU 虚拟卡中验证（可选）

使用 `tools/stage_qemu_card.py` 把编译好的 `.wlm` 和测试素材装进**新的虚拟 FAT32 SD 副本**（脚本会拒绝物理块设备且不改动原镜像）：

```sh
python3 -B tools/stage_qemu_card.py \
  --base-image <clean-virtual-sd.img> \
  --out-image /tmp/z502-test-sd.img \
  --plugins color_lut \
  --assets-dir <local-sample-luts-dir> \
  --assets-subdir LUTS
```

### 4. 提交前必跑检查

```sh
make validate
FENESTRA_SDK="$FENESTRA_SDK" make test
make check
python3 -B tools/check_pr.py main
```

PR 描述中请明确区分 **宿主测试 / QEMU 验证 / 物理真机验证** 三类证据边界，未测项如实标注“未测”。
