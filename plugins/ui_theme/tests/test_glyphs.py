"""Reject Chinese labels outside the verified subset of Z50II C1.03 font[2]."""
from pathlib import Path
import re

# Only characters needed here, checked against the stock Simplified Chinese index.
# Keep this regression check independent of firmware, SDK and the host locale.
available = set("不云件保全关单卡可后失存局定择按效星文无景暖未暗灰珀琥白用确红绿背色菜蓝认赤误败选配错闭青黄默深电光字体拍摄图标数开机恢复细线已跳过启")
source = Path(__file__).resolve().parents[1].joinpath("module.c").read_text(encoding="utf-8")
labels = "".join(re.findall(r'u"([^"]*)"', source))
used = {ch for ch in labels if ord(ch) > 127}
if not used or used - available or "\\" in labels:
    raise SystemExit("Review UTF-16 labels against font[2]: " + repr(sorted(used - available)))
print(f"ui_theme PASS: {len(used)} Simplified Chinese characters in the verified subset")
