#pragma once

#include "helpers.h"

#include "ff/cooker.h"

#include <filesystem>
#include <fstream>

namespace fftest {

/// Grafo con los nodos reales del programa y atajos para calcularlo.
struct Bench {
    Graph graph;
    Cooker cooker;

    NodeId add(std::string_view type, std::vector<std::pair<std::string, ParamValue>> params = {},
               std::vector<NodeId> inputs = {}) {
        const NodeId id = graph.addNode(type);
        for (auto& [name, value] : params) graph.setParam(id, name, value);
        for (size_t i = 0; i < inputs.size(); ++i)
            if (inputs[i] != kNoNode && !graph.connect(inputs[i], id, i)) throw std::logic_error("conexión");
        return id;
    }
    CookResult cook(NodeId id) { return cooker.cook(graph, id); }
    Geometry geometry(NodeId id) {
        const auto r = cook(id);
        if (!r.geometry) throw std::runtime_error(r.reports.at(id).message);
        return *r.geometry;
    }
    std::string error(NodeId id) {
        const auto r = cook(id);
        return r.reports.at(id).state == NodeReport::State::Error ? r.reports.at(id).message : "";
    }
    std::string warning(NodeId id) {
        const auto r = cook(id);
        return r.reports.at(id).state == NodeReport::State::Warning ? r.reports.at(id).message : "";
    }
};

/// Carpeta temporal que se borra al terminar la prueba.
struct TempDir {
    std::filesystem::path path;
    TempDir() {
        static int counter = 0;
        path = std::filesystem::temp_directory_path() /
               ("ff_test_" + std::to_string(std::hash<std::string>{}(__TIME__)) + "_" +
                std::to_string(reinterpret_cast<uintptr_t>(this)) + "_" + std::to_string(++counter));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
    std::filesystem::path write(const std::string& name, const std::string& content) const {
        std::ofstream(path / name, std::ios::binary) << content;
        return path / name;
    }
};

}  // namespace fftest
