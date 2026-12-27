#pragma once

#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

#include <cstddef>

namespace ff {

/// Ejecuta fn(i) para i en [0, count) repartido entre los núcleos.
/// Si fn lanza una excepción, llega a quien llamó.
template <class Fn>
void parallelFor(size_t count, size_t grain, const Fn& fn) {
    tbb::parallel_for(tbb::blocked_range<size_t>(0, count, grain), [&](const tbb::blocked_range<size_t>& range) {
        for (size_t i = range.begin(); i != range.end(); ++i) fn(i);
    });
}

}  // namespace ff
