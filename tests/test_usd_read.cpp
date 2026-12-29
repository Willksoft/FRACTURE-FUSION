#include "cook_helpers.h"

#include "formats/usd_read.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace fftest;
using Catch::Approx;

namespace {

/// Un cuadrado de un metro que avanza dos en X en un segundo, guardado en binario. La cara
/// va repetida 4000 veces, para que las listas de números iguales se compriman mucho.
const std::string_view kBinary =
    "5058522d555344430008000000000000c503000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000001000000000000000400000005000000000000000a0000000b0000000c000000"
    "0d0000000e000000a00f00000000000016000000000000000050000000000105000f0200ffffffcf500000000004803e000000000000340000000000"
    "0000005f01000000010100ffffffffffffffffffffffffffffff9b2f00fd0100ffffffffffffffffffffffffffffff9550fdfdfdfdfd000000000000"
    "04000000000000000000000000000000000000000000803f00000000000000000000803f0000803f00000000000000000000803f0000000001000000"
    "000000000d00000020000000000000000200000000000000000000000000000000000000000038403c01000000003000080000000000000002000000"
    "00000000000000000000174002000000000017401700000000000000e800000000000000d50000000000000000f5143b2d29006d6574657273506572"
    "556e697400737461727454696d65436f646500656e640c00fa2d61007072696d4368696c6472656e0000737065636966696572004d65736800747970"
    "654e616d6500706f696e74730066616365566572746578436f751100f40a496e64696365730078666f726d4f703a7472616e736c6174651200f20f4f"
    "726465720070726f7065727469657300696e745b5d0064656661756c7462002033661200f0186f75626c653300746f6b656e5b5d0076617269616269"
    "6c6974790074696d6553616d706c657300000000000000000011000000000000001a0000000000000000f00802000000155055550101010106fa0800"
    "f808f8000cfc05690000000000000000910000803f0000094000010000080020c041080011581000112906005000002a4008070041000b4064080031"
    "2900100800310b408008003303a0a6080011120800310b40f00800311880130800330b4014080011010800312c40280900a00b803401000000002e00"
    "19000000000000001e0000000000000000f00c010000000105455514540100fc05f908f70802f60bf40ef00d04ef0700000000000000070000000000"
    "000009000000000000000070010000000100000d0000000000000000b0ffffffff150506fef102fd0b000000000000000090000000001110ff01fe07"
    "000000000000000b0000000000000000900100000001140002ff0c0000000000000000a0030000001510000504040b00000000000000009000000000"
    "150007fffb0600000000000000544f4b454e53000000000000000000007c01000000000000ed00000000000000535452494e47530000000000000000"
    "00690200000000000008000000000000004649454c44530000000000000000000071020000000000009b000000000000004649454c44534554530000"
    "00000000000c030000000000002e00000000000000504154485300000000000000000000003a03000000000000490000000000000053504543530000"
    "00000000000000000083030000000000004200000000000000";

std::string binary() {
    const auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    std::string out;
    for (size_t i = 0; i + 1 < kBinary.size(); i += 2) out += char(digit(kBinary[i]) * 16 + digit(kBinary[i + 1]));
    return out;
}

std::string usda(const std::string& body, const std::string& header = "metersPerUnit = 1") { return "#usda 1.0\n(\n" + header + "\n)\n" + body; }

/// Un triángulo de lado 1 con lo que se le añada.
std::string triangle(const std::string& name, const std::string& more = "", const std::string& about = "") {
    return "def Mesh \"" + name + "\" (\n" + about + "\n)\n{\npoint3f[] points = [(0, 0, 0), (1, 0, 0), (0, 1, 0)]\nint[] faceVertexCounts = [3]\nint[] faceVertexIndices = [0, 1, 2]\n" + more + "\n}\n";
}

const std::string kMove = "uniform token[] xformOpOrder = [\"xformOp:translate\"]\ndouble3 xformOp:translate";

formats::Parts read(const std::string& bytes, ImportOptions options = {}, const std::filesystem::path& path = "prueba.usd") { return formats::readUsd(bytes, path, options); }

void checkPoint(const Vec3& got, const Vec3& expected) {
    INFO(got.transpose() << " y se esperaba " << expected.transpose());
    CHECK((got - expected).norm() < 1e-4f);
}

bool warned(const std::vector<std::string>& warnings, const std::string& text) {
    return std::any_of(warnings.begin(), warnings.end(), [&](const std::string& w) { return w.find(text) != std::string::npos; });
}

}  // namespace

