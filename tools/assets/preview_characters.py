#!/usr/bin/env python3
"""Preview character recipes with a toon renderer (desktop, headless EGL via moderngl).

    python3 tools/assets/preview_characters.py [out.png]     # lineup + face close-ups of every recipe
"""
import argparse
import math
from pathlib import Path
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
                prog['uMode'].value = 1; prog['uOutline'].value = 0.0011 * float(it['outline'])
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
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("out", nargs="?", default="character_preview.png")
    parser.add_argument("names", nargs="*")
    parser.add_argument("--verify", type=Path, metavar="DIR", help="Write fixed-camera inspection PNGs")
    args = parser.parse_args()
    out = args.out
    gen = Generator()
    only = args.names or (["mara", "hobb", "rook"] if args.verify else list(RECIPES))
    chars = [gen.build(n, RECIPES[n])[2] for n in only]
    if args.verify:
        args.verify.mkdir(parents=True, exist_ok=True)
        for name, items in zip(only, chars):
            for view, eye, target, fov in [
                ("front", (0,.91,3.45), (0,.82,0), 31),
                ("back", (-1.95,1.06,-2.85), (0,.82,0), 31),
                ("face", (0,1.48,.85), (0,1.44,0), 30),
            ]:
                render([items], args.verify / f"preview-{name}-{view}.png", 1600, 1000, eye, target, fov)
        sys.exit(0)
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
