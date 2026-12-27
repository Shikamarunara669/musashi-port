import cv2,numpy as np,json,zipfile,sys
P=0; S=1024; BG=(196,192,188)
WHO={
2000:"nobody: an empty plain mid-grey silhouette of a head with an ear, neck and shoulders, without any face, with a thick black outline and only a few thin black lines for the ear and the collarbones",
2101:"a young woman with very light lavender-white hair, long over her left eye and short on the other side with purple shadow, dark violet eyes, a small calm smile, a dark purple high-collar coat with round silver buttons",
2102:"a boy with a very large orange-brown pointed forelock of hair sweeping to the upper left, a wide confident grin with teeth, brown eyes, an orange-brown jacket",
2103:"a young woman with light golden-blond hair tied back, a small red cap or bun with a dark ribbon on top of her head, large red-brown eyes, a gentle smile, a pale dress with a red ribbon at the collar",
2104:"a huge muscular man in profile facing left with a dark blue bandana tied over his head, tanned skin, closed stern mouth, bare shoulders with dark leather straps",
2105:"a woman with short spiky dark pink-red hair, one eye closed in a wink, green eye, pursed lips, large round turquoise earrings, a dark red high collar",
2106:"an old warrior with wild swept-back white hair, a black eye patch over one eye, a long white beard and moustache, tanned wrinkled skin, a red coat",
2107:"a dark-skinned woman with long smooth silver-grey hair that covers half of her face, one narrowed eye, a silver necklace, an orange garment",
2108:"a middle-aged man with parted light brown hair, small round glasses, a frown, a cigarette in the corner of his mouth at the left, a dark green collar",
2109:"a person with messy red hair and large round glasses with white spiral lenses, a tall brown scarf or collar with white zigzag stitching that covers the chin, a white coat",
2110:"an old man in a grey cap with a pointed brim, small rectangular glasses, a white moustache, a stern look, a dark coat",
2111:"a woman with long straight dark pink-red hair pinned up at the back, red rectangular glasses, red eyes, a gentle smile, a dark red coat",
2112:"a boy with big spiky brown hair, dark eyes, a confident smile, a dark jacket with an open yellow collar",
2113:"a young woman with short light green hair and one curled green strand standing on top, a round monocle glass, one visible eye, a small smile, a dark grey-green collar",
2114:"an old man with a very long pale green beard and moustache, an orange-brown flat hat with a dark patterned band, closed tired eyes, a dark green robe",
2115:"a cheerful young woman with light blue hair, two brown horn-shaped caps on the sides of her head, dark eyes, an open smile, an orange top",
2116:"a grinning man in a very large dark purple pirate hat, a big nose, brown eyes, reddish skin, a red scarf and dark coat",
2117:"a man with long light brown hair falling over the forehead, narrow calm eyes, tanned skin, a pale open shirt",
2118:"a girl with turquoise green hair in two thick raised pigtails tied with dark red bands, straight bangs, dark eyes, a serious small mouth, a turquoise collar",
2119:"a person whose eyes are hidden under a very large dark blue floppy cap, pale skin, a brown hooded coat with a zipper that covers the neck",
2120:"a dark-skinned man in a brown-green soldier cap, narrow yellow eyes, a stern mouth, a teal collar and a brown uniform with golden straps",
2121:"a young woman with golden-blond hair parted in the middle and braided on top, large red-brown eyes, a gentle smile, light blue ribbons at both sides of the neck, a red bow at the collar",
2122:"a young man with shoulder-length golden-brown hair parted in the middle, thick angry eyebrows, narrow brown eyes, a smirk, a dark collar",
2123:"an old woman with grey-white hair pulled back under a small pointed brown hairband, kind brown eyes, a gentle wrinkled smile, a white robe",
2124:"a middle-aged woman with curly pink-red hair and a large dark red bun low at the side, thin rectangular dark glasses, a kind smile, a white collar and a blue garment",
2125:"a girl with short light blue bobbed hair with straight bangs, downcast dark eyes, a small mouth, a grey-white high collar",
2126:"a young man with short dark blue-grey hair standing up at the top, one arm raised behind his head in a dark blue-grey sleeve, dark eyes, a slight smile",
2127:"a girl with dark green hair in two large side ponytails tied with an orange ribbon, orange-brown eyes, a small smile, a red bow and an orange jacket",
2128:"a cheerful young woman with wavy pink hair covering one side of her forehead, dark eyes, a big open smile, a white top with dark red straps",
2129:"a huge muscular old man with a teal-blue bandana knotted at the side, white sideburns, a stern face, bare chest and shoulders with brown leather straps, on a white background",
2130:"a young woman with long pink hair and a pink cap, a purple-blue outline, light skin, an open mouth, a white and brown outfit, on a white background",
}
BASE=("Redraw this low-resolution anime video game character portrait as a crisp high-resolution version of exactly the same picture: {}. "
"Keep the same face, the same expression, the same hair shape, the same pose and the same framing, every shape in the same position, and the same colors, light and shadow. "
"Style: angular hand-inked cel-shaded anime character art with bold, clean, even black outlines of varying thickness, a thick solid black shadow outline around the figure, flat smooth areas of color with a few hard-edged shadow shapes and soft gradients, "
"precisely drawn eyes with clean highlights, tidy strands of hair with pointed tips. Perfectly sharp and clean. No pixels, no dots, no dithering, no speckles, no grain, no paint smears, no blur, no glow. "
"The background stays one plain flat even grey. No text, no frame, no signature.")
def dedither(a):
    """16 colours in dot patterns -> even areas; black lines and strong edges stay"""
    f=a.astype(np.float32); lum=f.mean(2); out=f.copy()
    k=np.array([1,2,1],np.float32); acc=np.zeros_like(f); wt=np.zeros(f.shape[:2],np.float32)
    for dy in(-1,0,1):
        for dx in(-1,0,1):
            s=np.roll(f,(dy,dx),(0,1)); d=np.abs(s-f).max(2); w=k[dy+1]*k[dx+1]*np.exp(-(d/42.)**2); acc+=s*w[...,None]; wt+=w
    return acc/wt[...,None]
