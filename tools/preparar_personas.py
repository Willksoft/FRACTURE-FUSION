#!/usr/bin/env python3
"""Prepara la carpeta «personas» a partir de los recursos libres (CC0) de MakeHuman.

    python3 -I tools/preparar_personas.py MAKEHUMAN PAQUETES personas

MAKEHUMAN: la carpeta `makehuman/data` de https://github.com/makehumancommunity/makehuman
           (solo se leen sus recursos, que son CC0; no se usa nada de su código).
PAQUETES:  una carpeta con los paquetes de https://files.makehumancommunity.org/asset_packs/
           descomprimidos: system, hair01, shirts01, suits01, suits02 y skirts01.

Necesita numpy y Pillow. Se detiene si algún recurso no dice que es CC0.

Lo que escribe:
  datos.ffper   mallas, formas, esqueleto y pesos. Empieza por «FFPER1\\n», el tamaño
                del índice (4 bytes) y el índice en JSON, con la posición de cada
                bloque; los bloques van comprimidos con zlib.
  *.jpg, *.png  imágenes. Las de ropa y pelo van en gris: el color lo pone el programa.
"""
import json
import re
import struct
import sys
import zlib
from pathlib import Path

import numpy as np
from PIL import Image, ImageFilter

UNIT = 0.1  # MakeHuman mide en decímetros

# --- Lo que se elige --------------------------------------------------------------------

SKINS = [f"{age}_{ancestry}_{sex}" for age in ("young", "middleage", "old") for ancestry in ("african", "asian", "caucasian") for sex in ("female", "male")]

# nombre: (carpeta, tamaño de la imagen)
HAIR = {
    "short": ("system/x/hair/short02", 1536), "crew": ("system/x/hair/short01", 1536), "side": ("system/x/hair/short04", 1536),
    "swept": ("system/x/hair/short03", 1536), "afro": ("system/x/hair/afro01", 1536), "long": ("system/x/hair/long01", 1536),
    "ponytail": ("system/x/hair/ponytail01", 1536), "braid": ("system/x/hair/braid01", 1536), "bob": ("system/x/hair/bob01", 1536),
    "midlength": ("hair01/x/hair/toigo_curled_under_bob", 1536), "bangs": ("hair01/x/hair/toigo_blunt_bob_with_bangs", 1536),
}

# nombre: (carpeta, imagen, {grupo: componentes de la malla, del más grande al más pequeño}, opciones)
# Lo que no se nombra conserva su color. «top» y «bottom» toman el que elija la persona.
SUIT = {"top": [0], "bottom": [1]}
GARMENTS = {
    "jeans_f": ("system/x/clothes/female_casualsuit01", "vaqueros_f", {"bottom": [1]}, {"only": [1]}),
    "tee_f": ("system/x/clothes/female_casualsuit01", "camiseta_f", {"top": [0]}, {"only": [0], "clean": True}),
    "blouse": ("system/x/clothes/female_elegantsuit01", "blusa", SUIT, {}),
    "sport_f": ("system/x/clothes/female_sportsuit01", "deporte", SUIT, {"clean": True}),
    "tee_m": ("system/x/clothes/male_casualsuit06", "camiseta_m", SUIT, {"clean": True}),
    "shirt_m": ("system/x/clothes/male_casualsuit03", "camisa", SUIT, {}),
    "jeans_m": ("system/x/clothes/male_casualsuit03", "camisa", {"bottom": [1]}, {"only": [1]}),
    "jacket": ("system/x/clothes/male_casualsuit05", "chaqueta", {"top": [0, 3], "bottom": [1]}, {}),
    "overalls": ("system/x/clothes/male_worksuit01", "mono", {"bottom": [0], "top": [1]}, {}),
    "sweater": ("shirts01/x/clothes/toigo_fisherman_sweater", "jersey", {"top": [0]}, {}),
    "tucked": ("shirts01/x/clothes/toigo_basic_tucked_t-shirt", "camiseta_metida", {"top": [0]}, {}),
    "skirt": ("skirts01/x/clothes/toigo_long_full_skirt", "falda", {"bottom": [0]}, {"size": 1024}),
    "suit_m": ("suits01/x/clothes/toigo_male_suit_3", "traje", SUIT, {}),
    "suit_f": ("suits01/x/clothes/toigo_female_suit_2", "traje", SUIT, {}),
    "robe": ("suits02/x/clothes/donitz_monk_robe", "tunica", {"top": [0, 1, 2, 3]}, {}),
    "hood": ("suits02/x/clothes/donitz_monk_robe_hood_down", "tunica", {"top": [0]}, {}),
    "shoes_brown": ("system/x/clothes/shoes01", "zapatos_marron", {}, {"size": 512}),
    "shoes_black": ("system/x/clothes/shoes03", "zapatos_negro", {}, {"size": 512}),
    "trainers": ("system/x/clothes/shoes05", "zapatillas", {}, {"size": 512}),
}

