# Proceso que ejecuta el código Python de los nodos. El programa le envía cada
# petición por la entrada estándar y recibe la respuesta por la salida.
import array
import builtins
import io
import json
import os
import random
import struct
import sys
import traceback
import types

if sys.platform == "win32":
    import msvcrt
    msvcrt.setmode(0, os.O_BINARY)
    msvcrt.setmode(1, os.O_BINARY)
_in = os.fdopen(os.dup(0), "rb")
_out = os.fdopen(os.dup(1), "wb")
# Lo que lea o escriba el código del usuario no debe mezclarse con las peticiones.
_null = os.open(os.devnull, os.O_RDWR)
os.dup2(_null, 0)
os.dup2(_null, 1)
sys.stdin = io.StringIO()


def _seed_numpy():
    seed = getattr(sys.modules.get("numpy.random"), "seed", None)
    if seed:
        seed(0)
    return bool(seed)


def _import(*args, **kwargs):
    # NumPy se inicia al azar: se fija en cuanto el código lo importa.
    global _seeded
    module = _real_import(*args, **kwargs)
    if not _seeded:
        _seeded = _seed_numpy()
    return module


_seeded = False
_real_import = builtins.__import__
builtins.__import__ = _import

# Atributos que el programa espera de un tipo concreto, se escriban como se escriban.
_REAL = {"size", "age", "roughness", "metal", "emission", "glass"}
_WHOLE = {"piece", "inside", "material"}


class Vectors:
    """Lista de vectores (x, y, z) guardados seguidos en memoria."""

    def __init__(self, values=()):
        self.data = values if isinstance(values, array.array) else array.array("f", (c for v in values for c in _three(v)))

    def __len__(self):
        return len(self.data) // 3

    def _at(self, i):
        n = len(self)
        if i < 0:
            i += n
        if not 0 <= i < n:
            raise IndexError("no existe el elemento %d; hay %d" % (i, n))
        return 3 * i

    def __getitem__(self, i):
        if isinstance(i, slice):
            return [self[k] for k in range(*i.indices(len(self)))]
        k = self._at(i)
        return tuple(self.data[k:k + 3])

    def __setitem__(self, i, value):
        k = self._at(i)
        self.data[k], self.data[k + 1], self.data[k + 2] = _three(value)

    def __iter__(self):
        d = iter(self.data)
        return zip(d, d, d)

    def append(self, value):
        self.data.extend(_three(value))

    def numpy(self):
        """Matriz de NumPy de N×3 sobre los mismos datos: cambiarla cambia la geometría."""
        import numpy
        return numpy.frombuffer(self.data, dtype=numpy.float32).reshape(-1, 3)


def _three(v):
    x, y, z = v
    return float(x), float(y), float(z)


def _column(name, values, count):
    # Siempre una copia: cambiar el origen después no debe cambiar el atributo.
    if isinstance(values, Vectors):
        column = Vectors(array.array("f", values.data))
    elif isinstance(values, array.array):
        column = array.array(values.typecode, values)
    else:
        if isinstance(values, (int, float)):
            values = [values] * count
        elif isinstance(values, tuple) and len(values) == 3 and count != 3:
            values = [values] * count
        values = values.tolist() if hasattr(values, "tolist") else list(values)
        if values and isinstance(values[0], (tuple, list)):
            column = Vectors(values)
        elif all(isinstance(v, int) for v in values):  # incluye los valores lógicos
            column = array.array("i", values)
        else:
            column = array.array("f", values)
    if isinstance(column, array.array):
        if name in _WHOLE:
            column = array.array("i", (int(v) for v in column))
        elif column.typecode not in "fi" or name in _REAL:
            column = array.array("f", column)
    if len(column) != count:
        raise ValueError("hacen falta %d valores y hay %d" % (count, len(column)))
    return column


class Attributes:
    """Columnas con nombre, como en un diccionario: geo.point["v"] = ..."""

    def __init__(self, owner, count):
        self._columns = {}
        self._owner = owner
        self._count = count

    def __contains__(self, name):
        return name in self._columns

    def __iter__(self):
        return iter(self._columns)

    def __getitem__(self, name):
        if name not in self._columns:
            raise KeyError("no existe el atributo «%s»; hay: %s" % (name, ", ".join(self._columns) or "ninguno"))
        return self._columns[name]

    def __setitem__(self, name, values):
        self._columns[str(name)] = _column(str(name), values, self._count())

    def __delitem__(self, name):
        del self._columns[name]

    def get(self, name, default=None):
        return self._columns.get(name, default)

    def keys(self):
        return self._columns.keys()

    def _grow(self, skip=None):
        for name, c in self._columns.items():
            if name != skip:
                c.append((0, 0, 0) if isinstance(c, Vectors) else 0)


