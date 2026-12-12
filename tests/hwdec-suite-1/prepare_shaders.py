from pathlib import Path
import re
here=Path(__file__).resolve().parent;repo=here.parents[1]
for stage in ['v','f']:
 p=repo/'external/pplay-reference/libcross2d/source/platforms/ps4/shaders'/('c2d-texture_'+stage+'.cpp')
 s=p.read_text().split('{',1)[1].split('}',1)[0];data=bytes(int(x,16) for x in re.findall(r'0x([0-9a-fA-F]{2})',s));assert len(data)>100
 (here/'assets'/('ui_'+stage+'.bin')).write_bytes(data)
