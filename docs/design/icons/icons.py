"""Icon variations for bloodterm. Writes one SVG per variation to out/."""
import math, os
HERE = os.path.dirname(os.path.abspath(__file__))
DROP = "M494.75 307.36a20 20 0 0 1 34.5 0L648.24 510a158 158 0 1 1-272.48 0Z"  # drop from the Blood logo
WORD = open(os.path.join(HERE, "word.txt")).read().strip()

def squircle(x0, y0, x1, y1, r):
    """Rounded square whose corners ease into the sides."""
    e, k = r*1.28, r*.36
    return (f"M{x0+e} {y0}H{x1-e}C{x1-k} {y0} {x1} {y0+k} {x1} {y0+e}V{y1-e}C{x1} {y1-k} {x1-k} {y1} {x1-e} {y1}"
            f"H{x0+e}C{x0+k} {y1} {x0} {y1-k} {x0} {y1-e}V{y0+e}C{x0} {y0+k} {x0+k} {y0} {x0+e} {y0}Z")

def drop_tf(cx, top, h):
    k = h/451
    return f"translate({cx-512*k:.2f} {top-297.4*k:.2f}) scale({k:.4f})"

FRAMES = {  # top, middle, bottom, rim light
    "silver": ("#fafafa", "#b4b4b4", "#6a6a6a", "#fff"),
    "graphite": ("#77787c", "#3d3e42", "#1b1c1e", "#a9aab0"),
    "black": ("#3a3a3c", "#1a1a1b", "#0a0a0a", "#6b6b70"),
    "red": ("#ff6a75", "#c01530", "#570313", "#ffc0c5"),
    "white": ("#ffffff", "#ededee", "#c4c4c8", "#fff"),
    "copper": ("#ffd9c2", "#c07a5c", "#5e2c1f", "#fff0e6"),
}
SCREENS = {  # top, middle, bottom, dots
    "red": ("#3d0009", "#8d0418", "#e01232", "#ff6a7c"),
    "deep": ("#1d0004", "#4d020d", "#96081d", "#ff4a60"),
    "off": ("#0b0506", "#12070a", "#25060d", "#ff2f4b"),
    "hot": ("#8b0015", "#d80f2e", "#ff4a3d", "#ffc0a8"),
    "light": ("#ffe9ea", "#ffd0d4", "#ff9aa5", "#dc1f3a"),
}

def icon(frame="silver", screen="red", drop="pale", face="wink", texture="dots", extra="", size=168, pos=(182, 120), gloss=True, small=False, shadow=True, insets=(50, 71, 88), view="0 0 512 512"):
    ft, fm, fb, rim = FRAMES[frame]; st, sm, sb, dot = SCREENS[screen]
    outer, ring, glass = ((42, 93), (70, 66), (82, 55)) if small else zip(insets, (93, 66, 53))
    O, R, G = (squircle(i, i, 512-i, 512-i, n) for i, n in (outer, ring, glass))
    cx, top = pos
    fills = {
        "pale": ("#ffffff", "#ffc3ca", "#fff", "#ff5a70"), "red": ("#ff6476", "#dc1f3a", "#ff9aa6", "#ff1f3f"),
        "white": ("#fff", "#fff", "#fff", "#ffb3bd"), "dark": ("#3a0008", "#1a0004", "#6d0514", "#000"),
        "glass": ("#ff97a2", "#b00a24", "#ffd9dd", "#ff2244"), "blood": ("#dc1f3a", "#a30d24", "#ff8f9b", "#ffffff"),
    }
    d0, d1, edge, glow = fills[drop]; tf = drop_tf(cx, top, size); ink = "#2a0006" if drop in ("pale", "white") else "#fff"
    if drop == "dark": ink = "#ffb9c1"
    faces = {
        "none": "",
        "wink": f'<path d="M418 548 478 588 418 628M534 590H606" fill="none" stroke="{ink}" stroke-width="38" stroke-linecap="round" stroke-linejoin="round"/>',
        "prompt": f'<path d="M430 536 490 584 430 632M520 640H600" fill="none" stroke="{ink}" stroke-width="38" stroke-linecap="round" stroke-linejoin="round"/>',
        "cursor": f'<rect x="466" y="520" width="92" height="140" rx="10" fill="{ink}"/>',
        "eyes": f'<rect x="436" y="540" width="42" height="96" rx="21" fill="{ink}"/><rect x="546" y="540" width="42" height="96" rx="21" fill="{ink}"/>',
    }
    tex = {
        "dots": f'<pattern id="t" width="8.4" height="8.4" patternUnits="userSpaceOnUse"><circle cx="4.2" cy="4.2" r="2.1" fill="{dot}"/></pattern>',
        "lines": f'<pattern id="t" width="8" height="7" patternUnits="userSpaceOnUse"><rect width="8" height="2.6" fill="{dot}"/></pattern>',
        "grid": f'<pattern id="t" y="1" width="12" height="12" patternUnits="userSpaceOnUse"><rect x="1" y="1" width="10" height="10" rx="2" fill="{dot}"/></pattern>',
        "none": '<pattern id="t" width="8" height="8" patternUnits="userSpaceOnUse"></pattern>',
    }[texture]
    glyph = f'''<g transform="{tf}"><path d="{DROP}" fill="{glow}" filter="url(#glow)" opacity=".95"/>
<path d="{DROP}" fill="url(#d)" stroke="{edge}" stroke-width="{16 if not small else 0}"/>
{"" if texture=="none" or small else f'<g clip-path="url(#dc)"><g transform="scale({451/size:.3f})" opacity=".32"><rect width="900" height="900" fill="url(#dt)"/></g></g>'}
{f'<path d="M420 560C410 480 470 400 500 350C490 430 450 480 452 560Z" fill="#fff" opacity=".75" filter="url(#soft)"/><ellipse cx="575" cy="680" rx="46" ry="20" transform="rotate(-35 575 680)" fill="#fff" opacity=".35" filter="url(#soft)"/>' if drop=="glass" else ""}
{faces[face]}</g>''' if size else ""
    return f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="{view}"><defs>