def ref(n):
    im=cv2.imread(f'ME{n}.png',-1); h=im.shape[0]; a=im[...,3:]/255.; rgb=im[...,:3]
    if n<2129: c=rgb*a+np.array(BG)*(1-a)
    else: c=rgb.astype(np.float32)
    c=dedither(dedither(c)); p=P*h//96; c=c
    big=cv2.resize(c.astype(np.float32),(S,S),interpolation=cv2.INTER_CUBIC); big=cv2.GaussianBlur(big,(0,0),2.2*96/h); return np.clip(big,0,255).astype(np.uint8)
if __name__=='__main__':
    name,seeds=sys.argv[1],[int(x) for x in sys.argv[2].split(',')]; who=[int(x) for x in sys.argv[3].split(',')] if len(sys.argv)>3 else sorted(WHO)
    z=zipfile.ZipFile(f'/mnt/user-data/outputs/ai/jobs/{name}.zip','w',zipfile.ZIP_STORED); J=[]; T=[]
    for n in who:
        r=ref(n); z.writestr(f'{n}.png',cv2.imencode('.png',r)[1].tobytes()); T.append(cv2.resize(r,(256,256),interpolation=cv2.INTER_AREA))
    for s in seeds:
        for n in who: J.append(dict(id=f'f{n}_s{s}',input=f'{n}.png',prompt=BASE.format('portrait of '+WHO[n]) if n<2129 else BASE.format('portrait of '+WHO[n]).replace('one plain flat even grey','plain white'),seed=s,steps=16,mode='ref',w=S,h=S))
    z.writestr('jobs.json',json.dumps(J)); z.close(); print(len(J))
    while len(T)%8: T.append(T[0]*0)
    cv2.imwrite('sheet.png',np.vstack([np.hstack(T[i:i+8]) for i in range(0,len(T),8)]))
