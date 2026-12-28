#include "cook_helpers.h"

#include "ff/files.h"
#include "ff/look.h"
#include "ff/mesh_io.h"
#include "ff/texture.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_exception.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

using namespace ff;
using namespace fftest;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::MessageMatches;

namespace {

/// Escribe un GLTF con sus datos aparte.
struct Gltf {
    std::string data, views, accessors;
    int count = 0;

    template <class T>
    int add(const std::vector<T>& values, const char* type, int perRow, int component) {
        const size_t start = data.size();
        data.append(reinterpret_cast<const char*>(values.data()), values.size() * sizeof(T));
        while (data.size() % 4) data += '\0';
        views += (count ? "," : "") + std::string("{\"buffer\":0,\"byteOffset\":") + std::to_string(start) + ",\"byteLength\":" + std::to_string(values.size() * sizeof(T)) + "}";
        accessors += (count ? "," : "") + std::string("{\"bufferView\":") + std::to_string(count) + ",\"componentType\":" + std::to_string(component) +
                     ",\"count\":" + std::to_string(values.size() / size_t(perRow)) + ",\"type\":\"" + type + "\"}";
        return count++;
    }
    int floats(const std::vector<float>& values, const char* type, int perRow) { return add(values, type, perRow, 5126); }
    std::filesystem::path write(const TempDir& dir, const std::string& rest) const {
        dir.write("a.bin", data);
        return dir.write("a.gltf", "{\"asset\":{\"version\":\"2.0\"}," + rest + ",\"accessors\":[" + accessors + "],\"bufferViews\":[" + views +
                                       "],\"buffers\":[{\"uri\":\"a.bin\",\"byteLength\":" + std::to_string(data.size()) + "}]}");
    }
};

/// Un brazo de dos huesos: el de arriba gira un cuarto de vuelta en un segundo.
/// La malla está en un objeto movido, que no debe contar.
std::filesystem::path arm(const TempDir& dir, const std::string& mode = "LINEAR") {
    Gltf f;
    f.floats({0, 0, 0, 1, 0, 0, 0, 2, 0}, "VEC3", 3);
    f.add<uint16_t>({0, 1, 2}, "SCALAR", 1, 5123);
    f.add<uint8_t>({0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0}, "VEC4", 4, 5121);
    f.floats({1, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0}, "VEC4", 4);  // pesos sin repartir a 1
    f.floats({1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -1, 0, 1}, "MAT4", 16);
    f.floats({0, 1}, "SCALAR", 1);
    const float h = std::sqrt(0.5f);
    if (mode == "CUBICSPLINE") f.floats({0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, h, h, 0, 0, 0, 0}, "VEC4", 4);
    else f.floats({0, 0, 0, 1, 0, 0, h, h}, "VEC4", 4);
    return f.write(dir, R"("scenes":[{"nodes":[0,2]}],
        "nodes":[{"children":[1]},{"translation":[0,1,0]},{"mesh":0,"skin":0,"translation":[50,0,0]}],
        "meshes":[{"primitives":[{"attributes":{"POSITION":0,"JOINTS_0":2,"WEIGHTS_0":3},"indices":1}]}],
        "skins":[{"joints":[0,1],"inverseBindMatrices":4}],
        "animations":[{"name":"saludo","samplers":[{"input":5,"output":6,"interpolation":")" + mode + R"("}],
                       "channels":[{"sampler":0,"target":{"node":1,"path":"rotation"}}]}])");
}

/// Un cuadrado que avanza dos metros en un segundo.
const char* kFbx = R"(; FBX 7.4.0 project file
FBXHeaderExtension:  {
	FBXHeaderVersion: 1003
	FBXVersion: 7400
}
GlobalSettings:  {
	Version: 1000
	Properties70:  {
		P: "UpAxis", "int", "Integer", "",2
		P: "UpAxisSign", "int", "Integer", "",1
		P: "FrontAxis", "int", "Integer", "",1
		P: "FrontAxisSign", "int", "Integer", "",-1
		P: "CoordAxis", "int", "Integer", "",0
		P: "CoordAxisSign", "int", "Integer", "",1
		P: "UnitScaleFactor", "double", "Number", "",100
	}
}
Objects:  {
	Geometry: 100, "Geometry::hoja", "Mesh" {
		Vertices: *12 {
			a: 0,0,0,1,0,0,1,0,1,0,0,1
		}
		PolygonVertexIndex: *4 {
			a: 0,1,2,-4
		}
		GeometryVersion: 124
		LayerElementMaterial: 0 {
			Version: 101
			Name: ""
			MappingInformationType: "AllSame"
			ReferenceInformationType: "IndexToDirect"
			Materials: *1 {
				a: 0
			}
		}
		Layer: 0 {
			Version: 100
			LayerElement:  {
				Type: "LayerElementMaterial"
				TypedIndex: 0
			}
		}
	}
	Model: 200, "Model::hoja", "Mesh" {
		Version: 232
	}
	Material: 400, "Material::rojo", "" {
		Version: 102
		ShadingModel: "lambert"
		Properties70:  {
			P: "DiffuseColor", "Color", "", "A",1,0,0
		}
	}
	AnimationStack: 300, "AnimStack::avanza", "" {
		Properties70:  {
			P: "LocalStop", "KTime", "Time", "",46186158000
			P: "ReferenceStop", "KTime", "Time", "",46186158000
		}
	}
	AnimationLayer: 301, "AnimLayer::base", "" {
	}
	AnimationCurveNode: 302, "AnimCurveNode::T", "" {
		Properties70:  {
			P: "d|X", "Number", "", "A",0
			P: "d|Y", "Number", "", "A",0
			P: "d|Z", "Number", "", "A",0
		}
	}
	AnimationCurve: 303, "AnimCurve::", "" {
		Default: 0
		KeyVer: 4008
		KeyTime: *2 {
			a: 0,46186158000
		}
		KeyValueFloat: *2 {
			a: 0,2
		}
		KeyAttrFlags: *1 {
			a: 4
		}
		KeyAttrDataFloat: *4 {
			a: 0,0,0,0
		}
		KeyAttrRefCount: *1 {
			a: 2
		}
	}
}
Connections:  {
	C: "OO",200,0
	C: "OO",100,200
	C: "OO",400,200
	C: "OO",301,300
	C: "OO",302,301
	C: "OP",302,200, "Lcl Translation"
	C: "OP",303,302, "d|X"
}
)";

