#include "nodes/nodes.h"

namespace ff {

const Registry& Registry::builtin() {
    static const Registry registry = [] {
        Registry r;
        return r;
    }();
    return registry;
}

}  // namespace ff
