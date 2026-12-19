import sys
from mesh import Mesh
import fairy_essence, agility_emblem, song_note
from export_soh import export

OUT = sys.argv[1]
GOLD = {"kind": "metal", "prim": (255, 236, 150), "env": (150, 72, 0)}
GOLD_DARK = {"kind": "metal", "prim": (235, 195, 100), "env": (110, 48, 0)}
MATS = {
    "gold": GOLD,
    "gold_dark": GOLD_DARK,
    "crystal": {"kind": "metal", "prim": (150, 210, 255), "env": (10, 40, 185)},
    "crystal_light": {"kind": "metal", "prim": (225, 245, 255), "env": (45, 115, 240)},
    "wing": {"kind": "xlu", "prim": (215, 235, 255), "alpha": 150},
    "wood": {"kind": "plain", "prim": (125, 66, 28)},
    "wood_dark": {"kind": "plain", "prim": (92, 46, 18)},
    "leaf": {"kind": "plain", "prim": (70, 165, 35)},
    "leaf_light": {"kind": "plain", "prim": (125, 205, 60)},
    "symbol": {"kind": "plain", "prim": (45, 30, 10)},
}


def split(mesh, mats):
    m = Mesh()
    for k in mats:
        if k in mesh.tris:
            m.tris[k] = mesh.tris[k]
    return m


written = []
fe = fairy_essence.build()
written += export(split(fe, ["gold", "crystal", "crystal_light"]), "object_gi_fairy_essence", "gGiFairyEssenceDL", MATS, OUT)
written += export(split(fe, ["wing"]), "object_gi_fairy_essence", "gGiFairyEssenceWingsDL", MATS, OUT)
written += export(agility_emblem.build(), "object_gi_agility_emblem", "gGiAgilityEmblemDL", MATS, OUT,
                  mat_order=["wood", "wood_dark", "leaf", "leaf_light", "gold"])
written += export(song_note.body(), "object_gi_song_note", "gGiSongNoteBodyDL", MATS, OUT, mat_order=["gold", "gold_dark"])
for b, name in (("A", "A"), ("C_UP", "CUp"), ("C_DOWN", "CDown"), ("C_LEFT", "CLeft"), ("C_RIGHT", "CRight")):
    written += export(song_note.symbol(b), "object_gi_song_note", f"gGiSongNoteSymbol{name}DL", MATS, OUT)
print(len(written), "files")
