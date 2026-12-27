# Contributing to z502-plugins

欢迎加入 **Nikon Z50II (C 1.03)** 插件协作开发！本仓库允许你在**完全不接触原厂固件**的情况下开发、测试并打包 EL0 插件。

## 10 分钟上手（以开发 LUT 插件为例）

### 1. 获取独立 SDK

在 `BCLWC/z502-fenestra` 仓库中执行：

```sh
make sdk
```

记下导出的 `build/sdk` 目录，设置环境变量：

```sh
export FENESTRA_SDK=<path-to-z502-fenestra>/build/sdk
```

### 2. 验证本地环境

```sh
python3 -B tools/build.py --check-sdk
python3 -B tests/run.py -v
```

如果本地需要交叉编译 `.wlm` 二进制，安装 LLVM 后设置 `FENESTRA_LLVM_BIN=<path-to-llvm-bin>`（不要把 Homebrew LLVM 放到 macOS `PATH` 最前面，以免影响宿主测试）。

### 3. 生成新插件骨架

使用内置脚手架（会自动检查 FAT 8.3 短文件名）：

```sh
python3 -B tools/new_plugin.py color_lut \
  --id colorlut \
  --service camera.color.lut \
  --menu list \
  --category photo \
  --with-file-io
```

生成的 `plugins/color_lut/plugin.json` 支持以下可选字段：
- `"id"`：FAT 8.3 短文件名（1–8 个 `[a-z0-9_]` 字符，输出 `<id>.wlm`）。
- `"menu"`：`"toggle"`（开关，复用 `common/plugin.c`）、`"list"`（多选项列表，复用 `common/list.c`）或 `"custom"`（由插件自己的 `module.c` 实现完整 `fenestra_module_entry`）。
- `"sources"`：插件目录下的额外 C/汇编源文件列表，例如 `["cube_parse.c", "np3_parse.c"]`。
- `"extra_services"`：除 `z63.menu` 与主服务外额外依赖的服务，例如 `["z63.file"]`。

### 4. 在 QEMU 虚拟卡中验证（可选）

使用 `tools/stage_qemu_card.py` 把编译好的 `.wlm` 和测试素材复制进一份**新的虚拟 FAT32 SD 镜像副本**（该脚本会拒绝物理块设备且绝不修改原镜像）：

```sh
python3 -B tools/stage_qemu_card.py \
  --base-image <clean-virtual-sd.img> \
  --out-image /tmp/z502-test-sd.img \
  --plugins color_lut \
  --assets-dir <local-sample-luts-dir> \
  --assets-subdir LUTS
```

### 5. 提交前必跑门禁

```sh
python3 -B tests/run.py -v
python3 -B tools/check_public_export.py
```

提交规范：从 `main` 切分支 `<topic>-<yyyymmdd>`，提交说明用英文 `<type>(<scope>): <summary>`，PR 描述中明确区分**宿主测试 / QEMU 验证 / 真机验证**三类证据边界。
