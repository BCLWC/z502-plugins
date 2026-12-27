"""Make one reproducible offline ZIP per plugin. No firmware or card image."""
import hashlib
import json
from pathlib import Path
import tempfile
import zipfile

import build


def package(sdk, plugin):
    build.build(sdk, plugin)
    name = plugin.name
    directory = build.ROOT / "build" / name
    spec = json.loads((plugin / "plugin.json").read_bytes())
    stem = spec.get("id", name)
    files = {f"{stem}.{suffix}": (directory / f"{stem}.{suffix}").read_bytes()
             for suffix in ("wlm", "manifest.json")}
    for doc in ("README.md", "LICENSE", "EXCEPTIONS.md", "NOTICE"):
        files[doc] = (build.ROOT / doc).read_bytes()
    files["SHA256SUMS"] = "".join(f"{hashlib.sha256(data).hexdigest()}  {key}\n"
                                 for key, data in sorted(files.items())).encode()
    out = build.ROOT / "build" / "packages"
    out.mkdir(parents=True, exist_ok=True)
    filename = f"z502-{name}-{spec['version']}-offline.zip"
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        staged = Path(tmp) / filename
        with zipfile.ZipFile(staged, "w") as archive:
            for key, data in sorted(files.items()):
                info = zipfile.ZipInfo(f"{name}/{key}")
                info.create_system = 3
                info.external_attr = 0o100644 << 16
                archive.writestr(info, data, compress_type=zipfile.ZIP_DEFLATED)
        with zipfile.ZipFile(staged) as archive:
            if archive.testzip() is not None:
                raise ValueError("ZIP check failed")
        staged.replace(out / filename)
    print(out / filename)


if __name__ == "__main__":
    build.run(package, __doc__)