TEST_CASE("USD: una malla con uvs, agujeros y caras al revés") {
    const auto parts = read(usda(R"(def Mesh "a"
{
    point3f[] points = [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0), (0, 0, 1)]
    int[] faceVertexCounts = [4, 3, 3]
    int[] faceVertexIndices = [0, 1, 2, 3, 0, 1, 4, 1, 2, 4]
    int[] holeIndices = [1]
    uniform token orientation = "leftHanded"
    texCoord2f[] primvars:st = [(0, 0), (1, 0), (0.5, 1)] (
        interpolation = "vertex"
    )
    int[] primvars:st:indices = [0, 1, 1, 2, 0]
}
)"));
    REQUIRE(parts.positions.size() == 5);
    CHECK(parts.starts == std::vector<int32_t>{0, 4, 7});
    CHECK(parts.vertices == std::vector<int32_t>{3, 2, 1, 0, 4, 2, 1});
    REQUIRE(parts.uvs.size() == 7);
    CHECK(parts.uvs[0] == Vec2(0.5f, 1));
    CHECK(parts.uvs[3] == Vec2(0, 0));
}

TEST_CASE("USD: la unidad y el eje de arriba se aplican una sola vez") {
    const std::string file = usda("def Mesh \"a\"\n{\npoint3f[] points = [(100, 200, 300), (0, 0, 0), (100, 0, 0)]\nint[] faceVertexCounts = [3]\nint[] faceVertexIndices = [0, 1, 2]\n}\n", "metersPerUnit = 0.01\nupAxis = \"Z\"");
    checkPoint(read(file).positions.at(0), Vec3(1, 3, -2));
    ImportOptions options;
    options.zUp = true;
    checkPoint(read(file, options).positions.at(0), Vec3(1, 2, 3));  // lo gira assemble()

    std::vector<std::string> warnings;
    ImportOptions quiet;
    quiet.warnings = &warnings;
    CHECK(read("#usda 1.0\n" + triangle("a"), quiet).positions.at(1).x() == Approx(0.01f));
    CHECK(warned(warnings, "unidad"));
}

TEST_CASE("USD: los movimientos se encadenan, se invierten y se cortan") {
    const auto parts = read(usda("def Xform \"padre\"\n{\n" + kMove + " = (10, 0, 0)\n" + triangle("a", R"(double3 xformOp:translate = (1, 0, 0)
    double3 xformOp:translate:centro = (0, 5, 0)
    float xformOp:rotateZ = 90
    uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:translate:centro", "xformOp:rotateZ", "!invert!xformOp:translate:centro"])") +
                                 triangle("b", "double3 xformOp:scale = (2, 2, 2)\nuniform token[] xformOpOrder = [\"!resetXformStack!\", \"xformOp:scale\"]") + "}\n"));
    REQUIRE(parts.positions.size() == 6);
    checkPoint(parts.positions[0], Vec3(16, 5, 0));
    checkPoint(parts.positions[1], Vec3(16, 6, 0));
    checkPoint(parts.positions[4], Vec3(2, 0, 0));
}

TEST_CASE("USD: lo escondido y lo auxiliar no se trae") {
    const auto parts = read(usda(triangle("a") + triangle("b", "token visibility = \"invisible\"") + triangle("c", "uniform token purpose = \"guide\"") + "class Xform \"d\"\n{\n" + triangle("e") + "}\n"));
    CHECK(parts.positions.size() == 3);
}

TEST_CASE("USD: materiales enteros, por grupos de caras y colores sueltos") {
    const auto parts = read(usda(R"(def Mesh "a" (
    prepend apiSchemas = ["MaterialBindingAPI"]
)
{
    point3f[] points = [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)]
    int[] faceVertexCounts = [3, 3]
    int[] faceVertexIndices = [0, 1, 2, 0, 2, 3]
    rel material:binding = </rojo>
    def GeomSubset "grupo" (
        prepend apiSchemas = ["MaterialBindingAPI"]
    )
    {
        uniform token elementType = "face"
        uniform token familyName = "materialBind"
        int[] indices = [1]
        rel material:binding = </metal>
    }
}
def Material "rojo"
{
    token outputs:surface.connect = </rojo/s.outputs:surface>
    def Shader "s"
    {
        uniform token info:id = "UsdPreviewSurface"
        color3f inputs:diffuseColor = (1, 0, 0)
        float inputs:roughness = 0.25
        token outputs:surface
    }
}
def Material "metal"
{
    token outputs:surface.connect = </metal/s.outputs:surface>
    def Shader "s"
    {
        uniform token info:id = "UsdPreviewSurface"
        float inputs:metallic = 1
        token outputs:surface
    }
}
)" + triangle("suelto", "color3f[] primvars:displayColor = [(0, 0, 1)]")));
    REQUIRE(parts.material.size() == 3);
    const auto& first = parts.materials.at(size_t(parts.material[0]));
    CHECK(first.color.x() == Approx(1));
    CHECK(first.color.y() == Approx(0).margin(1e-5));
    CHECK(first.roughness == Approx(0.25f));
    CHECK(parts.materials.at(size_t(parts.material[1])).metal == Approx(1));
    CHECK(parts.materials.at(size_t(parts.material[2])).color.z() == Approx(1));
}

