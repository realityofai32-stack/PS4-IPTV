import sys
# framediff.py <yuv> <w> <h>: mean |luma difference| (1/4 sampled) between consecutive frames, and A->C vs A->B->C
w, h = int(sys.argv[2]), int(sys.argv[3]); fs = w * h * 3 // 2
f = open(sys.argv[1], 'rb'); prev = None; out = []
i = 0
while True:
    d = f.read(fs)
    if len(d) < fs: break
    y = d[:w * h:4]
    if prev is not None:
        out.append(sum(abs(a - b) for a, b in zip(y, prev)) / len(y))
    prev = y; i += 1
print(' '.join(f'{v:.1f}' for v in out))
