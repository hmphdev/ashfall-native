#!/usr/bin/env python3
"""Preview character recipes with a toon renderer (desktop, headless EGL via moderngl).

    python3 tools/assets/preview_characters.py [out.png]     # lineup + face close-ups of every recipe
"""
import math
import os
import sys
import warnings

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
warnings.filterwarnings("ignore")

import numpy as np  # noqa: E402
from PIL import Image  # noqa: E402
import moderngl  # noqa: E402

from anime import RECIPES, Generator, hex2  # noqa: E402

# ------------------------------------------------------------------ toon renderer
ctx = moderngl.create_standalone_context(backend='egl')
VS = '''#version 330
uniform mat4 uVP; uniform float uOutline; uniform vec3 uCam;
in vec3 aPos; in vec3 aNrm; in vec2 aUV; in vec3 aCol;
out vec3 vN; out vec2 vUV; out vec3 vW; out vec3 vC;
void main(){ vec3 p=aPos; float dist=length(uCam-p); p+=aNrm*uOutline*dist; vN=aNrm; vUV=aUV; vC=aCol; vW=p; gl_Position=uVP*vec4(p,1.0);} '''
FS = '''#version 330
uniform sampler2D uTex; uniform vec3 uTint; uniform int uMode; uniform vec3 uLight; uniform vec3 uCam; uniform vec3 uShade; uniform vec3 uRim;
uniform float uFaceLight;
in vec3 vN; in vec2 vUV; in vec3 vW; in vec3 vC; out vec4 o;
void main(){
  vec3 alb = texture(uTex, vUV).rgb * uTint * vC;
  alb = pow(alb, vec3(2.2));
  if(uMode==1){ o=vec4(pow(alb*0.18+vec3(0.02,0.012,0.02),vec3(1.0/2.2)),1.0); return; }   // ink outline
  vec3 N=normalize(vN); vec3 V=normalize(uCam-vW);
  float ndl=dot(N,uLight);
  ndl = mix(ndl, 0.6, uFaceLight);               // faces: flatter, cleaner light (anime convention)
  float lit = smoothstep(-0.05, 0.08, ndl);       // hard terminator, slightly soft
  float lit2 = smoothstep(0.55, 0.62, ndl);       // small highlight band
  vec3 shade = alb * uShade;
  vec3 c = mix(shade, alb, lit) * vec3(1.05,0.98,0.92) + alb*0.08*lit2;
  float rim = pow(1.0-max(dot(N,V),0.0), 4.0) * smoothstep(-0.3,0.4,dot(N,uLight));
  c += uRim * rim * 0.6;
  o = vec4(pow(c, vec3(1.0/2.2)), 1.0);
}'''
prog = ctx.program(vertex_shader=VS, fragment_shader=FS)
BGVS = '''#version 330
in vec2 p; out vec2 v; void main(){ v=p*0.5+0.5; gl_Position=vec4(p,0.999,1);}'''
BGFS = '''#version 330
in vec2 v; out vec4 o; uniform vec3 uTop; uniform vec3 uBot;
void main(){ vec3 c=mix(uBot,uTop,smoothstep(0.0,1.0,v.y)); float g=smoothstep(0.30,0.0,v.y); c=mix(c, uBot*0.55, g); o=vec4(c,1);}'''
bg = ctx.program(vertex_shader=BGVS, fragment_shader=BGFS)
bgvao = ctx.vertex_array(bg, [(ctx.buffer(np.array([-1, -1, 3, -1, -1, 3], 'f4').tobytes()), '2f', 'p')])

def look_at(eye, tgt):
    f = tgt - eye; f /= np.linalg.norm(f)
    s = np.cross(f, [0, 1, 0]); s /= np.linalg.norm(s); u = np.cross(s, f)
    M = np.eye(4); M[0, :3] = s; M[1, :3] = u; M[2, :3] = -f
    M[:3, 3] = -M[:3, :3] @ eye
    return M

def persp(fov, aspect, n, f):
    t = 1 / math.tan(math.radians(fov) / 2)
    M = np.zeros((4, 4)); M[0, 0] = t / aspect; M[1, 1] = t; M[2, 2] = (f + n) / (n - f); M[2, 3] = 2 * f * n / (n - f); M[3, 2] = -1
    return M

TEXCACHE = {}
def gltex(img):
    key = id(img)
    if key not in TEXCACHE:
        img = img.convert('RGB')
        t = ctx.texture(img.size, 3, img.transpose(Image.FLIP_TOP_BOTTOM).tobytes() if False else img.tobytes())
        t.build_mipmaps(); t.filter = (moderngl.LINEAR_MIPMAP_LINEAR, moderngl.LINEAR); t.repeat_x = t.repeat_y = True
        TEXCACHE[key] = t
    return TEXCACHE[key]

