from pathlib import Path
from PIL import Image,ImageDraw,ImageFont
import shutil
here=Path(__file__).resolve().parent;repo=here.parents[1]
f=ImageFont.truetype(str(repo/'third_party/fonts-fallback/DejaVuSans.ttf'),22)
i=Image.new('L',(384,216));d=ImageDraw.Draw(i)
for c in range(32,127):
 x=(c-32)%16*24;y=(c-32)//16*36;d.text((x,y+2),chr(c),font=f,fill=255)
a=Image.new('RGBA',i.size,(255,255,255,0));a.putalpha(i);(here/'assets/font.bin').write_bytes(a.tobytes())
shutil.copy2(repo/'third_party/fonts-fallback/LICENSE-DejaVu.txt',here/'assets/FONT-LICENSE.txt')
