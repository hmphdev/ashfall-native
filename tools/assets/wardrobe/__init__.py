"""Pose the checked-in atelier lofts. No bpy dependency in the asset builder."""
from pathlib import Path

import numpy as np

import rig
from . import strand_paint


def add(out, v, G, recipe, hair_layer, hair_image):
    style = recipe.get('wardrobe')
    if not style:
        return
    palette = dict(hair=recipe['hair'], scarf=recipe.get('scarf'), coat=recipe['top'],
                   lapel='#91955f', mantle=recipe.get('mantle_color', '#4f4145'), trim='#823e40', leather='#6a4638', brass='#c59b60')
    # Store bind-space data once; apply the same affine map as the corresponding VRM bone.
    transforms = {}
    for space,bone in [('head','head'),('hips','hips'),('torso','spine'),
                       ('shin_L','leftLowerLeg'),('shin_R','rightLowerLeg')]:
        j = v.bones[bone]; transforms[space] = G[j] @ np.linalg.inv(v.rest[j])
    roughness = dict(hair=.46, brass=.29, scarf=.94, coat=.88, lapel=.88, mantle=.92, trim=.72, leather=.61)
    groups = {}  # Mesh.add packs one roughness byte per vertex in the batch
    chains = {}
    with np.load(Path(__file__).with_name(style+'.npz'), allow_pickle=False) as file:
        for key in file.files:
            if not key.endswith('_v'):
                continue
            name = key[:-2]; role,material,detail = name.split('_',2)
            data = file[key].astype(float)
            P, N, UV, ao = data[:,:3],data[:,3:6],data[:,6:8],data[:,8]
            head = role=='head'
            space = {'shinL':'shin_L', 'shinR':'shin_R'}.get(role, role if role in transforms else 'torso')
            M = transforms[space]
            P = P @ M[:3,:3].T + M[:3,3]
            N = N @ np.linalg.inv(M[:3,:3]); N /= np.maximum(np.linalg.norm(N,axis=1)[:,None],1e-8)
            part = np.full(len(P),rig.PART[space],dtype=np.uint8)
            t = UV[:,1].copy()
            if role=='scarf' or role.startswith('mantle'):
                levels = [0,2/6,4/6] if role=='scarf' else [.6,.8]
                rows = [P[np.isclose(t,k)].mean(0) for k in levels]
                scarf = role=='scarf'
                ids = out.chain('cloth_scarf' if scarf else 'cloth_coat_'+role[-1], 'torso', rows, swing=1. if scarf else .6)
                for k,i in zip(levels,ids):
                    part[t+1e-6>=k] = i
                chains[role] = ids
            elif role.startswith('binding'):
                part[:] = chains['mantle'+role[-1]][-1]
            elif role=='coat':
                part[P[:,1]<G[v.bones['hips']][1,3]+.12] = rig.PART['hips']
            col = np.frombuffer(bytes.fromhex(palette[material].lstrip('#')),np.uint8) / 255
            if material=='hair' and detail.startswith('lock'):
                # Broad colour families, not noise. Keep the root deeper and cooler.
                ao *= (.94,.99,1.06,1.)[int(detail[4:])%4]
            C = np.clip(ao[:,None]*col,0,1)
            # Both stock hair maps have a longitudinal sheen. Avoid the near-black tips
            # of Seed's UV islands. Accessories take their material and AO from vertices.
            hair = material == 'hair'
            if hair and recipe.get('strand_atlas'):
                UV = strand_paint.strand_uv(detail, UV)
            else:
                UV[:,1] = .09 + t*(.48 if style=='hobb' else .81)
            # Fine silhouette sections are already thin enough: a second black
            # hull would turn them into wires. Keep ink on the big masses.
            ink = not (hair and detail.startswith('wisp') and recipe.get('strand_atlas'))
            groups.setdefault((head, hair, roughness[material], ink), []).append((P,N,UV,file[name+'_i'],C,part))
    for (head,hair,rough,ink),pieces in groups.items():
        positions,normals,uvs,indices,colors,parts = zip(*pieces)
        starts=np.cumsum([0]+[len(p) for p in positions[:-1]])
        out.emit(np.concatenate(positions), np.concatenate(normals), np.concatenate(uvs),
                 np.concatenate([i.astype(int)+s for i,s in zip(indices,starts)]), hair_layer if hair else 'anime_white', hair_image if hair else rig.white(),
                 np.concatenate(colors), float(head), ink, part=np.concatenate(parts), rough=rough)
