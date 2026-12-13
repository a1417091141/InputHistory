# 画图标并生成 app.res（图标 + manifest），绕开 zig rc
import struct, io
from PIL import Image, ImageDraw

def draw(S, paused=False):
    k = 4; N = S * k
    im = Image.new('RGBA', (N, N), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    top = (150, 150, 155) if paused else (64, 140, 255)
    bot = (110, 110, 115) if paused else (32, 92, 220)
    # 圆角渐变底
    grad = Image.new('RGBA', (N, N))
    gd = ImageDraw.Draw(grad)
    for y in range(N):
        t = y / (N - 1)
        gd.line([(0, y), (N, y)], fill=tuple(int(top[i] * (1 - t) + bot[i] * t) for i in range(3)) + (255,))
    mask = Image.new('L', (N, N), 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, N - 1, N - 1], radius=int(N * 0.22), fill=255)
    im.paste(grad, (0, 0), mask)
    w = (255, 255, 255, 255)
    u = N / 32
    # 上箭头
    d.polygon([(16 * u, 3.8 * u), (25 * u, 12.3 * u), (7 * u, 12.3 * u)], fill=w)
    d.rectangle([13.2 * u, 12 * u, 18.8 * u, 16.6 * u], fill=w)
    # 历史记录的几行
    lw = max(1, int(2.6 * u))
    for i, (x0, x1) in enumerate([(8, 24), (8, 24), (8, 18.5)]):
        y = (19.3 + i * 3.4) * u
        d.rounded_rectangle([x0 * u, y, x1 * u, y + lw], radius=lw // 2, fill=(255, 255, 255, 235 - i * 45))
    return im.resize((S, S), Image.LANCZOS)

sizes = [16, 20, 24, 32, 40, 48, 64, 256]
draw(256).save('icon.png')
draw(256).save('InputHistory.ico', sizes=[(s, s) for s in sizes])
draw(256).save('src/InputHistory.ico', sizes=[(s, s) for s in sizes])
draw(256, True).save('src/InputHistory-paused.ico', sizes=[(s, s) for s in sizes])

def png(S, paused=False):
    b = io.BytesIO(); draw(S, paused).save(b, 'PNG'); return b.getvalue()

def entry(typ, name, data, lang=0):
    hdr = struct.pack('<IIHHHHIHHII', len(data), 32, 0xFFFF, typ, 0xFFFF, name, 0, 0x1030, lang, 0, 0)
    pad = (-len(data)) % 4
    return hdr + data + b'\0' * pad

out = struct.pack('<IIHHHHIHHII', 0, 32, 0xFFFF, 0, 0xFFFF, 0, 0, 0, 0, 0, 0)
grp = {1: False, 2: True}   # 1 = 正常, 2 = 暂停（灰）
nid = 1
for gid, paused in grp.items():
    ents = b''
    for s in sizes:
        data = png(s, paused)
        out += entry(3, nid, data, 0x0409)
        ents += struct.pack('<BBBBHHIH', s % 256, s % 256, 0, 0, 1, 32, len(data), nid)
        nid += 1
    out += entry(14, gid, struct.pack('<HHH', 0, 1, len(sizes)) + ents, 0x0409)
out += entry(24, 1, open('src/app.manifest', 'rb').read(), 0x0409)
open('src/app.res', 'wb').write(out)
print('res', len(out))
