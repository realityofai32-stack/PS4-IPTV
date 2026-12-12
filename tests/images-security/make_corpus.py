# 1.0.0: the valid-image corpus of tests/images-security/check.sh. Variants of the formats stb_image decodes for V7
# (made with Pillow from the repository's own pictures and from generated ones): baseline / progressive / optimized
# JPEG with 4:2:0, 4:2:2, 4:4:4 and grey, restart markers; PNG RGB / RGBA / grey / grey+alpha / palette / palette with
# transparency / 16-bit; GIF still, transparent and animated; BMP 1, 4, 8, 24 and 32 bits. Plus every picture under
# <repo> (except build/ and toolchain/) and the files listed in <extra list>, copied as they are.
# usage: make_corpus.py <repo> <new out dir> [extra list]
import hashlib, os, shutil, sys
from PIL import Image, ImageDraw

repo, out = sys.argv[1], sys.argv[2]
extra = open(sys.argv[3]).read().split('\n') if len(sys.argv) > 3 else []
os.makedirs(out)
exts = ('.jpg', '.jpeg', '.png', '.gif', '.bmp')
seen = set()

def add(path):
    data = open(path, 'rb').read()
    h = hashlib.sha256(data).hexdigest()[:16]
    if h in seen or len(data) > 8 << 20:
        return
    seen.add(h)
    with open(os.path.join(out, 'file-' + h + os.path.splitext(path)[1].lower()), 'wb') as f:
        f.write(data)

sources = []
for root, dirs, files in os.walk(repo):
    rel = os.path.relpath(root, repo)
    if rel.split(os.sep)[0] in ('build', 'toolchain', '.git'):
        dirs[:] = []
        continue
    sources += [os.path.join(root, n) for n in files if n.lower().endswith(exts)]
sources += [p for p in extra if p]
for p in sorted(sources):
    add(p)

def generated(i):
    im = Image.new('RGB', (97 + i * 13, 61 + i * 7))
    d = ImageDraw.Draw(im)
    for k in range(40):
        d.ellipse([(k * 37) % im.width, (k * 23) % im.height, (k * 37) % im.width + 30, (k * 23) % im.height + 20],
                  fill=((k * 50) % 256, (k * 90) % 256, (k * 130) % 256))
    d.text((5, 5), 'V7 1.0.0', fill=(255, 255, 255))
    return im

bases = [generated(i) for i in range(4)]
pictures = [Image.open(p).convert('RGB') for p in sorted(sources)[:24] if p.lower().endswith(('.jpg', '.png'))]
n = 0
def save(im, ext, **kw):
    global n
    n += 1
    im.save(os.path.join(out, f'gen-{n:04d}.{ext}'), **kw)

for im in bases + [p.resize((max(8, p.width // 4), max(8, p.height // 4))) for p in pictures]:
    for sub in (0, 1, 2):
        save(im, 'jpg', quality=85, subsampling=sub)
        save(im, 'jpg', quality=70, subsampling=sub, progressive=True)
        save(im, 'jpg', quality=95, subsampling=sub, optimize=True)
    save(im.convert('L'), 'jpg', quality=80)
    save(im.convert('L'), 'jpg', quality=80, progressive=True)
    save(im, 'jpg', quality=80, restart_marker_blocks=4)
    save(im, 'png')
    save(im.convert('RGBA'), 'png')
    save(im.convert('L'), 'png')
    save(im.convert('LA'), 'png')
    p = im.convert('P', palette=Image.ADAPTIVE, colors=64)
    save(p, 'png')
    save(p, 'png', transparency=0)
    save(im.convert('I;16'), 'png')
    save(p, 'gif')
    save(p, 'gif', transparency=0)
    save(im.convert('1'), 'bmp')
    save(im.convert('P', palette=Image.ADAPTIVE, colors=16), 'bmp')
    save(p, 'bmp')
    save(im, 'bmp')
    save(im.convert('RGBA'), 'bmp')
    frames = [im.rotate(a).convert('P', palette=Image.ADAPTIVE) for a in (0, 30, 60)]
    frames[0].save(os.path.join(out, f'gen-anim-{n:04d}.gif'), save_all=True, append_images=frames[1:], duration=100,
                   loop=0)
print(f'{len(os.listdir(out))} images ({len(seen)} copied, the rest generated)')
