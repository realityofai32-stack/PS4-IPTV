# sheet.py <out.png> <cols> <tile width> <png>...: a contact sheet, names under each picture
import sys
from PIL import Image, ImageDraw
out, cols, tw = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
ims = [(p, Image.open(p).convert('RGB')) for p in sys.argv[4:]]
th = int(tw * ims[0][1].height / ims[0][1].width)
rows = (len(ims) + cols - 1) // cols
sheet = Image.new('RGB', (cols * tw, rows * (th + 18)), (40, 40, 40))
d = ImageDraw.Draw(sheet)
for i, (p, im) in enumerate(ims):
    x, y = (i % cols) * tw, (i // cols) * (th + 18)
    sheet.paste(im.resize((tw, th), Image.LANCZOS), (x, y))
    d.text((x + 4, y + th + 3), p.split('/')[-1], fill=(255, 255, 0))
sheet.save(out)
