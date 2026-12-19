"""Export Mesh objects to Ship of Harkinian's XML display-list resources (same format as soh/assets/custom/objects)."""
import os
import numpy as np

COMBINE_PLAIN = ('<SetCombineLERP A0="G_CCMUX_0" B0="G_CCMUX_0" C0="G_CCMUX_0" D0="G_CCMUX_SHADE" '
                 'Aa0="G_ACMUX_0" Ab0="G_ACMUX_0" Ac0="G_ACMUX_0" Ad0="G_ACMUX_1" '
                 'A1="G_CCMUX_COMBINED" B1="G_CCMUX_0" C1="G_CCMUX_PRIMITIVE" D1="G_CCMUX_0" '
                 'Aa1="G_ACMUX_0" Ab1="G_ACMUX_0" Ac1="G_ACMUX_0" Ad1="G_ACMUX_COMBINED"/>')
COMBINE_XLU = ('<SetCombineLERP A0="G_CCMUX_0" B0="G_CCMUX_0" C0="G_CCMUX_0" D0="G_CCMUX_SHADE" '
               'Aa0="G_ACMUX_0" Ab0="G_ACMUX_0" Ac0="G_ACMUX_0" Ad0="G_ACMUX_PRIMITIVE" '
               'A1="G_CCMUX_COMBINED" B1="G_CCMUX_0" C1="G_CCMUX_PRIMITIVE" D1="G_CCMUX_0" '
               'Aa1="G_ACMUX_0" Ab1="G_ACMUX_0" Ac1="G_ACMUX_0" Ad1="G_ACMUX_COMBINED"/>')
COMBINE_METAL = ('<SetCombineLERP A0="G_CCMUX_PRIMITIVE" B0="G_CCMUX_ENVIRONMENT" C0="G_CCMUX_TEXEL0" D0="G_CCMUX_ENVIRONMENT" '
                 'Aa0="G_ACMUX_0" Ab0="G_ACMUX_0" Ac0="G_ACMUX_0" Ad0="G_ACMUX_1" '
                 'A1="G_CCMUX_COMBINED" B1="G_CCMUX_0" C1="G_CCMUX_SHADE" D1="G_CCMUX_0" '
                 'Aa1="G_ACMUX_0" Ab1="G_ACMUX_0" Ac1="G_ACMUX_0" Ad1="G_ACMUX_COMBINED"/>')
OTHER_H = ('<SetOtherMode Cmd="G_SETOTHERMODE_H" Sft="4" Length="20" G_AD_NOISE="1" G_CD_MAGICSQ="1" G_CK_NONE="1" '
           'G_CYC_2CYCLE="1" G_PM_NPRIMITIVE="1" G_TC_FILT="1" G_TD_CLAMP="1" G_TF_BILERP="1" G_TL_TILE="1" '
           'G_TP_PERSP="1" G_TT_NONE="1"/>')
OTHER_L_OPA = '<SetOtherMode Cmd="G_SETOTHERMODE_L" Sft="0" Length="32" G_AC_NONE="1" G_RM_AA_ZB_OPA_SURF2="1" G_RM_FOG_SHADE_A="1" G_ZS_PIXEL="1"/>'
OTHER_L_XLU = '<SetOtherMode Cmd="G_SETOTHERMODE_L" Sft="0" Length="32" G_AC_NONE="1" G_RM_AA_ZB_XLU_SURF2="1" G_RM_FOG_SHADE_A="1" G_ZS_PIXEL="1"/>'


