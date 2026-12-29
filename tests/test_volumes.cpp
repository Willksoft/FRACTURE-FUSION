// Leer humo y fuego de archivos VDB.
#include "cook_helpers.h"

#include "ff/files.h"
#include "ff/sequence.h"
#include "ff/volume.h"
#include "lz4.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace ff;
using namespace fftest;

namespace {

std::shared_ptr<Volume> cloud() {
    auto v = std::make_shared<Volume>();
    v->size = {20, 9, 13};
    v->origin = Vec3(-1, 0.5f, 2);
    v->voxel = 0.1f;
    v->densityScale = 2;
    v->density.assign(20 * 9 * 13, 0);
    v->heat.assign(v->density.size(), 0);
    for (int z = 0; z < 13; ++z)
        for (int y = 0; y < 9; ++y)
            for (int x = 0; x < 20; ++x)
                if (x > 1 && x < 18 && y > 0) {
                    v->density[v->index(x, y, z)] = uint16_t(3000 * (x % 7) + 2000 * y + 100 * z);
                    v->heat[v->index(x, y, z)] = uint8_t(y == 3 ? 200 : 0);
                }
    return v;
}

float densityNear(const Volume& v, const Vec3& p) {
    const Vec3 at = (p - v.origin) / v.voxel;
    const int i = int(std::floor(at.x())), j = int(std::floor(at.y())), k = int(std::floor(at.z()));
    if (i < 0 || j < 0 || k < 0 || i >= v.size[0] || j >= v.size[1] || k >= v.size[2]) return 0;
    return v.densityAt(i, j, k);
}

}  // namespace

TEST_CASE("El humo guardado en VDB vuelve al mismo sitio con los mismos valores") {
    TempDir dir;
    Geometry g;
    const auto v = cloud();
    g.volumes.push_back(v);
    saveResult(g, dir.path / "humo.vdb");
    Bench b;
    const NodeId load = b.add("import_volume", {{"path", toUtf8(dir.path / "humo.vdb")}, {"thickness", 0.5}});
    const Geometry back = b.geometry(load);
    REQUIRE(back.volumes.size() == 1);
    const Volume& w = *back.volumes[0];
    CHECK(std::abs(w.voxel - v->voxel) < 1e-6f);
    float worst = 0;
    for (int z = 0; z < 13; ++z)
        for (int y = 0; y < 9; ++y)
            for (int x = 0; x < 20; ++x) {
                const Vec3 p = v->origin + Vec3(float(x) + 0.5f, float(y) + 0.5f, float(z) + 0.5f) * v->voxel;
                worst = std::max(worst, std::abs(densityNear(w, p) - v->densityAt(x, y, z) / 2));
            }
    CHECK(worst < 1e-3f);
    float hot = 0;
    for (uint8_t h : w.heat) hot = std::max(hot, float(h) / 255);
    CHECK(std::abs(hot - 200 / 255.f) < 0.01f);

    // Con Z hacia arriba, lo que estaba en (x, y, z) queda en (x, z, -y).
    b.graph.setParam(load, "z_up", true);
    const Geometry turned = b.geometry(load);
    worst = 0;
    for (int x = 0; x < 20; ++x) {
        const Vec3 p = v->origin + Vec3(float(x) + 0.5f, 4.5f, 7.5f) * v->voxel;
        worst = std::max(worst, std::abs(densityNear(*turned.volumes[0], Vec3(p.x(), p.z(), -p.y())) - v->densityAt(x, 4, 7) / 2));
    }
    CHECK(worst < 1e-3f);

    b.graph.setParam(load, "density", std::string("niebla"));
    CHECK(b.error(load).find("density, flame") != std::string::npos);
}

TEST_CASE("Un VDB dañado da un error y no un fallo") {
    TempDir dir;
    Geometry g;
    g.volumes.push_back(cloud());
    saveResult(g, dir.path / "humo.vdb");
    const std::string whole = readFile(dir.path / "humo.vdb");
    Bench b;
    const NodeId load = b.add("import_volume");
    CHECK_FALSE(b.error(load).empty());
    int number = 0;
    const auto attempt = [&](const std::string& bytes) {
        // Cada vez otro archivo: el resultado se guarda según su fecha.
        b.graph.setParam(load, "path", toUtf8(dir.write("malo" + std::to_string(++number) + ".vdb", bytes)));
        return b.error(load);
    };
    for (size_t cut : {size_t(0), size_t(30), size_t(100), size_t(400), whole.size() / 2, whole.size() - 40}) CHECK_FALSE(attempt(whole.substr(0, cut)).empty());
    for (size_t i = 0; i < 700; i += 7) {
        std::string bad = whole;
        bad[i] = char(bad[i] ^ 0x5a);
        attempt(bad);  // puede leerse o no, pero no debe caerse
    }
    CHECK(attempt("no es un vdb, aunque lo parezca por el nombre que lleva puesto").find("No es") != std::string::npos);
}

TEST_CASE("Lee los VDB comprimidos con Blosc por la biblioteca oficial") {
    Bench b;
    // Una bola de radio 6 celdas de 0.25 m en (1, 2, 3), con densidad 1.5 menos la distancia en celdas entre 10.
    const NodeId load = b.add("import_volume", {{"path", std::string(FF_TEST_DATA "/bola-blosc.vdb")}});
    const Geometry g = b.geometry(load);
    REQUIRE(g.volumes.size() == 1);
    const Volume& v = *g.volumes[0];
    CHECK(v.voxel == 0.25f);
    for (const auto& [p, expected] : {std::pair(Vec3(1, 2, 3), 1.5f), std::pair(Vec3(2, 2, 3), 1.1f), std::pair(Vec3(1, 1.5f, 3), 1.3f), std::pair(Vec3(1, 2, 5), 0.f)})
        CHECK(std::abs(densityNear(v, p) - expected) < 1e-3f);
}

TEST_CASE("El bloque LZ4 se descomprime y se protege de datos falsos") {
    // «abc» y una copia de 9 letras que empieza tres atrás; al final, «xyz12».
    const std::string block("\x35" "abc\x03\x00" "\x50" "xyz12", 12);
    CHECK(lz4Block(block, 64) == "abcabcabcabcxyz12");
    CHECK_THROWS_AS(lz4Block(block, 8), std::runtime_error);
    CHECK_THROWS_AS(lz4Block(std::string("\x35" "abc\x09\x00", 6), 64), std::runtime_error);
    CHECK_THROWS_AS(lz4Block(std::string("\xf0\xff\xff", 3), 64), std::runtime_error);
}