TEST_CASE("USD: las formas básicas miden lo que dicen") {
    const auto parts = read(usda("def Cube \"c\"\n{\ndouble size = 4\n}\ndef Cylinder \"d\"\n{\ndouble height = 6\ndouble radius = 1\nuniform token axis = \"Y\"\n}\n"));
    float high = 0, wide = 0;
    for (const Vec3& p : parts.positions) {
        high = std::max(high, p.y());
        wide = std::max(wide, p.x());
    }
    CHECK(high == Approx(3));
    CHECK(wide == Approx(2));
}

TEST_CASE("USD: un archivo trae objetos de otros") {
    TempDir dir;
    dir.write("pieza.usda", usda("def Xform \"pieza\" (\nvariants = {\nstring forma = \"una\"\n}\nprepend variantSets = \"forma\"\n)\n{\nvariantSet \"forma\" = {\n\"una\" {\n" + triangle("m") + "}\n\"dos\" {\n" + triangle("m") + triangle("n") + "}\n}\n}\n", "defaultPrim = \"pieza\"\nmetersPerUnit = 1"));
    dir.write("capa.usda", usda("over \"copia\"\n{\n" + kMove + " = (7, 0, 0)\n}\nclass \"molde\"\n{\n" + kMove + " = (0, 0, 9)\n}\n"));
    const std::string scene = usda(R"(def Xform "copia" (
    prepend references = @pieza.usda@
)
{
}
def "otra" (
    prepend payload = @./pieza.usda@</pieza>
    prepend inherits = </molde>
    variants = {
        string forma = "dos"
    }
)
{
}
def "interna" (
    prepend references = </copia>
)
{
    double3 xformOp:translate = (0, 3, 0)
}
)", "metersPerUnit = 1\nsubLayers = [\n@./capa.usda@\n]");
    std::vector<std::filesystem::path> files;
    ImportOptions options;
    options.files = &files;
    const auto parts = read(scene, options, dir.write("escena.usda", scene));
    REQUIRE(parts.positions.size() == 12);
    checkPoint(parts.positions[0], Vec3(7, 0, 0));
    checkPoint(parts.positions[3], Vec3(0, 0, 9));
    checkPoint(parts.positions[9], Vec3(0, 3, 0));
    CHECK(files.size() >= 2);
}

TEST_CASE("USD: los archivos que se llaman en círculo o que faltan solo avisan") {
    TempDir dir;
    const std::string scene = usda(triangle("a") + "def Xform \"b\" (\nreferences = </b/c>\n)\n{\ndef Xform \"c\" (\nreferences = </b>\n)\n{\n}\n}\ndef Xform \"d\" (\nreferences = @./no_existe.usda@\n)\n{\n}\n", "metersPerUnit = 1\nsubLayers = [\n@./escena.usda@\n]");
    std::vector<std::string> warnings;
    ImportOptions options;
    options.warnings = &warnings;
    CHECK(read(scene, options, dir.write("escena.usda", scene)).positions.size() == 3);
    CHECK(warned(warnings, "a sí mismo"));
    CHECK(warned(warnings, "no_existe.usda"));
}