FACE = """cheek/cheek-bones cheek/cheek-inner cheek/cheek-trans:down:up cheek/cheek-volume chin/chin-bones chin/chin-cleft
 chin/chin-height chin/chin-jaw-drop chin/chin-prognathism chin/chin-prominent chin/chin-width ears/ear-lobe ears/ear-scale
 ears/ear-wing ears/ear-shape:pointed:round ears/ear-trans:down:up eyebrows/eyebrows-angle:down:up eyebrows/eyebrows-trans:down:up eyes/eye-bag eyes/eye-corner1:down:up
 eyes/eye-corner2:down:up eyes/eye-epicanthus:in:out eyes/eye-eyefold-angle:down:up eyes/eye-eyefold:down:up eyes/eye-height1
 eyes/eye-height2 eyes/eye-height3 eyes/eye-push1:in:out eyes/eye-push2:in:out eyes/eye-scale eyes/eye-trans:in:out eyes/eye-trans:down:up
 forehead/forehead-nubian forehead/forehead-scale-vert forehead/forehead-temple forehead/forehead-trans:backward:forward
 head/head-fat head/head-scale-depth head/head-scale-horiz head/head-scale-vert head/head-back-scale-depth
 mouth/mouth-angles:down:up mouth/mouth-lowerlip-height mouth/mouth-lowerlip-volume mouth/mouth-lowerlip-width mouth/mouth-philtrum-volume
 mouth/mouth-scale-horiz mouth/mouth-scale-vert mouth/mouth-trans:down:up mouth/mouth-trans:backward:forward mouth/mouth-upperlip-height
 mouth/mouth-upperlip-volume mouth/mouth-upperlip-width mouth/mouth-laugh-lines:in:out mouth/mouth-dimples:in:out
 neck/neck-double neck/neck-scale-horiz neck/neck-scale-vert nose/nose-base:down:up nose/nose-curve:concave:convex nose/nose-flaring nose/nose-greek nose/nose-hump
 nose/nose-nostrils-width nose/nose-point:down:up nose/nose-point-width nose/nose-scale-depth nose/nose-scale-horiz nose/nose-scale-vert
 nose/nose-trans:down:up nose/nose-volume nose/nose-width1 nose/nose-width2 nose/nose-width3 nose/nose-septumangle
 measure/measure-shoulder-dist measure/measure-hips-circ measure/measure-waist-circ measure/measure-neck-circ measure/measure-upperleg-height measure/measure-lowerleg-height
 torso/torso-vshape torso/torso-scale-depth stomach/stomach-tone stomach/stomach-pregnant buttocks/buttocks-volume""".split()
HEAD_SHAPES = "diamond invertedtriangular oval rectangular round square triangular".split()
ASYMMETRY = "brown-1 brown-2 cheek-1 cheek-2 eye-1 eye-3 eye-4 eye-7 jaw-1 jaw-2 mouth-1 mouth-2 nose-1 nose-3 nose-4 temple-1 ear-1".split()

# --- Lectura ----------------------------------------------------------------------------

checked = {}


def check_free(path: Path, text: str) -> None:
    """Se detiene si el archivo no dice que es CC0, o si dice otra cosa."""
    head = text[:4000]
    free = re.search(r"\bCC-?0\b", head) is not None
    other = re.search(r"(?m)^#?\s*license:?\s+(?!CC-?0|text|Creative Commons CC0)", head)
    if not free or other:
        raise SystemExit(f"{path} no dice que sea CC0")
    checked[str(path)] = True


