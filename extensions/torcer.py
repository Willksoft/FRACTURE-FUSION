# Ejemplo de extensión. Copia este archivo en la carpeta de extensiones
# (menú Python → Abrir la carpeta de extensiones) y reinicia el programa.
from math import cos, radians, sin

NODE = {
    "id": "torcer",
    "label": "Torcer",
    "category": "Modificar",
    "description": "Gira cada altura un poco más que la anterior.",
    "inputs": ["Geometría"],
    "params": [
        {"name": "angle", "label": "Grados por metro", "type": "float", "default": 45, "min": -180, "max": 180},
        {"name": "spin", "label": "Girar con el tiempo", "type": "bool", "default": False},
    ],
    "animated": True,
}


def cook(geo, p):
    turn = p.time * 90 if p.spin else 0
    for i, (x, y, z) in enumerate(geo.points):
        t = radians(p.angle * y + turn)
        geo.points[i] = (x * cos(t) + z * sin(t), y, z * cos(t) - x * sin(t))