TEST_CASE("USD: un objeto repartido en muchos sitios") {
    const auto parts = read(usda(R"(def PointInstancer "bosque"
{
    int[] protoIndices = [0, 0, 0]
    point3f[] positions = [(0, 0, 0), (5, 0, 0), (0, 0, 5)]
    float3[] scales = [(1, 1, 1), (2, 2, 2), (1, 1, 1)]
    int64[] invisibleIds = [2]
    rel prototypes = </bosque/hoja>
)" + triangle("hoja") + "}\n"));
    REQUIRE(parts.positions.size() == 6);
    checkPoint(parts.positions[4], Vec3(7, 0, 0));
}

TEST_CASE("USD: el movimiento de los puntos y de los objetos") {
    const std::string scene = usda("def Xform \"x\"\n{\n" + kMove + ".timeSamples = {\n10: (0, 0, 0),\n20: (4, 0, 0),\n}\ndef Mesh \"a\"\n{\npoint3f[] points.timeSamples = {\n10: [(0, 0, 0), (1, 0, 0), (0, 1, 0)],\n20: [(0, 0, 2), (1, 0, 0), (0, 1, 0)],\n}\nint[] faceVertexCounts = [3]\nint[] faceVertexIndices = [0, 1, 2]\n}\n}\n",
                                   "metersPerUnit = 1\nstartTimeCode = 10\nendTimeCode = 20\ntimeCodesPerSecond = 10");
    formats::Parts parts;
    const auto rig = formats::usdRig(scene, "prueba.usda", {}, parts);
    REQUIRE(rig);
    REQUIRE(rig->clips.size() == 1);
    CHECK(rig->clips[0].seconds == Approx(1));
    checkPoint(rig->pose(0, 0).at(0), Vec3(0, 0, 0));
    checkPoint(rig->pose(0, 0.5).at(0), Vec3(2, 0, 1));
    checkPoint(rig->pose(0, 1).at(1), Vec3(5, 0, 0));
}

TEST_CASE("USD: un esqueleto mueve la malla") {
    const std::string scene = usda(R"(def SkelRoot "r"
{
    def Skeleton "s" (
        prepend apiSchemas = ["SkelBindingAPI"]
    )
    {
        uniform token[] joints = ["a", "a/b"]
        uniform matrix4d[] bindTransforms = [((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 0, 1)), ((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 1, 0, 1))]
        uniform matrix4d[] restTransforms = [((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 0, 1)), ((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 1, 0, 1))]
        rel skel:animationSource = </r/anim>
    }
    def SkelAnimation "anim"
    {
        uniform token[] joints = ["a/b"]
        float3[] translations = [(0, 1, 0)]
        half3[] scales = [(1, 1, 1)]
        quatf[] rotations.timeSamples = {
            0: [(1, 0, 0, 0)],
            24: [(0.70710678, 0, 0, 0.70710678)],
        }
    }
    def Mesh "m" (
        prepend apiSchemas = ["SkelBindingAPI"]
    )
    {
        point3f[] points = [(0, 0, 0), (1, 0, 0), (0, 2, 0)]
        int[] faceVertexCounts = [3]
        int[] faceVertexIndices = [0, 1, 2]
        rel skel:skeleton = </r/s>
        int[] primvars:skel:jointIndices = [0, 0, 1] (
            elementSize = 1
            interpolation = "vertex"
        )
        float[] primvars:skel:jointWeights = [1, 1, 1] (
            elementSize = 1
            interpolation = "vertex"
        )
    }
}
)", "metersPerUnit = 1\nstartTimeCode = 0\nendTimeCode = 24");
    formats::Parts parts;
    const auto rig = formats::usdRig(scene, "prueba.usda", {}, parts);
    checkPoint(rig->pose(0, 0).at(2), Vec3(0, 2, 0));
    checkPoint(rig->pose(0, 1).at(2), Vec3(-1, 1, 0));
    checkPoint(rig->pose(0, 1).at(1), Vec3(1, 0, 0));
}

TEST_CASE("USD: el formato binario") {
    const std::string file = binary();
    const auto parts = read(file);
    REQUIRE(parts.positions.size() == 4);
    REQUIRE(parts.vertices.size() == 16000);
    CHECK(std::vector<int32_t>(parts.vertices.end() - 4, parts.vertices.end()) == std::vector<int32_t>{0, 1, 2, 3});
    checkPoint(parts.positions[2], Vec3(1, 1, 0));
    formats::Parts moving;
    const auto rig = formats::usdRig(file, "prueba.usdc", {}, moving);
    checkPoint(rig->pose(0, 0.5).at(2), Vec3(2, 1, 0));
}

TEST_CASE("USD: un archivo dañado da un error y nunca otra cosa") {
    CHECK_THROWS_AS(read(""), std::runtime_error);
    CHECK_THROWS_AS(read("#usda 1.0\ndef Mesh \"a\" {"), std::runtime_error);
    CHECK_THROWS_AS(read(usda("")), std::runtime_error);
    CHECK_THROWS_AS(read(std::string("PK\x03\x04", 4)), std::runtime_error);
    const std::string good = binary();
    int failures = 0;
    const auto attempt = [&](const std::string& bytes) {
        try {
            read(bytes);
        } catch (const std::runtime_error&) {
            ++failures;
        }
    };
    for (size_t i = 0; i < good.size(); ++i) {
        std::string bad = good;
        bad[i] = char(~bad[i]);
        attempt(bad);
        attempt(good.substr(0, i));
    }
    CHECK(failures > int(good.size()));
}