def read_obj(path: Path):
    points, coords, faces, face_coords, groups = [], [], [], [], []
    group = ""
    for line in path.read_text(errors="replace").splitlines():
        p = line.split()
        if not p:
            continue
        if p[0] == "v":
            points.append([float(x) for x in p[1:4]])
        elif p[0] == "vt":
            coords.append([float(x) for x in p[1:3]])
        elif p[0] == "g":
            group = p[1] if len(p) > 1 else ""
        elif p[0] == "f":
            corner = [x.split("/") for x in p[1:]]
            faces.append([int(c[0]) - 1 for c in corner])
            face_coords.append([int(c[1]) - 1 for c in corner])
            groups.append(group)
    return np.array(points), np.array(coords), faces, face_coords, groups


def read_target(path: Path, count: int) -> np.ndarray:
    text = path.read_text(errors="replace")
    check_free(path, text)
    out = np.zeros((count, 3))
    for line in text.splitlines():
        p = line.split()
        if len(p) == 4 and not line.startswith("#"):
            out[int(p[0])] = [float(x) for x in p[1:]]
    return out


def read_fit(path: Path):
    """Cómo se ajusta una malla al cuerpo: cada punto depende de tres del cuerpo."""
    text = path.read_text(errors="replace")
    scale = {}
    refs, weights, offsets, hidden, obj, material = [], [], [], [], None, None
    mode = ""
    for line in text.splitlines():
        p = line.split()
        if not p or line.startswith("#"):
            continue
        if p[0] in ("x_scale", "y_scale", "z_scale"):
            scale["xyz".index(p[0][0])] = [int(p[1]), int(p[2]), float(p[3])]
        elif p[0] == "obj_file":
            obj = p[1]
        elif p[0] == "material":
            material = p[1]
        elif p[0] == "verts":
            mode = "verts"
        elif p[0] == "delete_verts":
            mode = "delete"
        elif mode == "verts" and re.fullmatch(r"\d+", p[0]):
            if len(p) == 1:
                refs.append([int(p[0])] * 3), weights.append([1, 0, 0]), offsets.append([0, 0, 0])
            else:
                refs.append([int(x) for x in p[:3]]), weights.append([float(x) for x in p[3:6]])
                offsets.append([float(x) for x in p[6:9]] if len(p) >= 9 else [0, 0, 0])
        elif mode == "delete" and re.fullmatch(r"\d+", p[0]):
            k = 0
            while k < len(p):
                if k + 2 < len(p) and p[k + 1] == "-":
                    hidden += range(int(p[k]), int(p[k + 2]) + 1)
                    k += 3
                else:
                    hidden.append(int(p[k]))
                    k += 1
    folder = path.parent
    return {"scale": [scale.get(i, [0, 0, 0.0]) for i in range(3)], "refs": np.array(refs), "weights": np.array(weights, float),
            "offsets": np.array(offsets, float), "hidden": hidden, "obj": folder / obj, "material": folder / material if material else None, "text": text}


def read_material(path: Path) -> dict:
    out = {}
    for line in path.read_text(errors="replace").splitlines():
        p = line.split(None, 1)
        if len(p) == 2 and p[0].lower().endswith("texture"):
            out[p[0].lower()] = path.parent / p[1].strip()
    return out


def components(count: int, faces) -> list:
    """Trozos sueltos de la malla, del que más caras tiene al que menos."""
    parent = list(range(count))

    def find(a):
        while parent[a] != a:
            parent[a] = parent[parent[a]]
            a = parent[a]
        return a

    for f in faces:
        for v in f[1:]:
            parent[find(v)] = find(f[0])
    found = {}
    for i, f in enumerate(faces):
        found.setdefault(find(f[0]), []).append(i)
    return sorted(found.values(), key=lambda x: -len(x))


# --- Escritura --------------------------------------------------------------------------


