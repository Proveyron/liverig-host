from PIL import Image, ImageDraw

S = 256
img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
d = ImageDraw.Draw(img)

# rounded dark tile
d.rounded_rectangle((8, 8, S - 8, S - 8), radius=56, fill=(13, 17, 25, 255),
                    outline=(42, 90, 78, 255), width=3)

# inner glow
for i in range(10):
    a = 10 - i
    d.rounded_rectangle((18 + i * 2, 18 + i * 2, S - 18 - i * 2, S - 18 - i * 2),
                        radius=48 - i * 2, outline=(56, 225, 176, a * 3), width=1)

# waveform
pts = [(34, 132), (58, 132), (72, 92), (88, 176), (104, 76),
       (120, 164), (136, 112), (152, 142), (168, 126), (190, 132), (222, 132)]
d.line(pts, fill=(56, 225, 176, 255), width=14, joint="curve")
for x, y in pts:
    d.ellipse((x - 5, y - 5, x + 5, y + 5), fill=(56, 225, 176, 255))

# baseline accents
d.rounded_rectangle((34, 196, 98, 203), radius=3, fill=(56, 225, 176, 90))
d.rounded_rectangle((108, 196, 222, 203), radius=3, fill=(104, 168, 255, 70))

img.save("app.ico", sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
img.save("app.png")
print("wrote app.ico / app.png")
