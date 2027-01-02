import glob, sys
from PIL import Image
f = sorted(x for x in glob.glob(f'{sys.argv[1]}/p*.png')); f = f[::max(1, len(f) // 8)][:8]
im = Image.new('RGB', (4 * 260, 2 * 196))
for i, n in enumerate(f): im.paste(Image.open(n).convert('RGB').crop((0, 0, 256, 192)), (i % 4 * 260, i // 4 * 196))
im.save('out/doom/s.png'); print(f)