class Store:
    def __init__(self):
        self.blobs, self.index = [], {}
        self.size = 0

    def add(self, name: str, data: np.ndarray, kind: str, scale: float = 1.0):
        """Guarda una tabla columna por columna y con los bytes separados: así se comprime mejor."""
        a = np.asarray(data)
        a = a.reshape(len(a), -1)
        if scale != 1.0:
            a = np.rint(a / scale)
        kind_np = {"i16": "<i2", "u16": "<u2", "u8": "u1"}[kind]
        info = np.iinfo(kind_np)
        if len(a) and (a.min() < info.min or a.max() > info.max):
            raise SystemExit(f"{name}: valores fuera de {kind}")
        columns = a.T.astype(kind_np)
        if kind == "i16" or kind == "u16":
            columns = np.diff(columns, axis=1, prepend=np.array(0, kind_np)).astype(kind_np)  # diferencia con el anterior
        raw = columns.tobytes()
        if kind != "u8":
            raw = np.frombuffer(raw, np.uint8).reshape(-1, 2).T.tobytes()
        packed = zlib.compress(raw, 9)
        self.index[name] = {"at": self.size, "size": len(packed), "rows": len(a), "columns": a.shape[1], "kind": kind, "scale": scale}
        self.blobs.append(packed)
        self.size += len(packed)

    def write(self, path: Path, extra: dict):
        head = json.dumps({"blobs": self.index, **extra}, separators=(",", ":")).encode()
        path.write_bytes(b"FFPER1\n" + struct.pack("<I", len(head)) + head + b"".join(self.blobs))


def linear(a):
    return np.power(np.clip(a, 0, 1), 2.2)


def display(a):
    return np.power(np.clip(a, 0, 1), 1 / 2.2)


def opened(path: Path, mode: str, size: int) -> np.ndarray:
    im = Image.open(path).convert(mode)
    if im.size != (size, size):
        im = im.resize((size, size), Image.LANCZOS)
    return np.asarray(im, float) / 255


def save(a: np.ndarray, path: Path, quality=86, **options):
    im = Image.fromarray(np.clip(np.rint(a * 255), 0, 255).astype(np.uint8))
    im.save(path, quality=quality, optimize=True, **options) if path.suffix == ".jpg" else im.save(path, optimize=True)


def covered(shape, coords: np.ndarray) -> np.ndarray:
    """Píxeles que caen bajo los centros de las caras."""
    x = np.clip((coords[:, 0] % 1 * shape[1]).astype(int), 0, shape[1] - 1)
    y = np.clip(((1 - coords[:, 1] % 1) % 1 * shape[0]).astype(int), 0, shape[0] - 1)
    return y, x


def painted_mask(size: int, coords, face_coords, faces) -> np.ndarray:
    from PIL import ImageDraw
    im = Image.new("L", (size, size))
    draw = ImageDraw.Draw(im)
    for i in faces:
        draw.polygon([(coords[k][0] * size, (1 - coords[k][1]) * size) for k in face_coords[i]], fill=255, outline=255)
    return np.asarray(im.filter(ImageFilter.MaxFilter(5))) > 0


def grown(color: np.ndarray, solid: np.ndarray) -> np.ndarray:
    """Extiende el color de lo opaco hacia lo transparente, para que no asome un borde oscuro."""
    out, weight = color * solid, solid.astype(float)
    total, amount = out.copy(), weight.copy()
    for radius in (2, 6, 18, 60):
        def blur(a):
            return np.asarray(Image.fromarray((np.clip(a, 0, 1) * 255).astype(np.uint8)).filter(ImageFilter.BoxBlur(radius)), float) / 255
        c, w = blur(out), blur(weight)
        empty = amount < 0.05
        total[empty], amount[empty] = c[empty], w[empty]
    return np.where(solid, color, np.where(amount > 0.004, total / np.maximum(amount, 0.004), color[solid].mean()))