WHITE = Image.new('RGB', (4, 4), (255, 255, 255))

def build_character(r):
    """Recipe -> list of draw items (pos, nrm, uv, idx, texture image, tint, flags)."""
    s = r.get('height', 1.0)
    hs = r.get('head', 1.0)
    ops = [('leftUpperArm', rot([0, 0, 1], -68 + r.get('arm', 0))), ('rightUpperArm', rot([0, 0, 1], 68 - r.get('arm', 0))),
           ('leftLowerArm', rot([0, 1, 0], -18)), ('rightLowerArm', rot([0, 1, 0], 18)),
           ('head', rot([1, 0, 0], r.get('tilt', 0)) @ rot([0, 1, 0], r.get('turn', 0)) @ np.diag([hs, hs, hs, 1]))]
    if r.get('hand_on_hip'):
        ops += [('rightLowerArm', rot([0, 0, 1], -70) @ rot([1, 0, 0], -40))]
    G = pose(ops)
    morph = r.get('morph', {})
    items = []
    tex = {}
    tex[0] = tint(base_tex[0], r['skin'])
    tex[9] = face_tex(r['skin'], **r.get('face', {}))
    tex[8] = draw_iris(r['eyes'], r.get('iris', 'round'))
    tex[13] = tint(base_tex[13], r['brow'])
    tex[15] = tint(base_tex[15], r['hair'])
    tex[5] = tint(base_tex[5], r['hair'])
    tex[4] = tint(base_tex[4], r['top'])
    tex[2] = tint(base_tex[2], r['bottom'])
    tex[3] = tint(base_tex[3], r['shoes'])
    if r.get('blood'):
        for k in (4, 2):
            tex[k] = splatter(tex[k], r['blood'], k).convert('RGB')
        tex[0] = splatter(tex[0], r['blood'] * 0.6, 7, region=(0, 0.5, 1, 1)).convert('RGB')
    for pr in prims:
        if pr['mat'] == 'HairBack_00_HAIR' and r.get('hair_back') is False:
            continue
        P, N = skinned(pr, G, morph)
        img = tex.get(pr['tex'], base_tex[pr['tex']])
        items.append(dict(P=P, N=N, UV=pr['uv'], I=pr['idx'], img=img, face=pr['mat'].startswith(('Face_', 'Face')),
                          outline=pr['mat'] not in ('EyeIris_00_EYE', 'EyeWhite_00_EYE', 'EyeHighlight_00_EYE', 'FaceEyeline_00_FACE', 'FaceBrow_00_FACE', 'FaceMouth_00_FACE')))
    # head anchor for procedural hair
    Gh = G[HB['head']]
    hp = Gh[:3, 3]
    hair_img = tex[15]
    if r.get('ponytail'):
        P, N, I = ponytail(hp + [0, 0.2, 0], hp + np.array([0, 0.13 * hs, -0.09 * hs]), r['ponytail'], 0.045 * hs)
        items.append(dict(P=P, N=N, UV=np.column_stack([P[:, 0] * 3, P[:, 1] * 3]), I=I, img=hair_img, face=False, outline=True))
    if r.get('bun'):
        P, N, I = bun(hp + np.array([0, 0.16 * hs, -0.085 * hs]), 0.06 * hs)
        items.append(dict(P=P, N=N, UV=np.column_stack([P[:, 0] * 4, P[:, 1] * 4]), I=I, img=hair_img, face=False, outline=True))
    if r.get('skirt'):
        hipy = G[HB['hips']][1, 3]
        P, N, I = skirt(hipy + 0.06, r['skirt'][0], 0.15, r['skirt'][1])
        items.append(dict(P=P, N=N, UV=np.column_stack([P[:, 0] * 2, P[:, 1] * 2]), I=I, img=tint(base_tex[2], r['skirt'][2]),
                          face=False, outline=True))
    if r.get('scarf'):
        nk = G[HB['neck']][:3, 3]
        pts = [nk + np.array([math.sin(a) * 0.075, -0.005 + 0.01 * math.cos(a * 2), math.cos(a) * 0.07]) for a in np.linspace(0, 2 * math.pi, 26)]
        P, N, I = tube(pts, [0.03] * len(pts), 10)
        items.append(dict(P=P, N=N, UV=np.column_stack([P[:, 0] * 6, P[:, 1] * 6]), I=I, img=tint(base_tex[2], r['scarf']), face=False, outline=True))
        tail = [nk + np.array([0.045, -0.02 - 0.06 * t, 0.075 + 0.01 * t]) for t in range(6)]
        P, N, I = tube(tail, list(np.linspace(0.026, 0.02, 6)), 8)
        items.append(dict(P=P, N=N, UV=np.column_stack([P[:, 0] * 6, P[:, 1] * 6]), I=I, img=tint(base_tex[2], r['scarf']), face=False, outline=True))
    # height: scale about the feet
    for it in items:
        it['P'] = it['P'] * s
    return items, G