Geometry at(Bench& b, NodeId id, int frame) {
    const auto r = b.cooker.cook(b.graph, id, {}, {}, frame);
    if (!r.geometry) throw std::runtime_error(r.reports.at(id).message);
    return *r.geometry;
}

NodeId bone(Bench& b, const char* path) {
    return b.add("curve", {{"shape", std::string("points")}, {"path", std::string(path)}, {"smooth", false}, {"points", 3}});
}

}  // namespace

TEST_CASE("personaje: la piel de un GLTF sigue a sus huesos", "[characters]") {
    TempDir dir;
    const std::string mode = GENERATE("LINEAR", "CUBICSPLINE", "STEP");
    INFO(mode);
    const auto path = arm(dir, mode);
    const Geometry still = loadMesh(path);
    CHECK(still.positions()[2].isApprox(Vec3(0, 2, 0), 1e-5f));  // el objeto de la malla no la mueve

    Bench b;
    const NodeId id = b.add("import_character", {{"path", toUtf8(path)}, {"loop", false}});
    CHECK(b.graph.dependsOnTime(id));
    CHECK(at(b, id, 1).positions()[2].isApprox(Vec3(0, 2, 0), 1e-5f));
    const Vec3 half = at(b, id, 13).positions()[2];
    if (mode == "LINEAR") CHECK((half - Vec3(-std::sqrt(0.5f), 1 + std::sqrt(0.5f), 0)).norm() < 1e-4f);
    if (mode == "STEP") CHECK((half - Vec3(0, 2, 0)).norm() < 1e-4f);
    const Geometry end = at(b, id, 25);
    CHECK((end.positions()[2] - Vec3(-1, 1, 0)).norm() < 1e-4f);
    CHECK((end.positions()[1] - Vec3(1, 0, 0)).norm() < 1e-4f);
    CHECK(at(b, id, 100).positions()[2].isApprox(end.positions()[2], 1e-4f));  // sin repetir, se queda al final

    // Repetida, vuelve a empezar; al doble de velocidad, llega antes.
    b.graph.setParam(id, "loop", true);
    CHECK((at(b, id, 25).positions()[2] - Vec3(0, 2, 0)).norm() < 1e-4f);
    b.graph.setParam(id, "speed", 0.5);
    b.graph.setParam(id, "loop", false);
    CHECK((at(b, id, 49).positions()[2] - Vec3(-1, 1, 0)).norm() < 1e-4f);
}