def main(data: Path, packs: Path, out: Path):
    out.mkdir(parents=True, exist_ok=True)
    store = Store()
    extra: dict = {}

    # Cuerpo de partida, con las piezas auxiliares a las que se ajusta la ropa.
    path = data / "3dobjs/base.obj"
    check_free(path, path.read_text(errors="replace"))
    points, coords, faces, face_coords, groups = read_obj(path)
    count = len(points)
    store.add("base", points, "i16", 0.0005)

    def add_faces(name, faces, face_coords, coords):
        store.add(name + ".sides", np.array([len(f) for f in faces]), "u8")
        store.add(name + ".corners", np.array([v for f in faces for v in f]), "u16")
        uv = np.array([coords[k] for f in face_coords for k in f])
        store.add(name + ".uv", np.clip(uv, 0, 1), "u16", 1 / 65535)

    body = [i for i, g in enumerate(groups) if g == "body"]
    body_faces, body_coords = [faces[i] for i in body], [face_coords[i] for i in body]
    add_faces("body", body_faces, body_coords, coords)
    extra["bodyPoints"] = int(max(max(f) for f in body_faces)) + 1

    # Esqueleto, pesos y gestos de la cara.
    text = (data / "rigs/default.mhskel").read_text()
    rig = json.loads(text)
    weights = json.loads((data / "rigs/default_weights.mhw").read_text())
    for r in (rig, weights):
        if not re.match(r"CC-?0", r["license"], re.I):
            raise SystemExit("El esqueleto no es CC0")
    names, waiting = [], dict(rig["bones"])
    while waiting:  # los padres, antes que los hijos
        for n in sorted(waiting):
            if waiting[n]["parent"] is None or waiting[n]["parent"] in names:
                names.append(n)
                del waiting[n]
    extra["bones"] = [{"name": n, "parent": names.index(rig["bones"][n]["parent"]) if rig["bones"][n]["parent"] else -1,
                       "head": rig["joints"][rig["bones"][n]["head"]], "tail": rig["joints"][rig["bones"][n]["tail"]]} for n in names]
    skin = np.zeros((count, len(names)))
    for n, pairs in weights["weights"].items():
        for v, w in pairs:
            skin[v, names.index(n)] = w
    skin /= np.maximum(skin.sum(1, keepdims=True), 1e-9)

    def add_weights(name, w):
        w = np.where(w < 0.004, 0, w)
        keep = np.argsort(-w, axis=1)[:, :8]
        top = np.take_along_axis(w, keep, 1)
        top /= np.maximum(top.sum(1, keepdims=True), 1e-9)
        used = top > 0
        store.add(name + ".bones_n", used.sum(1), "u8")
        store.add(name + ".bones", keep[used], "u8")
        store.add(name + ".bones_w", np.rint(top[used] * 65535), "u16")

    add_weights("base", skin)
    extra["faceUnits"] = face_units(data / "poseunits", set(names))

    # Formas del cuerpo. Las que tocan pocos puntos se guardan sueltas.
    targets = data / "targets"

    def add_shape(name, move):
        moved = np.flatnonzero(np.abs(move).max(1) > 0.0004)
        if len(moved) == 0:
            return
        if len(moved) < count * 0.7:
            store.add("shape/" + name + ".at", moved, "u16")
            store.add("shape/" + name, move[moved], "i16", 0.0005)
        else:
            store.add("shape/" + name, move, "i16", 0.0005)

    macro = targets / "macrodetails"
    for f in sorted(macro.glob("universal-*.target")) + sorted(macro.glob("*-*male-*.target")):
        add_shape(f.stem, read_target(f, count))
    for sex in ("female", "male"):
        for age in ("baby", "child", "young", "old"):
            for end in ("minheight", "maxheight"):
                name = f"{sex}-{age}-averagemuscle-averageweight-{end}"
                add_shape(name, read_target(macro / "height" / (name + ".target"), count))
    for age in ("young", "old"):
        for cup in ("mincup", "maxcup"):
            add_shape(f"cup-{age}-{cup}", read_target(targets / f"breast/female-{age}-averagemuscle-averageweight-{cup}-averagefirmness.target", count))
    pairs = []
    for spec in FACE:
        name, *ends = spec.split(":")
        ends = ends or ["decr", "incr"]
        folder, base = name.split("/")
        label = base + ("" if ends == ["decr", "incr"] else "-" + "-".join(ends))
        for sign, end in zip("-+", ends):
            whole = targets / folder / f"{base}-{end}.target"
            files = [whole] if whole.exists() else [targets / folder / f"{side}-{base}-{end}.target" for side in "lr"]
            add_shape(label + sign, sum(read_target(f, count) for f in files))
        pairs.append(label)
    extra["traits"] = pairs
    for name in HEAD_SHAPES:
        add_shape("head-" + name, read_target(targets / f"head/head-{name}.target", count))
    extra["heads"] = HEAD_SHAPES
    for name in ASYMMETRY:
        for sign, side in zip("-+", "lr"):
            add_shape("asym-" + name + sign, read_target(targets / f"asym/asym-{name}-{side}.target", count))
    extra["asymmetry"] = ["asym-" + n for n in ASYMMETRY]

    # Mallas que se ajustan al cuerpo.
    parts = {}

    def add_part(name, fit_path, keep=None, groups_of=None):
        fit = read_fit(fit_path)
        check_free(fit_path, fit["text"])
        p, c, f, fc, _ = read_obj(fit["obj"])
        if len(p) != len(fit["refs"]):
            raise SystemExit(f"{name}: {len(p)} puntos y {len(fit['refs'])} ajustes")
        if keep is None:
            keep = range(len(f))
        used = sorted({v for i in keep for v in f[i]})
        new = {v: k for k, v in enumerate(used)}
        f2, fc2 = [[new[v] for v in f[i]] for i in keep], [fc[i] for i in keep]
        refs, w, d = fit["refs"][used], fit["weights"][used], fit["offsets"][used]
        store.add(name + ".refs", refs, "u16")
        store.add(name + ".blend", w, "i16", max(np.abs(w).max(), 1e-6) / 32000)
        store.add(name + ".offset", d, "i16", max(np.abs(d).max(), 1e-6) / 32000)
        add_faces(name, f2, fc2, c)
        if groups_of is not None:
            store.add(name + ".group", np.array([groups_of[i] for i in keep]), "u8")
        add_weights(name, np.clip((skin[refs] * w[:, :, None]).sum(1), 0, None))
        hidden = sorted(v for v in set(fit["hidden"]) if v < extra["bodyPoints"])
        if hidden:
            store.add(name + ".hides", np.array(hidden), "u16")
        parts[name] = {"scale": fit["scale"]}
        return fit, p, c, f, fc

    # Ojos: el globo, con su iris hundido, y la córnea aparte.
    eyes = packs / "system/x/eyes"
    fit = read_fit(eyes / "high-poly/high-poly.mhclo")
    _, c, f, fc, _ = read_obj(fit["obj"])
    middle = np.array([c[k].mean(0) for k in fc])
    cornea = (middle[:, 0] > 0.86) & (middle[:, 1] < 0.14)
    radius = np.minimum(np.hypot(*(middle - (0.7065, 0.703)).T), np.hypot(*(middle - (0.2905, 0.2905)).T))
    add_part("eyes", eyes / "high-poly/high-poly.mhclo", None, np.where(cornea, 2, np.where(radius < 0.114, 1, 0)))
    check_free(eyes / "materials/grey.mhmat", (eyes / "materials/grey.mhmat").read_text())
    white, iris = opened(eyes / "materials/brown_eye.png", "RGB", 1024), opened(eyes / "materials/grey_eye.png", "RGB", 1024)
    x, y = np.meshgrid((np.arange(1024) + 0.5) / 1024, 1 - (np.arange(1024) + 0.5) / 1024)
    r = np.minimum(np.hypot(x - 0.7065, y - 0.703), np.hypot(x - 0.2905, y - 0.2905))
    light = linear(iris) @ (0.2126, 0.7152, 0.0722)
    ring = (r > 0.045) & (r < 0.10)
    grey = display(np.clip(light / np.percentile(light[ring], 88) * 0.8, 0, 1))
    grey *= np.clip((r - 0.030) / 0.008, 0, 1) * 0.97 + 0.03  # la pupila
    grey *= 1 - 0.75 * np.clip((r - 0.098) / 0.012, 0, 1)      # el borde oscuro del iris
    inside = np.clip((0.1145 - r) / 0.004, 0, 1)[:, :, None]
    save(white * (1 - inside) + grey[:, :, None] * inside, out / "ojos.jpg", 90)

    teeth = packs / "system/x/teeth/teeth_base"
    add_part("teeth", teeth / "teeth_base.mhclo")
    a = opened(teeth / "teeth.png", "RGBA", 1024)
    save(a[:, :, :3] * a[:, :, 3:] + (1 - a[:, :, 3:]) * (0.7, 0.45, 0.42), out / "dientes.jpg", 85)
    tongue = packs / "system/x/tongue/tongue01"
    add_part("tongue", tongue / "tongue01.mhclo")
    save(opened(tongue / "tongue01_diffuse.png", "RGB", 512), out / "lengua.jpg", 85)

    def cutout(image: Path, size: int, target: Path, top: float, flat=1.0):
        a = opened(image, "RGBA", size)
        solid = a[:, :, 3] > 0.35
        light = linear(a[:, :, :3]) @ (0.2126, 0.7152, 0.0722)
        level = np.percentile(light[solid], 85)
        grey = display(np.clip(np.power(np.maximum(light / max(level, 1e-4), 1e-6), flat) * top, 0, 1))
        grey = grown(grey, solid)
        # Pocos tonos: no se nota y ocupa mucho menos.
        save(np.dstack([np.rint(grey * 63) / 63, np.rint(a[:, :, 3] * 31) / 31]), target)

    for k in (1, 3, 6, 8, 10, 12):
        folder = packs / f"system/x/eyebrows/eyebrow{k:03d}"
        add_part(f"brows{k}", folder / f"eyebrow{k:03d}.mhclo")
        cutout(folder / f"eyebrow{k:03d}.png", 512, out / f"cejas{k}.png", 0.6)
    for k in (1, 2):
        folder = packs / f"system/x/eyelashes/eyelashes{k:02d}"
        add_part(f"lashes{k}", folder / f"eyelashes{k:02d}.mhclo")
        cutout(folder / f"eyelashes{k:02d}.png", 512, out / f"pestanas{k}.png", 0.6)
    for name, (folder, size) in HAIR.items():
        folder = packs / folder
        fit, *_ = add_part("hair_" + name, next(folder.glob("*.mhclo")))
        cutout(read_material(fit["material"])["diffusetexture"], size, out / f"pelo_{name}.png", 0.72, 0.8)
        print("pelo", name)

    made = set()
    for name, (folder, image, wanted, options) in GARMENTS.items():
        folder = packs / folder
        fit = read_fit(next(folder.glob("*.mhclo")))
        p, c, f, fc, _ = read_obj(fit["obj"])
        pieces = components(len(p), f)
        group = np.zeros(len(f), int)
        for key, ids in wanted.items():
            for k in ids:
                group[pieces[k]] = {"top": 1, "bottom": 2}[key]
        keep = sorted(i for k in options["only"] for i in pieces[k]) if "only" in options else None
        add_part("wear_" + name, next(folder.glob("*.mhclo")), keep, group)
        parts["wear_" + name]["image"] = image
        if image in made:
            continue
        made.add(image)
        look = read_material(fit["material"])
        size = options.get("size", 2048)
        a = opened(look["diffusetexture"], "RGB", size)
        if "aomaptexture" in look and look["aomaptexture"].exists():
            a = display(linear(a) * (0.35 + 0.65 * opened(look["aomaptexture"], "RGB", size)[:, :, :1]))
        if options.get("clean"):  # sin dibujos: solo queda la tela
            for ids in (wanted.get("top", []),):
                for k in ids:
                    mask = painted_mask(size, c, fc, pieces[k])
                    usual = np.median(a[mask], 0)
                    odd = np.abs(a - usual).max(2) > 0.10
                    odd = np.asarray(Image.fromarray((odd * 255).astype(np.uint8)).filter(ImageFilter.MaxFilter(5))) > 0
                    rng = np.random.default_rng(1)
                    plain = a[mask & ~odd]
                    a[mask & odd] = plain[rng.integers(0, len(plain), int((mask & odd).sum()))].mean(0)
        light = linear(a) @ (0.2126, 0.7152, 0.0722)
        result = a.copy()
        for other, (place, same, ids, _) in GARMENTS.items():  # la túnica y su capucha usan la misma imagen
            if same != image:
                continue
            if other != name:
                fit2 = read_fit(next((packs / place).glob("*.mhclo")))
                p, c, f, fc, _ = read_obj(fit2["obj"])
                pieces = components(len(p), f)
            for k in sorted(k for ks in ids.values() for k in ks):
                mask = painted_mask(size, c, fc, pieces[k])
                level = max(np.percentile(light[mask], 80), 1e-3)
                result[mask] = display(np.clip(light[mask] / level * 0.78, 0, 1))[:, None]
        save(result, out / f"ropa_{image}.jpg", 82)
        normal = look.get("normalmaptexture")
        if normal and normal.exists():
            save(opened(normal, "RGB", size), out / f"ropa_{image}_n.jpg", 82)
            parts["wear_" + name]["normal"] = True
        print("ropa", name)
    for name, part in parts.items():  # las que comparten imagen comparten su relieve
        if "image" in part and (out / f"ropa_{part['image']}_n.jpg").exists():
            part["normal"] = True
    extra["parts"] = parts

    # Pieles, llevadas todas al mismo tono claro: el definitivo lo pone el programa.
    front = np.array([np.mean([coords[k] for k in q], 0) for q, f in zip(body_coords, body_faces)
                      if 1.5 < np.mean([points[v][1] for v in f]) < 4.8 and np.mean([points[v][2] for v in f]) > 0.7])
    extra["skins"] = {}
    for name in SKINS:
        folder = packs / "system/x/skins" / name
        material = folder / (name + ".mhmat")
        check_free(material, material.read_text())
        a = linear(opened(read_material(material)["diffusetexture"], "RGB", 2048))
        usual = np.median(a[covered(a.shape, front)], 0)
        # Las oscuras se aclaran menos, para no quemar las palmas de las manos.
        tone = [0.70, 0.525, 0.42] if "african" in name else [0.90, 0.755, 0.665]
        extra["skins"][name] = tone
        save(display(a * (linear(np.array(tone)) / usual)), out / f"piel_{name}.jpg", 84)
        print("piel", name, display(usual).round(2))
    store.write(out / "datos.ffper", extra)
    total = sum(f.stat().st_size for f in out.iterdir())
    print(f"{len(checked)} recursos CC0 comprobados; {total / 1e6:.1f} MB")