def render(chars, out, W, H, cam_eye, cam_tgt, fov=30, spacing=0.75, top='#3b3550', bot='#e8a874'):
    fbo = ctx.simple_framebuffer((W, H), samples=4)
    fbo.use(); fbo.clear(0, 0, 0, 1)
    ctx.disable(moderngl.DEPTH_TEST)
    bg['uTop'].value = tuple(hex2(top)); bg['uBot'].value = tuple(hex2(bot))
    bgvao.render()
    ctx.enable(moderngl.DEPTH_TEST)
    VP = persp(fov, W / H, 0.05, 50) @ look_at(np.array(cam_eye, float), np.array(cam_tgt, float))
    prog['uVP'].write(VP.T.astype('f4').tobytes())
    prog['uCam'].value = tuple(cam_eye)
    L = np.array([-0.5, 0.7, 0.8]); L /= np.linalg.norm(L)
    prog['uLight'].value = tuple(L)
    prog['uRim'].value = (1.0, 0.75, 0.5)
    for ci, items in enumerate(chars):
        off = np.array([(ci - (len(chars) - 1) / 2) * spacing, 0, 0])
        for it in items:
            P = (it['P'] + off).astype('f4')
            C = it.get('C', np.ones_like(P)).astype('f4')
            vbo = ctx.buffer(np.concatenate([P, it['N'].astype('f4'), it['UV'].astype('f4'), C], 1).tobytes())
            ibo = ctx.buffer(it['I'].astype('u4').tobytes())
            vao = ctx.vertex_array(prog, [(vbo, '3f 3f 2f 3f', 'aPos', 'aNrm', 'aUV', 'aCol')], ibo)
            gltex(it['img']).use(0)
            prog['uTex'].value = 0
            prog['uTint'].value = (1, 1, 1)
            prog['uShade'].value = (0.62, 0.52, 0.66) if not it['face'] else (0.85, 0.72, 0.74)
            prog['uFaceLight'].value = 0.65 if it['face'] else 0.0
            # surface
            prog['uMode'].value = 0; prog['uOutline'].value = 0.0
            ctx.disable(moderngl.CULL_FACE)
            vao.render()
            # inverted-hull ink outline
            if it['outline']:
                prog['uMode'].value = 1; prog['uOutline'].value = 0.0011
                ctx.enable(moderngl.CULL_FACE); ctx.front_face = 'ccw'; ctx.cull_face = 'back'
                ctx.front_face = 'cw'
                vao.render()
                ctx.front_face = 'ccw'
                ctx.disable(moderngl.CULL_FACE)
            vao.release(); vbo.release(); ibo.release()
    res = ctx.simple_framebuffer((W, H))
    ctx.copy_framebuffer(res, fbo)
    img = Image.frombytes('RGB', (W, H), res.read(components=3)).transpose(Image.FLIP_TOP_BOTTOM)
    img.save(out)
    fbo.release(); res.release()


if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else "character_preview.png"
    gen = Generator()
    only = [n for n in sys.argv[2:]] or list(RECIPES)  # optional recipe names after the output path
    chars = [gen.build(n, RECIPES[n])[2] for n in only]
    base, _ = os.path.splitext(out)
    render(chars, out, 1600, 900, cam_eye=(0, 0.95, 4.2), cam_tgt=(0, 0.82, 0), fov=28)
    render(chars, f"{base}_back.png", 1600, 900, cam_eye=(-2.6, 1.2, -3.2), cam_tgt=(0, 0.85, 0), fov=30)
    tiles = []
    for i, items in enumerate(chars):
        top = max(it["P"][:, 1].max() for it in items)
        p = f"{base}_face{i}.png"
        render([items], p, 500, 560, cam_eye=(0, top - 0.17, 0.85), cam_tgt=(0, top - 0.2, 0), fov=22)
        tiles.append(Image.open(p))
    sheet = Image.new("RGB", (500 * len(tiles), 560))
    for i, t in enumerate(tiles):
        sheet.paste(t, (i * 500, 0))
        os.remove(f"{base}_face{i}.png")
    sheet.save(f"{base}_faces.png")
    print("wrote", out, f"{base}_faces.png")