TEST_CASE("personaje: ajustar el tamaño no cambia con la postura, y la imagen se queda pegada", "[characters]") {
    TempDir dir;
    const auto path = arm(dir);
    Bench b;
    const NodeId id = b.add("import_character", {{"path", toUtf8(path)}, {"fit", true}, {"loop", false}});
    const Geometry a = at(b, id, 1), c = at(b, id, 25);
    CHECK((a.positions()[1] - a.positions()[0] - (c.positions()[1] - c.positions()[0])).norm() < 1e-4f);
    CHECK(c.points.find<Vec3>(attr::rest) != nullptr);
    CHECK(*c.points.find<Vec3>(attr::rest) == *a.points.find<Vec3>(attr::rest));
    CHECK_FALSE(c.points.has("_source"));
}

TEST_CASE("personaje: formas alternativas de un GLTF, con datos dispersos", "[characters]") {
    TempDir dir;
    Gltf f;
    f.floats({0, 0, 0, 1, 0, 0, 0, 1, 0}, "VEC3", 3);
    f.floats({0, 1}, "SCALAR", 1);
    f.floats({0, 1}, "SCALAR", 1);
    f.add<uint8_t>({2}, "SCALAR", 1, 5121);
    f.floats({0, 3, 0}, "VEC3", 3);
    f.accessors += R"(,{"componentType":5126,"count":3,"type":"VEC3","sparse":{"count":1,"indices":{"bufferView":3,"componentType":5121},"values":{"bufferView":4}}})";
    const auto path = f.write(dir, R"("nodes":[{"mesh":0}],"meshes":[{"weights":[0.5],"primitives":[{"attributes":{"POSITION":0},"targets":[{"POSITION":5}]}]}],
        "animations":[{"samplers":[{"input":1,"output":2}],"channels":[{"sampler":0,"target":{"node":0,"path":"weights"}}]}])");
    CHECK((loadMesh(path).positions()[2] - Vec3(0, 2.5f, 0)).norm() < 1e-5f);
    Bench b;
    const NodeId id = b.add("import_character", {{"path", toUtf8(path)}, {"loop", false}});
    CHECK((at(b, id, 1).positions()[2] - Vec3(0, 1, 0)).norm() < 1e-5f);
    CHECK((at(b, id, 25).positions()[2] - Vec3(0, 4, 0)).norm() < 1e-5f);
}

TEST_CASE("personaje: un FBX se lee con su material, sus ejes y su animación", "[characters]") {
    TempDir dir;
    const auto path = dir.write("a.fbx", kFbx);
    const Geometry g = loadMesh(path);
    REQUIRE(g.primCount() == 1);
    CHECK(g.pointCount() == 4);
    CHECK((g.bounds().max - Vec3(1, 1, 0)).norm() < 1e-4f);  // en el archivo, arriba es Z
    CHECK((Materials(g).prim(0).color - Vec3(1, 0, 0)).norm() < 0.02f);
    Bench b;
    const NodeId id = b.add("import_character", {{"path", toUtf8(path)}, {"loop", false}});
    CHECK((at(b, id, 25).bounds().max - Vec3(3, 1, 0)).norm() < 1e-3f);
    CHECK((at(b, id, 13).bounds().max - Vec3(2, 1, 0)).norm() < 0.05f);
}

