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
    rider = style == 'mara_rider'
    stage = rider or style == 'mara_stage'
    if stage:
        from . import stage_halo
        for code,side in [('L','left'),('R','right')]:
            for kind,joint in [('upperarm','UpperArm'),('forearm','LowerArm'),('thigh','UpperLeg'),('foot','Foot')]:
                j = v.bones[side+joint]; transforms[kind+'_'+code] = G[j] @ np.linalg.inv(v.rest[j])
        palette.update(oxblood='#b43550',rose='#de6378',ink='#383040',ivory='#f5e6df',brass='#ecbd79',
                       plum='#73556d',leather='#4c374b',sole='#352c38')
    roughness = dict(hair=.46, brass=.29, scarf=.94, coat=.88, lapel=.88, mantle=.92, trim=.72, leather=.61,
                     oxblood=.70,rose=.63,ink=.67,ivory=.84,plum=.74,sole=.91)
    if rider:
        from . import rider_cloth
        palette.update(rider_cloth.PALETTE);roughness.update(rider_cloth.ROUGH)
    groups = {}  # Mesh.add packs one roughness byte per vertex in the batch
    chains = {}
    jacket = []  # sample one displacement field so facings and buttons keep their relief
    with np.load(Path(__file__).with_name(style+'.npz'), allow_pickle=False) as file:
        for key in file.files:
            if not key.endswith('_v'):
                continue
            name = key[:-2]; role,material,detail = name.split('_',2)
            data = file[key].astype(float)
            P, N, UV, ao = data[:,:3],data[:,3:6],data[:,6:8],data[:,8]
            head = role=='head'
            space = role[:-1]+'_'+role[-1] if role[-1:] in ('L','R') and role[:-1]+'_'+role[-1] in transforms else role
            if space not in transforms:
                if stage: raise ValueError(f'No Mara stage attachment for {role}')
                space = 'torso'
            bindP,bindN = P,N
            M = transforms[space]
            P = P @ M[:3,:3].T + M[:3,3]
            N = N @ np.linalg.inv(M[:3,:3]); N /= np.maximum(np.linalg.norm(N,axis=1)[:,None],1e-8)
            part = np.full(len(P),rig.PART[space],dtype=np.uint8)
            if rider and role.startswith('thigh') and detail in ('Forefall','Godet','Hindfall'):
                # A single gore runs from belt to hem. Pin its top to the hips;
                # the closely spaced rows around the hip pivot join into the leg.
                top = bindP[:,1] >= v.rest[v.bones['leftUpperLeg']][1,3]
                hip = transforms['hips']; P[top] = bindP[top] @ hip[:3,:3].T + hip[:3,3]
                N[top] = bindN[top] @ np.linalg.inv(hip[:3,:3]); N[top] /= np.maximum(np.linalg.norm(N[top],axis=1,keepdims=True),1e-8)
                part[top] = rig.PART['hips']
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
            rough, ink = roughness[material], 1.
            if stage and hair:
                tint, rough, ink, UV = stage_halo.material(detail,UV,bindP,bindN)
                C = np.clip(C*tint,0,1)
            elif hair and recipe.get('strand_atlas'):
                tint, rough, ink = strand_paint.lock_material(detail, UV)
                C = np.clip(C * tint, 0, 1)
                UV = strand_paint.strand_uv(detail, UV)
            elif rider and material != 'brass':
                UV = rider_cloth.mapped_uv(UV)
            else:
                UV[:,1] = .09 + t*(.48 if style=='hobb' else .81)
            seat = stage and role=='torso' and detail.startswith('seat')
            if seat and detail.startswith('seatBodice' if rider else 'seatBolero'):
                base = P.copy()
                out.cloth_fit(base,part,tri=file[name+'_i'].reshape(-1,3),n=N)
                delta = base-P
                delta *= np.minimum(1.,.012/np.maximum(np.linalg.norm(delta,axis=1),1e-8))[:,None]
                jacket.append((P,delta))
            painted = hair or (rider and material!='brass')
            groups.setdefault((head, painted, rough, ink, seat), []).append((P,N,UV,file[name+'_i'],C,part))
    if rider:
        # Measure the *posed* linen surface, not a guessed ellipse or nearest
        # vertex. The fitted linen is already in the mesh, in matching metres.
        lining = [vtx['p'][np.asarray(idx).reshape(-1,3)] for vtx,idx in out.mesh.parts
                  if len(vtx) and out.mesh.layers[vtx['layer'][0]]==hair_layer
                  and np.min(vtx['uv'][:,1])>=rider_cloth.SUIT[0]-.0001
                  and np.max(vtx['uv'][:,1])<=rider_cloth.SUIT[1]+.0001]
        if not lining: raise ValueError('Missing linen under the fitted kirtle')
        lining = np.concatenate(lining)
    if jacket:
        from scipy.spatial import cKDTree
        sewn = cKDTree(np.concatenate([p for p,_ in jacket])); deltas = np.concatenate([d for _,d in jacket])
    for (head,hair,rough,ink,seat),pieces in groups.items():
        positions,normals,uvs,indices,colors,parts = zip(*pieces)
        starts=np.cumsum([0]+[len(p) for p in positions[:-1]])
        P = np.concatenate(positions)
        if seat:
            dist,ix=sewn.query(P,k=4); w=1/np.maximum(dist,1e-6)**2
            P += np.einsum('ij,ijk->ik',w/w.sum(1,keepdims=True),deltas[ix])
            if rider:
                y = P[:,1]; front = (y>.975)&(y<1.160)&(P[:,2]>.045)&(abs(P[:,0])<.083)
                z = rider_cloth.front_depth(lining,P[front,:2])
                blend = np.clip(np.minimum((y[front]-.975)/.015,(1.160-y[front])/.025),0,1)
                P[front,2] += blend*np.maximum(z+.006-P[front,2],0)
        out.emit(P, np.concatenate(normals), np.concatenate(uvs),
                 np.concatenate([i.astype(int)+s for i,s in zip(indices,starts)]), hair_layer if hair else 'anime_white', hair_image if hair else rig.white(),
                 np.concatenate(colors), float(head), ink, part=np.concatenate(parts), rough=rough)
