"""修改 carrot.svg 后用 Python、resvg-py 和 Pillow 重新生成图标，普通构建无需这些工具。"""
from io import BytesIO
from pathlib import Path

from PIL import Image
from resvg_py import svg_to_bytes

source = Path(__file__).with_name("carrot.svg")
image = Image.open(BytesIO(svg_to_bytes(svg_path=str(source), width=1024)))
# Qt 已内置 PNG 支持，使用同一份图稿且无需额外部署 SVG 插件。
image.resize((256, 256), Image.Resampling.LANCZOS).save(source.with_suffix(".png"))
sizes = [(n, n) for n in (16, 20, 24, 32, 40, 48, 64, 96, 128, 256)]
image.save(source.with_suffix(".ico"), sizes=sizes)
image.save(source.with_suffix(".icns"))
