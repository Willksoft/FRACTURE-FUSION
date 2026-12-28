"""Crea y calcula proyectos de FRACTURE-FUSION desde Python.

    import ffusion

    p = ffusion.Project()
    caja = p.add("box", size=(2, 2, 2))
    rota = p.add("voronoi_fracture", caja, pieces=40)
    p.show(p.add("explode", rota, amount=0.4))
    p.save("caja.ffp")
    p.render("caja.png", final=True)

Usa el programa ffusion-cli. Si no está en el PATH, indica dónde está en la
variable de entorno FFUSION_CLI.
Al calcular un proyecto se ejecuta sin preguntar el código Python que contenga: abre solo los de confianza.
 `ffusion-cli nodes` lista los nodos y sus valores.
"""
import json
import os
import shutil
import subprocess
import tempfile


class Error(Exception):
    """Lo que ha dicho el programa al fallar."""


def _cli(*args):
    program = os.environ.get("FFUSION_CLI") or shutil.which("ffusion-cli")
    if not program:
        raise Error("No se encuentra ffusion-cli. Indica dónde está en la variable FFUSION_CLI")
    done = subprocess.run([program, *map(str, args)], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if done.returncode:
        # info cuenta los errores de cada nodo junto con los resultados.
        lines = done.stdout.decode("utf-8", "replace").splitlines()
        why = [line for line in lines if line.startswith("error")]
        raise Error("\n".join(why + [done.stderr.decode("utf-8", "replace").strip()]))
    return done.stdout.decode("utf-8", "replace")


class Project:
    """Red de nodos. Un nodo se nombra por el número que devuelve add() o por su nombre."""

    def __init__(self, path=None):
        self.path = None
        self.data = {"format": "fracture-fusion", "version": 2, "display": 0,
                     "timeline": {"last": 120, "fps": 24}, "nodes": []}
        if path is not None:
            with open(path, encoding="utf-8") as f:
                self.data = json.load(f)
            if not isinstance(self.data, dict) or self.data.get("format") != "fracture-fusion":
                raise Error("%s no es un proyecto de FRACTURE-FUSION" % path)
            self.path = os.path.abspath(path)

    @property
    def nodes(self):
        return self.data["nodes"]

    def node(self, which):
        for n in self.nodes:
            if which in (n["id"], n["name"]):
                return n
        raise Error("No hay ningún nodo «%s»" % which)

    def add(self, type, /, *inputs, name=None, **values):
        """Añade un nodo conectado a otros. Una entrada libre se indica con None."""
        links = [self.node(i)["id"] if i is not None else 0 for i in inputs]
        number = max((n["id"] for n in self.nodes), default=0) + 1
        x = min((self.node(i)["position"][0] for i in links if i), default=220 * sum(not any(n["inputs"]) for n in self.nodes))
        y = max((self.node(i)["position"][1] for i in links if i), default=-120) + 120
        self.nodes.append({"id": number, "type": type, "name": name or "%s_%d" % (type, number),
                           "position": [x, y], "inputs": links, "params": {}})
        self.set(number, **values)
        self.data["display"] = number
        return number

    def connect(self, source, target, slot=0):
        links = self.node(target)["inputs"]
        links.extend([0] * (slot + 1 - len(links)))
        links[slot] = self.node(source)["id"]

    def set(self, node, /, **values):
        params = self.node(node)["params"]
        for key, value in values.items():
            params[key] = list(value) if isinstance(value, tuple) else value

    def animate(self, node, param, keys):
        """Fija valores en fotogramas: animate("caja", "size", {1: (1, 1, 1), 24: (2, 2, 2)})."""
        self.node(node).setdefault("keys", {})[param] = [
            [frame, list(v) if isinstance(v, tuple) else v] for frame, v in sorted(keys.items())]

    def timeline(self, last, fps=24):
        self.data["timeline"] = {"last": last, "fps": fps}

    def show(self, node):
        """Elige el nodo que se ve, se exporta y se renderiza."""
        self.data["display"] = self.node(node)["id"]

    def save(self, path=None):
        path = path or self.path
        if not path:
            raise Error("Falta el nombre del archivo")
        self._write(path)
        self.path = os.path.abspath(path)

    def info(self):
        """Calcula el proyecto y devuelve el resumen de cada nodo."""
        return self._run("info")

    def export(self, path, frames=None):
        """Guarda la geometría como OBJ. frames: un número o una pareja (primero, último)."""
        self._run("export", "-o", path, *_frames(frames))

    def render(self, path, size=(1280, 720), frames=None, final=False, samples=64):
        """Guarda una imagen PNG. Con final=True usa luces y materiales."""
        extra = ["--final", "--samples", samples] if final else []
        self._run("render", "-o", path, "--size", "%dx%d" % tuple(size), *extra, *_frames(frames))

    def _write(self, path):
        with open(path, "w", encoding="utf-8") as f:
            json.dump(self.data, f, indent=2, ensure_ascii=False)
            f.write("\n")

    def _run(self, command, *args):
        # Junto al proyecto, para que las rutas relativas a sus archivos sigan valiendo.
        folder = os.path.dirname(self.path) if self.path else None
        handle, copy = tempfile.mkstemp(suffix=".ffp", dir=folder)
        os.close(handle)
        try:
            self._write(copy)
            # Quien ejecuta este programa ya ha decidido confiar en el proyecto.
            return _cli(command, copy, "--allow-scripts", *args)
        finally:
            os.remove(copy)


def _frames(frames):
    if frames is None:
        return []
    return ["--frame", frames] if isinstance(frames, int) else ["--frames", "%d-%d" % tuple(frames)]
