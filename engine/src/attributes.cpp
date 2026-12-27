#include "ff/attributes.h"

namespace ff {
namespace {

template <class T>
T zero() {
    if constexpr (std::is_same_v<T, Vec3>)
        return Vec3::Zero();
    else
        return T{};
}

template <class Vector>
using ValueOf = typename std::decay_t<Vector>::value_type;

}  // namespace

void AttributeTable::resize(size_t count) {
    for (auto& [name, column] : columns_) {
        auto copy = std::make_shared<AttributeData>(*column);
        std::visit([&](auto& v) { v.resize(count, zero<ValueOf<decltype(v)>>()); }, *copy);
        column = std::move(copy);
    }
    size_ = count;
}

std::vector<std::string> AttributeTable::names() const {
    std::vector<std::string> result;
    result.reserve(columns_.size());
    for (const auto& [name, column] : columns_) result.push_back(name);
    return result;
}

template <class T>
std::vector<T>& AttributeTable::edit(std::string_view name) {
    auto it = columns_.find(name);
    if (it == columns_.end())
        it = columns_.emplace(std::string(name), nullptr).first;
    auto& column = it->second;
    if (!column || !std::holds_alternative<std::vector<T>>(*column))
        column = std::make_shared<AttributeData>(std::vector<T>(size_, zero<T>()));
    else if (column.use_count() > 1)
        column = std::make_shared<AttributeData>(*column);
    return std::get<std::vector<T>>(*column);
}

template std::vector<float>& AttributeTable::edit<float>(std::string_view);
template std::vector<Vec3>& AttributeTable::edit<Vec3>(std::string_view);
template std::vector<int32_t>& AttributeTable::edit<int32_t>(std::string_view);

void AttributeTable::remove(std::string_view name) {
    if (auto it = columns_.find(name); it != columns_.end()) columns_.erase(it);
}

void AttributeTable::append(const AttributeTable& other) {
    const size_t offset = size_;
    const auto incoming = other.columns_;  // copia barata; permite añadir una tabla a sí misma
    resize(offset + other.size_);
    for (const auto& [name, column] : incoming) {
        std::visit(
            [&](const auto& source) {
                using T = ValueOf<decltype(source)>;
                auto& target = edit<T>(name);
                std::copy(source.begin(), source.end(), target.begin() + std::ptrdiff_t(offset));
            },
            *column);
    }
}

AttributeTable AttributeTable::gather(std::span<const int32_t> rows) const {
    AttributeTable result;
    result.size_ = rows.size();
    for (const auto& [name, column] : columns_) {
        std::visit(
            [&](const auto& source) {
                using T = ValueOf<decltype(source)>;
                std::vector<T> target;
                target.reserve(rows.size());
                for (int32_t row : rows) target.push_back(row < 0 ? zero<T>() : source[size_t(row)]);
                result.columns_[name] = std::make_shared<AttributeData>(std::move(target));
            },
            *column);
    }
    return result;
}

size_t AttributeTable::byteSize() const {
    size_t total = 0;
    for (const auto& [name, column] : columns_)
        total += std::visit([](const auto& v) { return v.size() * sizeof(v[0]); }, *column);
    return total;
}

}  // namespace ff
