from pathlib import Path
import hashlib
here=Path(__file__).resolve().parent
files=sorted(p for p in here.rglob('*')if p.is_file() and (p.suffix in {'.h','.c','.cpp','.inc','.bin','.sb','.pssl'} or p.name=='manifest.json') and '__pycache__'not in str(p) and not p.name.startswith(('test_','host_')) and p.name not in {'integration_policy.c','integration_policy.h'})
h=hashlib.sha256()
for p in files:h.update(str(p.relative_to(here)).encode()+b'\0'+p.read_bytes()+b'\0')
print(h.hexdigest())
