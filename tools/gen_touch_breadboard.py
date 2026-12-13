#!/usr/bin/env python3
"""Draw the touch-wiring junction diagram.

One header pin takes one dupont female connector, so the shared SPI nets
cannot be tapped on the pin itself.  The diagram shows the three breadboard
junction groups (SCK / MOSI / MISO) and the direct T_CS wire.
"""

import os

from PIL import Image, ImageDraw, ImageFont

OUT = os.path.join(
    os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
    "hardware", "photos", "touch_breadboard.png",
)

W, H = 1500, 880
BG = (245, 246, 248)
NAVY = (26, 35, 50)
BLUE = (25, 118, 210)
GREEN = (56, 142, 60)
AMBER = (176, 122, 0)
ORANGE = (222, 108, 16)
GRAY = (90, 96, 105)
CARD = (255, 255, 255)

FONT_DIR = "C:/Windows/Fonts"
f_title = ImageFont.truetype(os.path.join(FONT_DIR, "msyhbd.ttc"), 33)
f_sub = ImageFont.truetype(os.path.join(FONT_DIR, "msyh.ttc"), 19)
f_h = ImageFont.truetype(os.path.join(FONT_DIR, "msyhbd.ttc"), 22)
f_b = ImageFont.truetype(os.path.join(FONT_DIR, "msyh.ttc"), 19)
f_s = ImageFont.truetype(os.path.join(FONT_DIR, "msyh.ttc"), 16)

img = Image.new("RGB", (W, H), BG)
d = ImageDraw.Draw(img)

d.rectangle([0, 0, W, 96], fill=NAVY)
d.rectangle([0, 92, W, 96], fill=(211, 47, 47))
d.text((24, 14), "触摸接线：SCK / MOSI / MISO 在面包板上做三通",
       font=f_title, fill=(255, 255, 255))
d.text((26, 58), "一个排针只能插一个母头 → 三根线汇到同一组 5 孔；T_CS 直连，不用面包板",
       font=f_sub, fill=(205, 212, 222))

# ---------------------------------------------------------------- board
BX0, BY0, BX1, BY1 = 24, 124, 690, 660
d.rounded_rectangle([BX0, BY0, BX1, BY1], radius=18,
                    fill=(250, 247, 238), outline=(200, 196, 185), width=2)
d.text((BX0 + 22, BY0 + 14), "面包板俯视（数字 1 在最右，字母 a 在最上）",
       font=f_h, fill=NAVY)
d.text((BX0 + 22, BY0 + 44), "同一行相邻 5 孔相通（a1–a5）；a / b / c 三行互不相通",
       font=f_s, fill=GRAY)

rows = [("a", BLUE, "SCK 总线"), ("b", GREEN, "MOSI 总线"), ("c", AMBER, "MISO 总线")]
x1 = BX1 - 46
step = 56
col_y0 = BY0 + 150
row_gap = 105

for c in range(1, 9):
    d.text((x1 - (c - 1) * step, col_y0 - 36), str(c), font=f_s, fill=GRAY, anchor="mm")

for i, (letter, color, name) in enumerate(rows):
    y = col_y0 + i * row_gap
    d.text((BX0 + 42, y), letter, font=f_h, fill=NAVY, anchor="lm")
    d.text((BX0 + 42, y + 30), name, font=f_s, fill=color, anchor="lm")

    x5 = x1 - 4 * step
    d.rounded_rectangle([x5 - 20, y - 20, x1 + 20, y + 20], radius=12,
                        outline=color, width=3)
    for c in range(1, 9):
        x = x1 - (c - 1) * step
        d.ellipse([x - 9, y - 9, x + 9, y + 9], fill=(238, 235, 228),
                  outline=(160, 160, 160), width=2)
    for c in (1, 2, 3):
        x = x1 - (c - 1) * step
        d.ellipse([x - 9, y - 9, x + 9, y + 9], fill=color)

d.text((BX0 + 22, BY1 - 58), "三根线分别插 1、2、3 号孔：主板线 / 显示屏线 / 触摸线",
       font=f_b, fill=(40, 45, 55))
d.text((BX0 + 22, BY1 - 28), "其余孔不用；面包板这次只走信号，不走电源",
       font=f_s, fill=GRAY)

# ---------------------------------------------------------------- cards
CX0, CX1 = 726, 1476
cards = [
    (BLUE, "SCK 时钟总线（蓝）", [
        "主板 GPIO42（右列第 5 个）→ 孔 a1",
        "TFT 针 8  SCK → 孔 a2",
        "TFT 针 5  T_CLK → 孔 a3",
    ]),
    (GREEN, "MOSI 数据发送（绿）", [
        "主板 GPIO41（右列第 6 个）→ 孔 b1",
        "TFT 针 9  SDI → 孔 b2",
        "TFT 针 3  T_DIN → 孔 b3",
    ]),
    (AMBER, "MISO 数据回读（黄）", [
        "主板 GPIO1（右列第 3 个）→ 孔 c1",
        "TFT 针 6  SDO → 孔 c2",
        "TFT 针 2  T_DO → 孔 c3",
    ]),
    (ORANGE, "CS 片选（橙）· 不用面包板", [
        "TFT 针 4  T_CS → 主板 GPIO40（右列第 7 个）",
        "母-母杜邦线直连；T_IRQ(1) 不接",
    ]),
]

y = 124
for color, title, lines in cards:
    h = 66 + 30 * len(lines)
    d.rounded_rectangle([CX0, y, CX1, y + h], radius=14, fill=CARD,
                        outline=(220, 222, 228), width=2)
    d.rounded_rectangle([CX0, y, CX0 + 12, y + h], radius=6, fill=color)
    d.text((CX0 + 30, y + 14), title, font=f_h, fill=color)
    yy = y + 52
    for ln in lines:
        d.text((CX0 + 30, yy), ln, font=f_b, fill=(35, 40, 48))
        yy += 30
    y += h + 14

d.text((24, 786), "每根线用公-母杜邦线：母头插主板 / TFT 排针，公头插面包板；插好后轻拉确认。",
       font=f_b, fill=(35, 40, 48))
d.text((24, 818), "原来 TFT 针 6 / 8 / 9 直连主板的三根母-母线要拆下来；LED / DC / RESET / CS / GND / VCC 六根不动。",
       font=f_s, fill=GRAY)
d.rectangle([0, H - 4, W, H], fill=NAVY)

img.save(OUT)
print("saved", OUT, img.size)