<linearGradient id="f" x1="0" y1="0" x2="0" y2="1"><stop stop-color="{ft}"/><stop offset=".45" stop-color="{fm}"/><stop offset="1" stop-color="{fb}"/></linearGradient>
<linearGradient id="fr" x1="0" y1="0" x2="0" y2="1"><stop stop-color="{rim}"/><stop offset=".5" stop-color="{rim}" stop-opacity=".25"/><stop offset="1" stop-color="{rim}" stop-opacity=".12"/></linearGradient>
<linearGradient id="k" x1="0" y1="0" x2="0" y2="1"><stop stop-color="#333"/><stop offset="1" stop-color="#0b0b0b"/></linearGradient>
<linearGradient id="s" x1="0" y1="0" x2="0" y2="1"><stop stop-color="{st}"/><stop offset=".5" stop-color="{sm}"/><stop offset="1" stop-color="{sb}"/></linearGradient>
<linearGradient id="fade" x1="0" y1="0" x2="0" y2="1"><stop stop-color="#fff" stop-opacity=".22"/><stop offset="1" stop-color="#fff" stop-opacity=".62"/></linearGradient><mask id="tm"><rect width="512" height="512" fill="url(#fade)"/></mask>
<linearGradient id="d" x1="0" y1="0" x2="0" y2="1"><stop stop-color="{d0}"/><stop offset="1" stop-color="{d1}"/></linearGradient>
<linearGradient id="g" x1="0" y1="0" x2="0" y2="1"><stop stop-color="#fff" stop-opacity=".42"/><stop offset="1" stop-color="#fff" stop-opacity=".04"/></linearGradient>
<radialGradient id="v" cx=".5" cy=".55" r=".72"><stop offset=".62" stop-opacity="0"/><stop offset="1" stop-opacity=".55"/></radialGradient>
{tex}<pattern id="dt" width="8.4" height="8.4" patternUnits="userSpaceOnUse"><circle cx="4.2" cy="4.2" r="2.1" fill="{'#ff4d64' if drop in ('pale','white') else '#fff'}"/></pattern>
<clipPath id="gc"><path d="{G}"/></clipPath><clipPath id="dc"><path d="{DROP}"/></clipPath><clipPath id="oc"><path d="{O}"/></clipPath>
<filter id="glow" x="-150%" y="-150%" width="400%" height="400%"><feGaussianBlur stdDeviation="{44 if not small else 20}"/></filter><filter id="soft" x="-50%" y="-50%" width="200%" height="200%"><feGaussianBlur stdDeviation="7"/></filter>
<filter id="sh" x="-20%" y="-20%" width="140%" height="150%"><feDropShadow dy="7" stdDeviation="8" flood-opacity=".42"/></filter>
<filter id="grain"><feTurbulence type="fractalNoise" baseFrequency=".9" numOctaves="2" seed="4"/><feColorMatrix values="0 0 0 0 .5 0 0 0 0 .5 0 0 0 0 .5 0 0 0 1.4 -.5"/></filter>
</defs>
<path d="{O}" fill="url(#f)" {'filter="url(#sh)"' if shadow and not small else ''}/>
{'' if small else '<g clip-path="url(#oc)"><rect width="512" height="512" filter="url(#grain)" opacity=".3"/></g>'}
<path d="{O}" fill="none" stroke="url(#fr)" stroke-width="3"/>
<path d="{R}" fill="url(#k)" stroke="#000" stroke-opacity=".55" stroke-width="3"/>
<path d="{G}" fill="url(#s)"/>
<g clip-path="url(#gc)">{'' if small else '<g mask="url(#tm)"><rect width="512" height="512" fill="url(#t)"/></g>'}
<path d="{G}" fill="url(#v)"/>
{'<path d="M60 60H460V204C400 226 300 222 236 194C176 168 120 146 60 138Z" fill="url(#g)" opacity=".55"/>' if gloss and not small else ''}
{extra}{glyph}
</g>
<path d="{G}" fill="none" stroke="#000" stroke-opacity=".7" stroke-width="4"/>
</svg>'''

def word(x, y, w, fill, glow):
    k = w/1307
    g = f'<g transform="translate({x} {y}) scale({k:.4f})"><path transform="translate(-272.80 -229.24) scale(0.7706)" d="{DROP}"/><path d="{WORD}"/></g>'
    return f'<g fill="{glow}" filter="url(#soft)" opacity=".9">{g}</g><g fill="{fill}">{g}</g>'
CURSOR = '<rect x="266" y="{y}" width="{w}" height="{h}" rx="6" fill="{c}" filter="url(#soft)" opacity=".8"/><rect x="266" y="{y}" width="{w}" height="{h}" rx="6" fill="{c}"/>'
POOL = '<path d="M60 330C120 296 170 306 226 330S350 366 460 318V470H60Z" fill="#ff2a48"/><path d="M60 352C130 322 180 334 240 356S360 384 460 346V470H60Z" fill="#a50a22"/><path d="M60 330C120 296 170 306 226 330S350 366 460 318" fill="none" stroke="#ffb0ba" stroke-width="4" opacity=".8"/>'
DRIP = '<path d="M60 60H460V128C440 128 440 176 424 176S408 132 388 132S368 238 350 238S332 138 310 138S292 170 278 170S262 120 240 120H60Z" fill="#dc1f3a"/><path d="M344 206C344 220 347 228 351 230" fill="none" stroke="#fff" stroke-width="5" stroke-linecap="round" opacity=".55"/>'
def pixels(x, y, s, c, face):
    rows = ["....##....", "....##....", "...####...", "...####...", "..######..", "..######..", ".########.", ".########.", "##########", "##########", "##########", "##########", ".########.", "..######.."]
    eyes = {(2,8),(3,9),(2,10),(6,9),(7,9)} if face else set()
    r = "".join(f'<rect x="{x+i*s+1}" y="{y+j*s+1}" width="{s-2}" height="{s-2}" rx="2" fill="{c}"/>' for j, row in enumerate(rows) for i, ch in enumerate(row) if ch == "#" and (i, j) not in eyes)
    return f'<g filter="url(#soft)" opacity=".8">{r}</g>{r}'

V = [
 ("Classic", dict()),
 ("Classic, plain drop", dict(face="none")),
 ("Prompt drop", dict(face="prompt", size=196, pos=(192, 118))),
 ("Drop and cursor", dict(face="none", extra=CURSOR.format(y=196, w=54, h=92, c="#ffd9dd"))),
 ("Awake", dict(face="eyes", frame="graphite")),
 ("Graphite", dict(frame="graphite", screen="deep")),
 ("Night", dict(frame="black", screen="off", drop="red", face="wink")),
 ("Night, plain", dict(frame="graphite", screen="off", drop="red", face="none")),
 ("Red metal", dict(frame="red", screen="off", drop="pale")),
 ("Hot screen", dict(screen="hot", drop="white")),
 ("Scanlines", dict(texture="lines", frame="graphite")),
 ("Pixel drop", dict(texture="grid", size=0, extra=pixels(120, 127, 12.0, "#ffe3e6", False))),
 ("Glass drop", dict(drop="glass", face="none", screen="off", texture="dots", frame="silver", size=210, pos=(200, 122))),
 ("Filling up", dict(screen="off", drop="red", face="none", size=150, extra=POOL)),
 ("Dripping", dict(screen="deep", drop="pale", face="wink", pos=(180, 158), size=160, extra=DRIP)),
 ("Full Blood logo", dict(size=0, extra=word(122, 128, 268, "#fff0f1", "#ff5a70"))),
 ("Light screen", dict(frame="white", screen="light", drop="blood", face="wink")),
 ("Copper", dict(frame="copper", screen="deep")),
]
SMALL_POS = dict(size=290, pos=(256, 102), small=True, gloss=False)
APP = dict(screen="deep", shadow=False, view="50 50 412 412")  # the chosen icon, cropped to fill its square like other Windows icons
SMALL_SIZES = (48, 40, 32, 24, 20, 16)
def app_small(px):
    """The chosen icon for one small size: no dots, and edges that sit on whole pixels so they stay sharp."""
    if px == 32: px = 24  # Windows shrinks this one to 24 px for the taskbar
    dot = 412/px; bezel = round(px/20); ring = max(1, round(px/24)) if px > 16 else 0
    return {**APP, "texture": "none", "insets": (50, 50 + bezel*dot, 50 + (bezel+ring)*dot)}
if __name__ == "__main__":
    for i, (name, kw) in enumerate(V, 1):
        open(f"{HERE}/out/{i:02}.svg", "w").write(icon(**kw))
        s = {**kw, **SMALL_POS}; s["extra"] = ""
        open(f"{HERE}/out/{i:02}s.svg", "w").write(icon(**s))
    open(f"{HERE}/out/app.svg", "w").write(icon(**APP))
    for px in SMALL_SIZES: open(f"{HERE}/out/app-{px}.svg", "w").write(icon(**app_small(px)))
    open(f"{HERE}/out/chosen.svg", "w").write(icon(screen="deep"))
