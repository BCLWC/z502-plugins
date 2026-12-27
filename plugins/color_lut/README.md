# Color LUT (`colorlut.wlm`)

## 维护者

- @JackyHii

## 支持环境与依赖

- 目标机型：Nikon Z50II（固件 C 1.03）
- 依赖服务：`z63.menu`、`camera.color.lut` v1（`port_color_lut.h`）、`z63.file`
- `z63.file` 需要 `FX_SDK_FILES` 权限。`tools/build.py` 必须为声明了 `z63.file` 的插件加上这一位，否则读卡时显示 `Off (card error)`。
- 内存：插件约 0.45 MB；相机端另需约 0.3 MB，换表期间约 0.6 MB，空间足够时再用 1 MB 作颜色缓存。
- 已知限制：只处理直出 JPEG。NEF、NEF 内嵌预览、最小缩略图、取景画面和视频不变。默认关闭，仅本次会话生效，不写机身 Flash/NVM。

## 功能与使用

- 菜单位置：Fenestra → Photo → Color LUT

1. 在存储卡建立 `FENESTRA/LUTS/`，放入 `.cube` 文件和 `RECIPES.TXT`。
2. 在菜单选 `Load list`。插件不会自动读卡。
3. 选择配方。`~` 表示正在载入，`*` 表示正在使用，`!` 表示载入失败，第一行括号内是原因。
4. 选回 `Off`、插件退出、发生故障或关机后，恢复相机原来的颜色。

换配方失败时，正在使用的配方继续有效。`Reload list` 会先关闭当前配方，再重新读取文件；新列表出现之前的选择会被忽略。
载入期间也可以选 `Off` 或其他配方，约 0.25 秒内停止载入。
关闭 Fenestra 总开关后，相机恢复原来的颜色，约 1 秒内显示 `Off (switched off)`；重新打开后需再选一次配方。
最后两行是诊断信息：已处理和跳过的照片数、最近一张的尺寸与耗时，或被跳过的原因。选中其中一行即刷新。
若显示 `Low memory, done N`，表示内存不足、没有颜色缓存：颜色不变，但每张照片处理得更慢。

### `RECIPES.TXT`

UTF-8 文本，最多 32 个配方。`#` 开头的行是注释。每个配方以 `[名称]` 开始，未写的项目不起作用。

```ini
[Classic Chrome]
base = CLASSIC.CUB

[Soft portrait]
base = PRONEG.CUB
style = WARM.CUB
style_strength = 40
highlight = -1
shadow = -2
```

| 项目 | 范围 | 作用 |
|---|---|---|
| `base`、`style` | 文件名 | 先套 `base`，再套 `style` |
| `base_strength`、`style_strength` | 0–100 | 强度，默认 100 |
| `highlight` | -4–4 | 正数高光更亮，负数更柔和 |
| `shadow` | -4–4 | 正数阴影更深，负数更亮 |
| `saturation` | -4–4 | 饱和度 |
| `wb_ab` | -9–9 | 正数偏琥珀，负数偏蓝 |
| `wb_gm` | -9–9 | 正数偏绿，负数偏洋红 |
| `chrome`、`chrome_blue` | 0–2 | 压暗鲜艳的颜色；后者只影响蓝色 |

- 文件名只能用 ASCII 字符，最长 58 个，不能带文件夹。
- 支持 2–65 格的 3D `.cube`，输入范围 0–1。34 格以上会缩成 33 格。LUT 应以相机的普通 sRGB 画面为输入，不要使用 Log 转换 LUT。
- 各项效果是近似算法，不等同于任何厂商的机内算法。
- 若照片红蓝颠倒，在第一个配方之前加一行 `chroma = crcb`。

## 测试记录

- 宿主单测：通过。`tests/` 覆盖文件解析、配方计算、菜单、分片传输、忙重试、各类错误和任意时刻停止，并用 ASan/UBSan 跑过。
- 与相机端服务的宿主联调：通过。5 个 13 格 `.cube`、6 个配方，输出与独立参考实现逐字节一致。
- `.wlm` 打包：通过（需要 `infra/file-capability` 分支的 `tools/build.py`），未运行。
- QEMU 离线验证：未测
- 物理 Z50II 真机验收：未测

## 更新日志

- `0.1.0`：首个版本。
