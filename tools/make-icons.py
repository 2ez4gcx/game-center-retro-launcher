# Vẽ logo Game Center (tay cầm trên nền ô vuông bo góc) và xuất ra mọi định dạng các bản build cần.
# Hình dựng từ vài khối đơn giản (ô bo góc, hình elip, hình tròn) nên vẽ bằng Pillow được, không cần trình đọc SVG;
# file SVG cũng được sinh ra từ đúng các khối đó nên hai bản giống nhau.
#   python tools/make-icons.py
# Cần Pillow (pip install pillow). Kết quả ghi vào assets/ và src/GameCenter.Android/Resources/.
import io
import os
from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BG = "#0B1328"      # nền tối của giao diện app
BODY = "#FFC83D"    # màu vàng chính của logo
SHADE = "#D99A1E"   # vàng sẫm: bóng dưới thân, nút vai
LIGHT = "#FFE38A"   # vàng sáng: vệt sáng trên thân
BUTTON = "#00E5FF"  # nút màu xanh lơ, màu nhấn của giao diện app
PINK = "#FF3D9A"
WHITE = "#F2F7FF"

# Tay cầm trên lưới 256 x 256. Mỗi khối: (loại, tọa độ..., màu); khối sau vẽ đè khối trước.
GRIPS = [("rrect", 34, 82, 222, 162, 40), ("ellipse", 30, 104, 110, 210), ("ellipse", 146, 104, 226, 210)]


def body(color, dy=0):
    return [(k, *[v + (dy if i % 2 else 0) if i < 4 else v for i, v in enumerate(c)], color) for k, *c in GRIPS]


# Bản gọn cho cỡ nhỏ (16-32 điểm ảnh): ít chi tiết để không nhòe
SIMPLE = body(BODY) + [
    ("rrect", 75, 102, 91, 150, 4, BG),        # phím hướng
    ("rrect", 59, 118, 107, 134, 4, BG),
    ("circle", 172, 110, 12, BUTTON),          # nút
    ("circle", 196, 134, 12, BG),
]

# Bản chi tiết cho cỡ từ 48 điểm ảnh: nút vai, bóng, vệt sáng, phím hướng, 4 nút, 2 cần analog, START / SELECT
DETAILED = [
    ("rrect", 48, 66, 106, 96, 12, SHADE),     # nút vai trái / phải
    ("rrect", 150, 66, 208, 96, 12, SHADE),
] + body(SHADE, 8) + body(BODY) + [
    ("rrect", 66, 88, 190, 98, 5, LIGHT),      # vệt sáng
    ("rrect", 67, 96, 83, 144, 4, BG),         # phím hướng
    ("rrect", 51, 112, 99, 128, 4, BG),
    ("circle", 75, 120, 4, SHADE),
    ("circle", 184, 101, 9, BUTTON),           # 4 nút
    ("circle", 202, 119, 9, PINK),
    ("circle", 184, 137, 9, WHITE),
    ("circle", 166, 119, 9, BG),
    ("rrect", 112, 112, 126, 119, 3, BG),      # SELECT / START
    ("rrect", 130, 112, 144, 119, 3, BG),
    ("circle", 104, 147, 15, BG),              # cần analog
    ("circle", 104, 147, 9, SHADE),
    ("circle", 152, 147, 15, BG),
    ("circle", 152, 147, 9, SHADE),
]


def draw_controller(d: ImageDraw.ImageDraw, scale: float, ox: float, oy: float, shapes=DETAILED):
    def p(v):
        return v * scale
    for s in shapes:
        kind, color = s[0], s[-1]
        if kind == "rrect":
            _, x0, y0, x1, y1, r, _ = s
            d.rounded_rectangle((ox + p(x0), oy + p(y0), ox + p(x1), oy + p(y1)), radius=p(r), fill=color)
        elif kind == "ellipse":
            _, x0, y0, x1, y1, _ = s
            d.ellipse((ox + p(x0), oy + p(y0), ox + p(x1), oy + p(y1)), fill=color)
        else:
            _, cx, cy, r, _ = s
            d.ellipse((ox + p(cx - r), oy + p(cy - r), ox + p(cx + r), oy + p(cy + r)), fill=color)