def material_xml(spec):
    kind = spec["kind"]
    r, g, b = spec["prim"]
    a = spec.get("alpha", 255)
    out = ['<DisplayList Version="0">', '\t<PipeSync/>']
    if kind == "metal":
        out += [
            "\t" + COMBINE_METAL,
            '\t<SetGeometryMode G_CULL_BACK="1" G_FOG="1" G_LIGHTING="1" G_SHADE="1" G_SHADING_SMOOTH="1" G_TEXTURE_GEN="1" G_TEXTURE_GEN_LINEAR="1" G_ZBUFFER="1"/>',
            '\t<ClearGeometryMode G_CULL_FRONT="1" G_LOD="1"/>',
            "\t" + OTHER_H,
            "\t" + OTHER_L_OPA,
            '\t<Texture S="1984" T="1984" Level="0" Tile="0" On="1"/>',
            '\t<SetEnvColor R="%d" G="%d" B="%d" A="255"/>' % tuple(spec["env"]),
            '\t<TileSync/>',
            '\t<SetTextureImage Path="objects/gameplay_keep/gEffUnknown11Tex" Format="G_IM_FMT_I" Size="G_IM_SIZ_8b_LOAD_BLOCK" Width="1"/>',
            '\t<SetTile Format="G_IM_FMT_I" Size="G_IM_SIZ_8b_LOAD_BLOCK" Line="0" TMem="0" Tile="7" Palette="0" Cms0="G_TX_WRAP" Cms1="G_TX_NOMIRROR" Cmt0="G_TX_WRAP" Cmt1="G_TX_NOMIRROR" MaskS="0" ShiftS="0" MaskT="0" ShiftT="0"/>',
            '\t<LoadSync/>',
            '\t<LoadBlock Tile="7" Uls="0" Ult="0" Lrs="511" Dxt="512" />',
            '\t<PipeSync/>',
            '\t<SetTile Format="G_IM_FMT_I" Size="G_IM_SIZ_8b" Line="4" TMem="0" Tile="0" Palette="0" Cms0="G_TX_WRAP" Cms1="G_TX_NOMIRROR" Cmt0="G_TX_WRAP" Cmt1="G_TX_NOMIRROR" MaskS="5" ShiftS="0" MaskT="5" ShiftT="0"/>',
            '\t<SetTileSize T="0" Uls="0" Ult="0" Lrs="124" Lrt="124"/>',
        ]
    else:
        xlu = kind == "xlu"
        out += [
            "\t" + (COMBINE_XLU if xlu else COMBINE_PLAIN),
            '\t<SetGeometryMode G_ZBUFFER="1" G_SHADE="1" G_CULL_BACK="1" G_FOG="1" G_LIGHTING="1" G_SHADING_SMOOTH="1"/>',
            '\t<ClearGeometryMode G_CULL_FRONT="1" G_TEXTURE_GEN="1" G_TEXTURE_GEN_LINEAR="1" G_LOD="1"/>',
            "\t" + OTHER_H,
            "\t" + (OTHER_L_XLU if xlu else OTHER_L_OPA),
            '\t<Texture S="65535" T="65535" Level="0" Tile="0" On="1"/>',
        ]
    out.append('\t<SetPrimColor M="0" L="0" R="%d" G="%d" B="%d" A="%d"/>' % (r, g, b, a))
    out += ['\t<EndDisplayList/>', '</DisplayList>', '']
    return "\n".join(out)


def _byte(v):
    return int(round(max(-1.0, min(1.0, v)) * 127)) & 0xFF


def export(mesh, folder, dl_name, materials, out_root, mat_order=None):
    """Write <dl_name> plus its material, vertex and triangle resources into out_root/folder.
    Returns the list of resource files written."""
    obj_dir = os.path.join(out_root, folder)
    os.makedirs(obj_dir, exist_ok=True)
    files = {}
    main = ['<DisplayList Version="0">']
    order = mat_order or list(mesh.tris.keys())
    for idx, mat in enumerate(order):
        tris = mesh.tris.get(mat, [])
        if not tris:
            continue
        mat_file = f"mat_{dl_name}_{mat}"
        vtx_file = f"{dl_name}_vtx_{idx}"
        tri_file = f"{dl_name}_tri_{idx}"
        files[mat_file] = material_xml(materials[mat])
        vtx = ['<Vertex Version="0">']
        tri = ['<DisplayList Version="0">']
        clean = []
        for a, b, c in tris:
            ra, rb, rc = (np.round(p) for p in (a, b, c))
            ni = np.cross(rb - ra, rc - ra)
            nf = np.cross(b - a, c - a)
            if np.linalg.norm(ni) < 1e-6 or np.dot(ni, nf) <= 0:
                continue
            clean.append((ra, rb, rc))
        tris = clean
        for start in range(0, len(tris), 10):
            batch = tris[start:start + 10]
            tri.append(f'\t<LoadVertices Path="objects/{folder}/{vtx_file}" VertexBufferIndex="0" VertexOffset="{start * 3}" Count="{len(batch) * 3}"/>')
            for k, (a, b, c) in enumerate(batch):
                n = np.cross(b - a, c - a)
                n /= np.linalg.norm(n)
                for p in (a, b, c):
                    vtx.append('\t<Vtx X="%d" Y="%d" Z="%d" S="0" T="0" R="%d" G="%d" B="%d" A="255"/>' % (
                        int(round(p[0])), int(round(p[1])), int(round(p[2])), _byte(n[0]), _byte(n[1]), _byte(n[2])))
                tri.append(f'\t<Triangle1 V00="{k * 3}" V01="{k * 3 + 1}" V02="{k * 3 + 2}"/>')
        vtx += ['</Vertex>', '']
        tri += ['\t<EndDisplayList/>', '</DisplayList>', '']
        files[vtx_file] = "\n".join(vtx)
        files[tri_file] = "\n".join(tri)
        main.append(f'\t<CallDisplayList Path="objects/{folder}/{mat_file}"/>')
        main.append(f'\t<CallDisplayList Path="objects/{folder}/{tri_file}"/>')
    main += ['\t<EndDisplayList/>', '</DisplayList>', '']
    files[dl_name] = "\n".join(main)
    for name, text in files.items():
        with open(os.path.join(obj_dir, name), "w") as f:
            f.write(text)
    return list(files)