TEST_CASE("personaje: los fallos se explican", "[characters]") {
    TempDir dir;
    Bench b;
    const auto node = [&](const std::filesystem::path& path, int clip = 1) { return b.add("import_character", {{"path", toUtf8(path)}, {"clip", clip}}); };
    CHECK_THAT(b.error(b.add("import_character")), ContainsSubstring("archivo"));
    CHECK_THAT(b.error(node(arm(dir), 2)), ContainsSubstring("solo trae 1"));
    CHECK_THAT(b.error(node(dir.write("mal.fbx", "Kaydara FBX Binary  roto"))), ContainsSubstring("FBX"));
    saveMesh(unitCube(), dir.path / "quieto.glb");
    CHECK_THAT(b.warning(node(dir.path / "quieto.glb")), ContainsSubstring("animación"));
    saveMesh(unitCube(), dir.path / "a.obj");
    CHECK_THAT(b.error(node(dir.path / "a.obj")), ContainsSubstring("GLTF"));
}

TEST_CASE("personaje: un archivo dañado da un error, no un fallo", "[characters]") {
    TempDir dir;
    const bool fbx = GENERATE(false, true);
    if (!fbx) arm(dir);
    const std::string good = fbx ? std::string(kFbx) : readFile(dir.path / "a.gltf");
    const std::string name = fbx ? "mal.fbx" : "mal.gltf";
    uint32_t random = 99;
    for (int i = 0; i < 300; ++i) {
        std::string bad = good;
        for (int k = 0; k < 2; ++k) {
            random = random * 1664525 + 1013904223;
            // Se cambian sobre todo números, que es lo que lleva a leer fuera de sitio.
            const size_t place = bad.find_first_of("0123456789", (random >> 8) % bad.size());
            if (place != std::string::npos) bad[place] = char('0' + (random >> 4) % 10);
        }
        const auto path = dir.write(name, bad);
        Bench b;
        b.cooker.cook(b.graph, b.add("import_character", {{"path", toUtf8(path)}}), {}, {}, 9);
    }
    SUCCEED();
}

TEST_CASE("huesos: girar uno arrastra lo que va detrás, con ejes que giran con él", "[characters]") {
    Bench b;
    const NodeId line = bone(b, "0 0 0\n0 1 0\n0 2 0");
    REQUIRE(b.geometry(line).pointCount() == 3);
    const NodeId second = b.add("bone_rotate", {{"joint", 2}, {"angles", Vec3(0, 0, 90)}}, {line});
    CHECK((b.geometry(second).positions()[2] - Vec3(-1, 1, 0)).norm() < 1e-5f);
    // Primero el hueso 1 un cuarto de vuelta en X; doblar después el 2 en Z sigue yendo hacia -X.
    const NodeId first = b.add("bone_rotate", {{"joint", 1}, {"angles", Vec3(90, 0, 0)}}, {line});
    CHECK((b.geometry(first).positions()[2] - Vec3(0, 0, 2)).norm() < 1e-5f);
    const NodeId both = b.add("bone_rotate", {{"joint", 2}, {"angles", Vec3(0, 0, 90)}}, {first});
    CHECK((b.geometry(both).positions()[2] - Vec3(-1, 0, 1)).norm() < 1e-5f);
    CHECK_FALSE(b.error(b.add("bone_rotate", {{"joint", 3}}, {line})).empty());
    CHECK_FALSE(b.error(b.add("bone_rotate", {{"chain", 2}}, {line})).empty());
    CHECK_THAT(b.error(b.add("bone_rotate", {}, {b.add("box")})), ContainsSubstring("curva"));
}