def icon(size: int, plate=True, content=1.0) -> Image.Image:
    """Biểu tượng vuông cỡ size. plate: có nền ô bo góc; content: tỉ lệ tay cầm so với cả ô (để chừa lề)."""
    ss = 4  # vẽ to gấp 4 rồi thu nhỏ cho mịn cạnh
    big = size * ss
    img = Image.new("RGBA", (big, big), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    if plate:
        d.rounded_rectangle((0, 0, big - 1, big - 1), radius=big * 56 / 256, fill=BG)
    scale = big / 256 * content
    off = (big - 256 * scale) / 2
    draw_controller(d, scale, off, off, DETAILED if size * content >= 44 else SIMPLE)
    return img.resize((size, size), Image.LANCZOS)


def svg() -> str:
    out = ['<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 256">',
           f'  <rect width="256" height="256" rx="56" fill="{BG}"/>']
    for s in DETAILED:
        kind, color = s[0], s[-1]
        if kind == "rrect":
            _, x0, y0, x1, y1, r, _ = s
            out.append(f'  <rect x="{x0}" y="{y0}" width="{x1 - x0}" height="{y1 - y0}" rx="{r}" fill="{color}"/>')
        elif kind == "ellipse":
            _, x0, y0, x1, y1, _ = s
            out.append(f'  <ellipse cx="{(x0 + x1) / 2:g}" cy="{(y0 + y1) / 2:g}" rx="{(x1 - x0) / 2:g}" ry="{(y1 - y0) / 2:g}" fill="{color}"/>')
        else:
            _, cx, cy, r, _ = s
            out.append(f'  <circle cx="{cx}" cy="{cy}" r="{r}" fill="{color}"/>')
    out.append("</svg>\n")
    return "\n".join(out)


def write(path: str, data: bytes):
    full = os.path.join(ROOT, path)
    os.makedirs(os.path.dirname(full), exist_ok=True)
    with open(full, "wb") as f:
        f.write(data)
    print(f"{len(data):8} {path}")


def png(img: Image.Image) -> bytes:
    b = io.BytesIO()
    img.save(b, "PNG", optimize=True)
    return b.getvalue()


# Máy tính: SVG (Linux), PNG 512 (README, cửa sổ app), ICO nhiều cỡ (Windows), ICNS (macOS)
write("assets/gamecenter.svg", svg().encode("utf-8"))
write("assets/gamecenter.png", png(icon(512)))
ico_sizes = [16, 20, 24, 32, 40, 48, 64, 128, 256]
b = io.BytesIO()
icon(256).save(b, "ICO", sizes=[(s, s) for s in ico_sizes], append_images=[icon(s) for s in ico_sizes])
write("assets/gamecenter.ico", b.getvalue())
# macOS: ô bo góc chừa lề như biểu tượng chuẩn của macOS (khoảng 80% khung)
b = io.BytesIO()
mac = Image.new("RGBA", (1024, 1024), (0, 0, 0, 0))
mac.alpha_composite(icon(824), (100, 100))
mac.save(b, "ICNS")
write("assets/gamecenter.icns", b.getvalue())

# Android: biểu tượng thích ứng (Android 8+) = nền một màu + lớp trước là tay cầm nằm gọn trong vùng an toàn
# (66 / 108 của khung, máy có thể cắt khung thành tròn / bo góc); máy cũ hơn dùng ảnh PNG có sẵn nền.
dens = {"mdpi": 1, "hdpi": 1.5, "xhdpi": 2, "xxhdpi": 3, "xxxhdpi": 4}
for name, k in dens.items():
    res = f"src/GameCenter.Android/Resources/mipmap-{name}"
    write(f"{res}/ic_launcher_foreground.png", png(icon(round(108 * k), plate=False, content=0.76)))
    write(f"{res}/ic_launcher.png", png(icon(round(48 * k))))
    round_img = Image.new("RGBA", (round(48 * k) * 4,) * 2, (0, 0, 0, 0))
    ImageDraw.Draw(round_img).ellipse((0, 0, round_img.width - 1, round_img.height - 1), fill=BG)
    draw_controller(ImageDraw.Draw(round_img), round_img.width / 256 * 0.8, round_img.width * 0.1, round_img.width * 0.1)
    write(f"{res}/ic_launcher_round.png", png(round_img.resize((round(48 * k),) * 2, Image.LANCZOS)))
adaptive = ('<?xml version="1.0" encoding="utf-8"?>\n'
            '<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">\n'
            '\t<background android:drawable="@color/ic_launcher_background" />\n'
            '\t<foreground android:drawable="@mipmap/ic_launcher_foreground" />\n'
            '</adaptive-icon>\n')
write("src/GameCenter.Android/Resources/mipmap-anydpi-v26/ic_launcher.xml", adaptive.encode("utf-8"))
write("src/GameCenter.Android/Resources/mipmap-anydpi-v26/ic_launcher_round.xml", adaptive.encode("utf-8"))
write("src/GameCenter.Android/Resources/values/ic_launcher_background.xml",
      ('<?xml version="1.0" encoding="utf-8"?>\n<resources>\n'
       f'\t<color name="ic_launcher_background">{BG}</color>\n</resources>\n').encode("utf-8"))
