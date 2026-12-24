"""Renders out/*.svg to PNG with headless Chromium (BROWSER_EXE), then writes the app icon to assets/. Run icons.py first."""
import glob, os, shutil, subprocess, tempfile
from PIL import Image, ImageFilter
from icons import SMALL_SIZES
H=os.path.dirname(os.path.abspath(__file__)); fs=sorted(glob.glob(H+'/out/*.svg')); C=6; S=512
html='<body style="margin:0;background:transparent"><div style="display:grid;grid-template-columns:repeat(%d,%dpx)">'%(C,S)+''.join('<img width=%d height=%d src="file:///%s">'%(S,S,f.replace('\\','/')) for f in fs)
t=tempfile.mkdtemp(); p=os.path.join(t,'i.html'); open(p,'w').write(html); rows=-(-len(fs)//C); out=os.path.join(t,'s.png')
subprocess.run([os.environ['BROWSER_EXE'],'--headless=new','--disable-gpu','--allow-file-access-from-files','--default-background-color=00000000','--hide-scrollbars','--window-size=%d,%d'%(C*S,rows*S),'--virtual-time-budget=8000','--screenshot='+out,'file:///'+p.replace('\\','/')],capture_output=True,timeout=100)
im=Image.open(out).convert('RGBA'); print(im.size)
for i,f in enumerate(fs): im.crop((i%C*S,i//C*S,i%C*S+S,i//C*S+S)).save(f[:-4]+'.png')

ASSETS=os.path.join(H,'..','..','..','assets')
SIZES=(256,128,96,64)+SMALL_SIZES
def art(z):
    small=z in SMALL_SIZES; im=Image.open(f'{H}/out/app-{z}.png' if small else H+'/out/app.png')
    im=im.resize((z,z),Image.BOX if small else Image.LANCZOS)
    if z==32: a=im.getchannel('A'); im=im.filter(ImageFilter.UnsharpMask(1,60,0)); im.putalpha(a)  # makes up for the taskbar's shrink
    return im
imgs=[art(z) for z in SIZES]
imgs[0].save(ASSETS+'/bloodterm.ico',sizes=[(z,z) for z in SIZES],append_images=imgs[1:])
shutil.copy(H+'/out/app.svg',ASSETS+'/bloodterm.svg')