class Geometry:
    """Puntos, caras y sus atributos."""

    def __init__(self):
        self.clear()

    def clear(self):
        self._points = Vectors()
        self.starts = array.array("i", [0])
        self.vertices = array.array("i")
        self.point = Attributes(self, lambda: len(self._points))
        self.prim = Attributes(self, lambda: len(self.starts) - 1)
        self.detail = Attributes(self, lambda: 1)
        self.volumes = ()  # entradas de las que viene el humo

    @property
    def points(self):
        """Posiciones: geo.points[i] = (x, y, z)."""
        return self._points

    @points.setter
    def points(self, values):
        new = Vectors(array.array("f", values.data)) if isinstance(values, Vectors) else Vectors(values.tolist() if hasattr(values, "tolist") else values)
        if len(new) != len(self._points) and (self.point._columns or len(self.vertices)):
            raise ValueError("hay %d puntos y se dan %d; usa geo.clear() para empezar de cero" % (len(self._points), len(new)))
        self._points = new

    @property
    def faces(self):
        """Lista con los puntos de cada cara. Para cambiarlas, asigna otra lista."""
        return [tuple(self.vertices[a:b]) for a, b in zip(self.starts, self.starts[1:])]

    @faces.setter
    def faces(self, faces):
        starts, vertices = array.array("i", [0]), array.array("i")
        for f in faces:
            vertices.extend(int(i) for i in f)
            starts.append(len(vertices))
        if len(starts) != len(self.starts):
            self.prim = Attributes(self, lambda: len(self.starts) - 1)
        self.starts, self.vertices = starts, vertices

    def add_point(self, position):
        """Añade un punto y devuelve su número."""
        self._points.append(position)
        self.point._grow()
        return len(self._points) - 1

    def add_face(self, points):
        """Añade una cara, con sus puntos en sentido antihorario vista desde fuera."""
        self.vertices.extend(int(i) for i in points)
        self.starts.append(len(self.vertices))
        self.prim._grow()
        return len(self.starts) - 2


def _read(n):
    data = _in.read(n)
    if len(data) != n:
        os._exit(0)  # el programa se ha cerrado
    return data


def _load(header, index):
    if header is None:
        return None
    g = Geometry()
    g.volumes = (index,) if header["volumes"] else ()
    for table, name, kind, count in header["columns"]:
        raw = array.array("i" if kind == "i" else "f")
        raw.frombytes(_read(4 * count))
        if table == "topology":
            setattr(g, name, raw)
        elif table == "point" and name == "P":
            g._points = Vectors(raw)
        else:
            getattr(g, table)._columns[name] = Vectors(raw) if kind == "v" else raw
    return g


def _dump(g):
    columns, blobs = [], []

    def put(table, name, c):
        raw = c.data if isinstance(c, Vectors) else c
        if isinstance(c, Vectors) and len(raw) % 3:
            raise ValueError("«%s» no tiene tres números por elemento" % name)
        kind = "i" if table == "topology" or (raw is c and c.typecode == "i") else "f"
        if raw.typecode != kind:
            raw = array.array(kind, raw)
        columns.append([table, name, "v" if isinstance(c, Vectors) else kind, len(raw)])
        blobs.append(raw.tobytes())

    put("point", "P", g._points)
    put("topology", "starts", g.starts)
    put("topology", "vertices", g.vertices)
    for table in ("point", "prim", "detail"):
        t = getattr(g, table)
        for name, c in t._columns.items():
            if len(c) != t._count():
                raise ValueError("el atributo «%s» tiene %d valores y hacen falta %d" % (name, len(c), t._count()))
            put(table, name, c)
    return {"columns": columns, "volumes": list(g.volumes)}, blobs


def _explain(name):
    """Mensaje breve, con la línea del código del usuario en la que ha fallado."""
    kind, error, trace = sys.exc_info()
    line = error.lineno if isinstance(error, SyntaxError) and error.filename == name else None
    for frame in traceback.extract_tb(trace):
        if frame.filename == name:
            line = frame.lineno
    if isinstance(error, SyntaxError):
        what = "%s: %s" % (kind.__name__, error.msg)
    elif isinstance(error, KeyError) and error.args:
        what = str(error.args[0]) if " " in str(error.args[0]) else "KeyError: %r" % error.args[0]
    else:
        what = "%s: %s" % (kind.__name__, error) if str(error) else kind.__name__
    return ("Línea %d: " % line if line else "") + what


def _run(request, inputs):
    name = request["name"]
    module = types.ModuleType("nodo")
    sys.modules["nodo"] = module  # lo consultan dataclasses y otros módulos
    space = module.__dict__
    space.update(Geometry=Geometry, Vectors=Vectors)
    code = compile(request["code"], name, "exec")
    random.seed(0)  # el mismo proyecto da siempre el mismo resultado
    _seed_numpy()
    if request["op"] == "describe":
        exec(code, space)
        if not isinstance(space.get("NODE"), dict) or not callable(space.get("cook")):
            raise ValueError("falta NODE o la función cook")
        return space["NODE"], None
    geo = inputs[0] if inputs and inputs[0] is not None else Geometry()
    values = dict(request["params"], inputs=inputs, frame=request["frame"], fps=request["fps"], time=request["time"])
    if request["op"] == "inline":
        space.update(values, geo=geo)
        exec(code, space)
        result = space.get("geo")
    else:
        exec(code, space)
        result = space["cook"](geo, types.SimpleNamespace(**values))
        if result is None:
            result = geo
    if not isinstance(result, Geometry):
        raise TypeError("el resultado debe ser una Geometry, no %s" % type(result).__name__)
    return None, result


def _reply(header, blobs=()):
    text = json.dumps(header, ensure_ascii=False).encode("utf-8", "replace")
    _out.write(struct.pack("<I", len(text)) + text)
    for b in blobs:
        _out.write(b)
    _out.flush()


if sys.version_info < (3, 8):
    os._exit(3)
_reply({"ready": sys.version.split()[0]})
while True:
    request = json.loads(_read(struct.unpack("<I", _read(4))[0]))
    printed = sys.stdout = sys.stderr = io.StringIO()
    header, blobs = {}, []
    try:
        inputs = [_load(h, i) for i, h in enumerate(request["inputs"])]
        node, geometry = _run(request, inputs)
        if node is not None:
            header["node"] = json.loads(json.dumps(node))
        else:
            header["geometry"], blobs = _dump(geometry)
    except BaseException:
        header, blobs = {"error": _explain(request["name"])}, []
    header["log"] = printed.getvalue()[:2000]
    _reply(header, blobs)
    request = inputs = node = geometry = None
