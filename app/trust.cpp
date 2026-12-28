#include "trust.h"

#include "ff/script.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QStandardPaths>

namespace ff {
namespace {

QString trustFile() { return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/codigo-permitido.txt"; }

QList<QByteArray> known() {
    QFile file(trustFile());
    return file.open(QIODevice::ReadOnly) ? file.readAll().split('\n') : QList<QByteArray>();
}

QByteArray fingerprint(const std::string& code) {
    return QCryptographicHash::hash(QByteArray::fromStdString(code), QCryptographicHash::Sha256).toHex();
}

std::vector<QByteArray> fingerprints(const Graph& graph) {
    std::vector<QByteArray> all;
    for (const auto& [id, node] : graph.nodes())
        if (node.type == "python") all.push_back(fingerprint(std::get<std::string>(node.params.at("code"))));
    return all;
}

}  // namespace

bool isTrusted(const Graph& graph) {
    if (!hasScripts(graph)) return true;
    const auto list = known();
    const auto wanted = fingerprints(graph);
    return std::all_of(wanted.begin(), wanted.end(), [&](const QByteArray& f) { return list.contains(f); });
}

void rememberTrust(const Graph& graph) {
    auto list = known();
    const auto before = list.size();
    for (const auto& f : fingerprints(graph))
        if (!list.contains(f)) list.append(f);
    if (list.size() == before) return;
    while (list.size() > 1000) list.removeFirst();
    QDir().mkpath(QFileInfo(trustFile()).path());
    QFile file(trustFile());
    // Si no se puede guardar, la próxima vez se vuelve a preguntar.
    if (file.open(QIODevice::WriteOnly)) file.write(list.join('\n'));
}

}  // namespace ff
