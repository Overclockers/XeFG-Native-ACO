"""Isolated E26 trials. Reuse slot 759 only in a single-size test DLL."""


def overlay(source,variant):
    w,h,rw,rh={'759-1080':(1920,1080,1280,720),'759-ultra':(3440,1440,2293,960)}[variant]
    x,y=w//2,h//2

    def change(file,replacements):
        path=source/'src'/file
        src=path.read_text(encoding='utf-8')
        for old,new in replacements:
            if src.count(old)!=1:
                raise ValueError((file,old))
            src=src.replace(old,new)
        path.write_text(src,encoding='utf-8')

    change('FrameGenerator.cpp',[
        ('w == 2560 && h == 1440 && frameCount == 3',f'w == {w} && h == {h} && frameCount == 3'),
        ('rw == 1706 && rh == 960 && prevSize.x',f'rw == {rw} && rh == {rh} && prevSize.x')])
    change('NetworkPort.cpp',[
        ('W == 1280 && H == 720 && r.plainTailWidth == 2560',
         f'W == {x} && H == {y} && r.plainTailWidth == {w}'),
        ('W == 1280 && H == 720 && tail.resource == 681',
         f'W == {x} && H == {y} && tail.resource == 508 && columns == 16'),
        ('(tail.resource == 680 || qhdTail) && columns == 32 && rows == 16',
         '((tail.resource == 680 && columns == 32) || qhdTail) && rows == 16'),
        ('(t.words[0] + 31) / 32, (t.words[1] + 15) / 16',
         f't.words[0] == {x} ? (t.words[0]+15)/16 : (t.words[0]+31)/32, (t.words[1]+15)/16'),
        ('const bool qhd = t.words[0] == 1280;',f'const bool qhd = t.words[0] == {x};'),
        ('"fused-759-plain"',f'"fused-759-{w}"'),
        ('t.words[0] / 16, t.words[1] / 8','(t.words[0]+15)/16, (t.words[1]+7)/8'),
        ('fullWidth == 2560 ? 1440 : 2160',f'fullWidth == {w} ? {h} : 2160'),
        ('fullWidth != 2560',f'fullWidth != {w}'),
        ('alignedBase && x == 160 && y == 45 && c[8] == 2560 && c[9] == 1440',
         f'alignedBase && x == {(w+15)//16} && y == {(h+31)//32} && c[8] == {w} && c[9] == {h}'),
        ('''c[12] == 1706 && c[13] == 960 && c[16] == 1706 && c[17] == 960 &&
				c[28] == 1280 && c[29] == 720 && c[30] >= 1280 && c[31] >= 720 &&
				c[36] == 640 && c[37] == 360 && c[38] == 2560 && c[39] == 1440 &&
				c[46] >= 640 && c[48] == 0)
				r.plainTailWidth = 2560;''',
         f'''c[12] == {rw} && c[13] == {rh} && c[16] == {rw} && c[17] == {rh} &&
				c[28] == {x} && c[29] == {y} && c[30] >= {x} && c[31] >= {y} &&
				c[36] == {x//2} && c[37] == {(y//2+3)//4*4} && c[38] == {w} && c[39] == {h} &&
				c[46] >= {x//2} && c[48] == 0)
				r.plainTailWidth = {w};''')])