def face_units(folder: Path, names: set) -> dict:
    """Giro de cada hueso en cada gesto de la cara, como eje por ángulo, con Y hacia arriba."""
    info = json.loads((folder / "face-poseunits.json").read_text())
    if info["license"] != "CC0":
        raise SystemExit("Los gestos de la cara no son CC0")
    lines = (folder / "face-poseunits.bvh").read_text().splitlines()
    channels, bone = [], None
    at = 0
    for at, line in enumerate(lines):
        p = line.split()
        if p and p[0] in ("ROOT", "JOINT"):
            bone = p[1]
        elif p and p[0] == "CHANNELS":
            channels += [(bone, c) for c in p[2:]]
        elif p and p[0] == "MOTION":
            break
    rows = [[float(x) for x in l.split()] for l in lines[at + 3:] if l.strip()]
    up = np.array([[1, 0, 0], [0, 0, 1], [0, -1, 0]], float)  # de Z arriba a Y arriba
    out = {}
    for name, row in zip(info["framemapping"], rows):
        turn = {}
        for (bone, channel), value in zip(channels, row):
            if channel.endswith("rotation"):
                a, axis = np.radians(value), "XYZ".index(channel[0])
                i, j = (axis + 1) % 3, (axis + 2) % 3
                m = np.eye(3)
                m[i, i] = m[j, j] = np.cos(a)
                m[j, i], m[i, j] = np.sin(a), -np.sin(a)
                turn[bone] = turn.get(bone, np.eye(3)) @ m
        found = {}
        for bone, m in turn.items():
            m = up @ m @ up.T
            angle = np.arccos(np.clip((np.trace(m) - 1) / 2, -1, 1))
            if angle > 1e-3 and bone in names:
                axis = np.array([m[2, 1] - m[1, 2], m[0, 2] - m[2, 0], m[1, 0] - m[0, 1]]) / (2 * np.sin(angle))
                found[bone] = [round(float(x), 5) for x in axis * angle]
        if found:
            out[name] = found
    return out


if __name__ == "__main__":
    if len(sys.argv) != 4:
        raise SystemExit(__doc__)
    main(*(Path(a) for a in sys.argv[1:]))
