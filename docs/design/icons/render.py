"""Renders out/*.svg to PNG with headless Chromium (BROWSER_EXE), then writes the app icon to assets/. Run icons.py first."""
import glob, os, shutil, subprocess, tempfile
from PIL import Image
H=os.path.dirname(os.path.abspath(__file__)); fs=sorted(glob.glob(H+'/out/*.svg')); C=6; S=512
html='<body style="margin:0;background:transparent"><div style="display:grid;grid-template-columns:repeat(%d,%dpx)">'%(C,S)+''.join('<img width=%d height=%d src="file:///%s">'%(S,S,f.replace('\\','/')) for f in fs)
t=tempfile.mkdtemp(); p=os.path.join(t,'i.html'); open(p,'w').write(html); rows=-(-len(fs)//C); out=os.path.join(t,'s.png')
subprocess.run([os.environ['BROWSER_EXE'],'--headless=new','--disable-gpu','--allow-file-access-from-files','--default-background-color=00000000','--hide-scrollbars','--window-size=%d,%d'%(C*S,rows*S),'--virtual-time-budget=8000','--screenshot='+out,'file:///'+p.replace('\\','/')],capture_output=True,timeout=100)
im=Image.open(out).convert('RGBA'); print(im.size)
for i,f in enumerate(fs): im.crop((i%C*S,i//C*S,i%C*S+S,i//C*S+S)).save(f[:-4]+'.png')

# Windows shrinks the largest size for search and previews, so every size uses art that stays clear when small.
ASSETS=os.path.join(H,'..','..','..','assets')
SIZES={**{z:'app-small' for z in (256,128,96,64,48,40,32,24,20)},16:'app-tiny'}
imgs=[Image.open(f'{H}/out/{n}.png').resize((z,z),Image.LANCZOS) for z,n in SIZES.items()]
imgs[0].save(ASSETS+'/bloodterm.ico',sizes=[(z,z) for z in SIZES],append_images=imgs[1:])
shutil.copy(H+'/out/app.svg',ASSETS+'/bloodterm.svg')