TEST_CASE("huesos: una cadena que nace en otra se mueve con ella", "[characters]") {
    Bench b;
    const NodeId body = bone(b, "0 0 0\n0 1 0\n0 2 0"), arm = bone(b, "0 1 0\n1 1 0\n2 1 0"), hand = bone(b, "2 1 0\n2 2 0\n2 3 0");
    const NodeId all = b.add("merge", {}, {body, arm, hand});
    const Geometry g = b.geometry(b.add("bone_rotate", {{"joint", 1}, {"angles", Vec3(0, 0, 90)}}, {all}));
    REQUIRE(g.pointCount() == 9);
    CHECK((g.positions()[5] - Vec3(-1, 2, 0)).norm() < 1e-5f);
    CHECK((g.positions()[8] - Vec3(-3, 2, 0)).norm() < 1e-5f);
    // Girar el brazo no mueve el cuerpo.
    const Geometry h = b.geometry(b.add("bone_rotate", {{"chain", 2}, {"angles", Vec3(0, 0, 90)}}, {all}));
    CHECK((h.positions()[2] - Vec3(0, 2, 0)).norm() < 1e-5f);
    CHECK((h.positions()[5] - Vec3(0, 3, 0)).norm() < 1e-5f);
}

TEST_CASE("huesos: la punta llega a su destino sin estirarse", "[characters]") {
    Bench b;
    const NodeId line = bone(b, "0 0 0\n0 1 0\n0 2 0");
    const NodeId id = b.add("bone_reach", {{"target", Vec3(1, 0.5f, 0.3f)}, {"bend", Vec3(0, 0, 5)}}, {line});
    const Geometry g = b.geometry(id);
    const auto& p = g.positions();
    CHECK((p[2] - Vec3(1, 0.5f, 0.3f)).norm() < 1e-3f);
    CHECK(std::abs((p[1] - p[0]).norm() - 1) < 1e-4f);
    CHECK(std::abs((p[2] - p[1]).norm() - 1) < 1e-4f);
    CHECK(p[1].z() > 0.3f);  // el codo, hacia donde se pide
    const NodeId distant = b.add("bone_reach", {{"target", Vec3(10, 0, 0)}}, {line});
    CHECK_THAT(b.warning(distant), ContainsSubstring("lejos"));
    CHECK((b.geometry(distant).positions()[2] - Vec3(2, 0, 0)).norm() < 1e-4f);
    b.graph.setParam(id, "mix", 0.0);
    CHECK((b.geometry(id).positions()[2] - Vec3(0, 2, 0)).norm() < 1e-4f);
}

TEST_CASE("huesos: la malla los sigue", "[characters]") {
    Bench b;
    const NodeId line = bone(b, "0 0 0\n0 1 0\n0 2 0");
    const NodeId mesh = b.add("subdivide", {}, {b.add("box", {{"size", Vec3(0.3f, 2, 0.3f)}, {"center", Vec3(0, 1, 0)}})});
    const NodeId same = b.add("bone_deform", {}, {mesh, line, line});
    const Geometry before = b.geometry(mesh), still = b.geometry(same);
    for (size_t i = 0; i < before.pointCount(); ++i) CHECK((before.positions()[i] - still.positions()[i]).norm() < 1e-5f);

    // Si gira todo el esqueleto, gira toda la malla sin deformarse.
    const NodeId turned = b.add("bone_rotate", {{"joint", 1}, {"angles", Vec3(0, 0, 90)}}, {line});
    const Geometry whole = b.geometry(b.add("bone_deform", {}, {mesh, line, turned}));
    for (size_t i = 0; i < before.pointCount(); ++i) {
        const Vec3 p = before.positions()[i];
        CHECK((whole.positions()[i] - Vec3(-p.y(), p.x(), p.z())).norm() < 1e-4f);
    }
    CHECK(whole.points.has(attr::rest));

    // Doblada por la mitad, la base no se mueve y la punta sí.
    const NodeId bent = b.add("bone_rotate", {{"joint", 2}, {"angles", Vec3(0, 0, 90)}}, {line});
    const Bounds box = b.geometry(b.add("bone_deform", {{"softness", 0.0}}, {mesh, line, bent})).bounds();
    CHECK(std::abs(box.min.y() - before.bounds().min.y()) < 0.02f);
    CHECK(box.min.x() < -0.8f);
    CHECK(box.max.y() < 1.4f);
    CHECK_FALSE(b.error(b.add("bone_deform", {}, {mesh, line, b.add("merge", {}, {line, bent})})).empty());
}
